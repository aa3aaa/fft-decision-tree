// Rader's algorithm (fcp/planner/rader.hpp): tools/lowerings/lower_rader.py's lower_rader, op for
// op and in the model's buffer and table order, so the bytes match (tests/rader_test.cpp holds
// them to the model's corpus). The inner transforms are batched_dft (passes.hpp), which calls back
// here for what the model allocates lazily and for the nested blocks.
#include "fcp/planner/rader.hpp"

#include "builder.hpp"
#include "convolution.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/kernel_fft.hpp"
#include "fcp/planner/numtheory.hpp"
#include "passes.hpp"

#include <algorithm>
#include <array>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fcp::planner {

using namespace fcp::format;

namespace {

constexpr std::uint64_t kWorkElemsMax = builder_limits{}.work_elems;

std::string str(std::uint64_t v)
{
    return std::to_string(v);
}

void require_odd_prime(const char *who, std::uint64_t p)
{
    if (p < 3 || p > std::numeric_limits<std::uint32_t>::max() || !is_prime(p)) {
        throw std::invalid_argument(std::string("fcp::planner::") + who + ": p = " + str(p) +
                                    " is not an odd prime below 2^32");
    }
}

// N2, the length of the two transforms: q - 1 in form (a), else m, or for m = 0 the smallest
// 7-smooth length >= 2q - 3.
std::uint64_t transform_length(std::uint64_t q, rader_form form, std::uint64_t m)
{
    if (form == rader_form::a) {
        return q - 1;
    }
    const std::uint64_t lo = 2 * q - 3;
    return m != 0 ? m : smooth7_in(lo, next_pow2(lo)).front(); // a power of two is 7-smooth
}

// The kernel CMUL can be folded into an n-point transform (rader.md section 6.4).
bool foldable(std::uint64_t n)
{
    return n > kRadixMax && dit_passes(n).front().kind == pass_kind::fixed;
}

// The prime of the nested block an n-point transform has as pass 1, or 0.
std::uint64_t nested_prime(std::uint64_t n)
{
    const std::vector<pass_step> passes = dit_passes(n);
    return passes.front().kind == pass_kind::nested ? passes.front().r : 0;
}

// Refuses what rader.hpp says rader and rader_tree both refuse, before anything is computed.
void check_request(const char *who, std::uint64_t p, const rader_options &opt)
{
    require_odd_prime(who, p);
    const std::string name = std::string("fcp::planner::") + who + ": ";
    for (rader_form f : {opt.form, opt.child}) {
        if (f != rader_form::a && f != rader_form::b) {
            throw std::invalid_argument(name + "form " + str(static_cast<unsigned>(f)) +
                                        " is out of range");
        }
    }
    if (opt.form == rader_form::a && opt.m != 0) {
        throw std::invalid_argument(name + "form (a) has N2 = p - 1 and takes no M");
    }
    if (opt.form == rader_form::b && opt.m != 0) {
        const std::uint64_t lo = 2 * p - 3;
        const std::vector<std::uint64_t> allowed = smooth7_in(lo, next_pow2(lo));
        if (!std::binary_search(allowed.begin(), allowed.end(), opt.m)) {
            throw std::invalid_argument(name + "M = " + str(opt.m) +
                                        " is not a 7-smooth length in [2p - 3, the next power of "
                                        "two] = [" +
                                        str(lo) + ", " + str(next_pow2(lo)) + "]");
        }
    }
    std::uint64_t n2 = transform_length(p, opt.form, opt.m);
    if (n2 >= kWorkElemsMax) {
        throw unlowerable(v1_limit::work_elems, name + "two transforms of length " + str(n2) +
                                                    " need more than 2^28 work elements");
    }
    // Form (b)'s N2 is 7-smooth. Below form (a), each level's nested block is in turn one of form
    // (a) or (b), and any level can have the second prime factor above 64 that rules it out.
    while (nested_prime(n2) != 0) {
        const std::vector<pass_step> passes = dit_passes(n2);
        if (passes.size() > 1 && passes[1].kind == pass_kind::nested) {
            throw unlowerable(v1_limit::scope, name + "p = " + str(p) + " needs a transform of " +
                                                   "length " + str(n2) + ", whose prime factors " +
                                                   str(passes[0].r) + " and " + str(passes[1].r) +
                                                   " are above 64; only pass 1 can be a nested "
                                                   "block");
        }
        n2 = transform_length(passes[0].r, opt.child, 0);
    }
}

// ---- The lowering -----------------------------------------------------------------------------

// Emits one plan: lower_rader.py's _Lowerer. Buffers and tables are made where the model makes
// them, on first use, because their ids are part of the bytes. Scratch lengths are known only at
// the end, so the buffers are deferred ones (builder.hpp).
//
// All V regions (the assembled vectors) share one SCRATCH buffer, a region per nesting level:
// only AFFINE slots touch V, and no op writes V while it reads it. Every other scratch role is a
// buffer per level, because nested blocks read and write them through INDEXED slots, which always
// reach from element 0 (rader.md section 4).
class lowerer {
  public:
    lowerer(builder &b, const rader_options &opt) : b_(b), opt_(opt) {}

    // at.B * at.m DFTs of the prime at.q, in the layout batched_dft gives a nested pass; the whole
    // plan is the block at level 0, with one vector from the input buffer to OUT.
    void block(std::size_t level, const nested_pass &at, rader_form form, std::uint64_t m);

  private:
    enum class role : std::uint8_t {
        r,  // form (b): the gathered and padded input, then the CMUL's output
        ta, // Stockham intermediates, and in form (a) the CMUL's output
        tb,
    };
    struct v_part {
        std::uint32_t off;
        std::uint32_t size;
    };

    // v elements of the work area, within format v1's limit (so every u32 below holds its value).
    std::uint32_t elems(std::uint64_t v) const
    {
        if (v > kWorkElemsMax) {
            throw unlowerable(v1_limit::work_elems,
                              "fcp::planner::rader: the work area would pass 2^28 elements");
        }
        return static_cast<std::uint32_t>(v);
    }
    std::uint8_t scratch(std::size_t level, role r, std::uint64_t extent);
    region v_region(std::size_t level, std::uint64_t size);
    std::uint8_t index_table(std::vector<std::uint32_t> entries, bool is_perm);
    std::uint8_t kernel(std::uint64_t q, std::uint64_t n2, const std::vector<std::uint32_t> &power);
    std::uint8_t twiddles(std::uint32_t l, unsigned r);
    std::uint8_t roots(unsigned r);
    // B DFTs of length n, src to dst. An intermediate goes to the first of the two temps that is
    // not the buffer its pass reads.
    void transform(std::size_t level, std::uint64_t n, std::uint32_t B, const region &src,
                   const region &dst, std::array<role, 2> temps,
                   std::optional<std::uint8_t> folded_kernel);

    builder &b_;
    const rader_options &opt_;
    std::optional<std::uint8_t> v_;
    std::uint64_t v_end_ = 0;
    std::vector<v_part> v_parts_; // by level
    std::map<std::pair<std::size_t, role>, std::uint8_t> pool_;
    std::map<std::pair<std::uint64_t, std::uint64_t>, std::uint8_t> kernels_; // by (q, n2)
    std::map<std::pair<std::uint32_t, unsigned>, std::uint8_t> twiddles_;     // by (l, r)
    std::map<unsigned, std::uint8_t> roots_;                                  // by r
};

std::uint8_t lowerer::scratch(std::size_t level, role r, std::uint64_t extent)
{
    const std::uint32_t need = elems(extent);
    const auto key = std::make_pair(level, r);
    auto it = pool_.find(key);
    if (it == pool_.end()) {
        it = pool_.emplace(key, b_.deferred_scratch()).first;
    }
    b_.reserve(it->second, need);
    return it->second;
}

// This level's region of V. The blocks of one level all have the same q and B, so one region
// serves them in turn.
region lowerer::v_region(std::size_t level, std::uint64_t size)
{
    if (level == v_parts_.size()) {
        const std::uint32_t off = elems(v_end_);
        v_end_ += size;
        v_parts_.push_back({off, elems(v_end_) - off});
    }
    if (size != v_parts_.at(level).size) {
        throw std::logic_error("fcp::planner::rader: two blocks of one level differ in size");
    }
    if (!v_) {
        v_ = b_.deferred_scratch();
    }
    b_.reserve(*v_, elems(v_end_));
    return real_region(*v_, v_parts_[level].off);
}

// An INDEX_U32 table, shared with any earlier one of the same content: the two nested blocks of
// one level have the same P, for example.
std::uint8_t lowerer::index_table(std::vector<std::uint32_t> entries, bool is_perm)
{
    const std::vector<table> &have = b_.peek().tables;
    for (std::size_t i = 0; i < have.size(); ++i) {
        if (have[i].kind == kTabIndexU32 && have[i].flags == (is_perm ? kTabPerm : 0) &&
            have[i].entries == entries) {
            return static_cast<std::uint8_t>(i);
        }
    }
    return is_perm ? b_.index_table(std::move(entries), perm) : b_.index_table(std::move(entries));
}

std::uint8_t lowerer::kernel(std::uint64_t q, std::uint64_t n2,
                             const std::vector<std::uint32_t> &power)
{
    const auto key = std::make_pair(q, n2);
    const auto it = kernels_.find(key);
    if (it != kernels_.end()) {
        return it->second;
    }
    const std::uint8_t id = b_.complex_table(rader_kernel(q, n2, power, b_.inverse()));
    return kernels_.emplace(key, id).first->second;
}

std::uint8_t lowerer::twiddles(std::uint32_t l, unsigned r)
{
    const auto key = std::make_pair(l, r);
    const auto it = twiddles_.find(key);
    if (it != twiddles_.end()) {
        return it->second;
    }
    const std::uint8_t id = b_.complex_table(pass_twiddles(l, r, b_.inverse()));
    twiddles_.emplace(key, id);
    return id;
}

std::uint8_t lowerer::roots(unsigned r)
{
    const auto it = roots_.find(r);
    if (it != roots_.end()) {
        return it->second;
    }
    const std::uint8_t id = b_.roots(r);
    roots_.emplace(r, id);
    return id;
}

void lowerer::transform(std::size_t level, std::uint64_t n, std::uint32_t B, const region &src,
                        const region &dst, std::array<role, 2> temps,
                        std::optional<std::uint8_t> folded_kernel)
{
    pass_hooks hooks;
    hooks.intermediate = [&](const region &cur) {
        const auto first = pool_.find({level, temps[0]});
        const bool taken = first != pool_.end() && first->second == cur.buf;
        return real_region(scratch(level, taken ? temps[1] : temps[0], n * B));
    };
    hooks.twiddles = [&](std::uint32_t l, unsigned r) { return twiddles(l, r); };
    hooks.roots = [&](unsigned r) { return roots(r); };
    hooks.nested = [&](const nested_pass &at) { block(level + 1, at, opt_.child, 0); };
    batched_dft(b_, n, B, src, dst, hooks, folded_kernel);
}

void lowerer::block(std::size_t level, const nested_pass &at, rader_form form, std::uint64_t m)
{
    const std::uint64_t q = at.q;
    const std::uint64_t len = q - 1; // the correlation's
    const std::uint64_t n2 = transform_length(q, form, m);
    const bool padded = form == rader_form::b;
    const std::uint32_t B = elems(std::uint64_t{at.B} * at.m);
    const bool in_place = level == 0 && opt_.in_place;

    // V holds A, then (A_0, D) when the second transform has written D behind A_0, then the
    // copied x0 cells.
    const std::uint64_t cells = level > 0 || in_place ? 1 : 0;
    const region v = v_region(level, (n2 + 1 + cells) * B);

    // x0, broadcast by the ADDB, whose AUX must be AFFINE (so a virtual input is gathered first)
    // and may not be in the buffer the ADDB writes (so an IN_PLACE input is copied first).
    slot_spec x0 = aff(at.src.buf, at.src.off, 0, {1, 0});
    if (at.src.table || in_place) {
        const auto x0_at = static_cast<std::uint32_t>(v.off + (n2 + 1) * B);
        const slot_spec from = at.src.table ? idx(at.src.buf, *at.src.table, 0, 0, {1})
                                            : aff(at.src.buf, at.src.off, 0, {1});
        b_.copy(aff(v.buf, x0_at, 0, {1}), from, {B});
        x0 = aff(v.buf, x0_at, 0, {1, 0});
    }

    // G[mu B + beta]: the element of the source buffer that holds x_{g^mu} of vector beta.
    const std::vector<std::uint32_t> power = rader_input_map(q); // g^mu mod q
    std::vector<std::uint32_t> gather;
    gather.reserve(len * B);
    {
        const std::vector<std::uint32_t> *through =
            at.src.table ? &b_.peek().tables.at(*at.src.table).entries : nullptr;
        for (std::uint64_t e : power) {
            for (std::uint64_t beta = 0; beta < B; ++beta) {
                const std::uint64_t i = e * B + beta;
                gather.push_back(through != nullptr ? through->at(i)
                                                    : static_cast<std::uint32_t>(at.src.off + i));
            }
        }
    }
    const std::uint8_t g_table = index_table(std::move(gather), false);

    // The first transform. Form (a) reads through G; form (b) from R, which holds the gathered
    // input and the zero padding, and which is free once pass 1 has read it.
    if (padded) {
        const std::uint8_t r = scratch(level, role::r, n2 * B);
        const auto live = static_cast<std::uint32_t>(len * B);
        b_.copy(aff(r, 0, 0, {1}), idx(at.src.buf, g_table, 0, 0, {1}), {live});
        b_.zero(aff(r, live, 0, {1}), {static_cast<std::uint32_t>((n2 - len) * B)});
        transform(level, n2, B, real_region(r), v, {role::r, role::ta}, std::nullopt);
    } else {
        transform(level, n2, B, table_region(at.src.buf, g_table), v, {role::ta, role::tb},
                  std::nullopt);
    }

    // The kernel and the second transform, which writes D behind A_0.
    const std::uint8_t k_table = kernel(q, n2, power);
    const region d = real_region(v.buf, v.off + B);
    if (opt_.fuse && foldable(n2)) {
        const std::array<role, 2> temps = padded ? std::array<role, 2>{role::ta, role::r}
                                                 : std::array<role, 2>{role::ta, role::tb};
        transform(level, n2, B, v, d, temps, k_table);
    } else {
        const std::uint8_t c = scratch(level, padded ? role::r : role::ta, n2 * B);
        b_.cmul(aff(c, 0, 0, {1, B}), aff(v.buf, v.off, 0, {1, B}), aff(k_table, 0, 0, {0, 1}),
                {B, static_cast<std::uint32_t>(n2)});
        const std::array<role, 2> temps = padded ? std::array<role, 2>{role::r, role::ta}
                                                 : std::array<role, 2>{role::ta, role::tb};
        transform(level, n2, B, real_region(c), d, temps, std::nullopt);
    }

    // P[i]: where element i of the assembled vectors goes. Output k of vector beta = c + at.B a is
    // element (k + q a) at.B + c of the output buffer (nested_pass).
    auto out_index = [&](std::uint64_t beta, std::uint64_t k) {
        const std::uint64_t c = beta % at.B;
        const std::uint64_t a = beta / at.B;
        return static_cast<std::uint32_t>((k + q * a) * at.B + c);
    };
    std::vector<std::uint32_t> scatter;
    scatter.reserve(q * B);
    for (std::uint64_t i = 0; i < q; ++i) {
        const std::uint64_t k = i == 0 ? 0 : power[i - 1];
        for (std::uint64_t beta = 0; beta < B; ++beta) {
            scatter.push_back(out_index(beta, k));
        }
    }
    const std::uint8_t p_table = index_table(std::move(scatter), true);
    b_.addb(1, idx(at.dst.buf, p_table, 0, 0, {1, B}), aff(v.buf, v.off, 0, {1, B}), x0, {B, at.q});
}

// ---- The tree ---------------------------------------------------------------------------------

tree block_tree(std::uint64_t q, rader_form form, std::uint64_t m, const rader_options &opt);

// The tree of what batched_dft emits for one n-point transform.
tree transform_tree(std::uint64_t n, const rader_options &opt)
{
    if (n <= kRadixMax) {
        return is_fixed_radix(static_cast<unsigned>(n)) ? codelet_node(n) : direct_node(n);
    }
    std::vector<unsigned> radices;
    for (const pass_step &s : dit_passes(n)) {
        radices.push_back(s.r);
    }
    std::optional<tree> nested;
    if (const std::uint64_t q = nested_prime(n); q != 0) {
        nested = block_tree(q, opt.child, 0, opt);
    }
    return stockham_node(std::move(radices), split_order::dit, std::move(nested));
}

tree block_tree(std::uint64_t q, rader_form form, std::uint64_t m, const rader_options &opt)
{
    const std::uint64_t n2 = transform_length(q, form, m);
    const tree inner = transform_tree(n2, opt);
    const unsigned k = kernel_fft_depth(n2);
    const bool fuse = opt.fuse && foldable(n2);
    return form == rader_form::a ? rader_a_node(q, inner, inner, k, fuse)
                                 : rader_b_node(q, n2, inner, inner, k, fuse);
}

} // namespace

std::vector<std::complex<double>> rader_kernel(std::uint64_t q, std::uint64_t N,
                                               const std::vector<std::uint32_t> &power,
                                               bool inverse)
{
    std::vector<std::complex<double>> h;
    h.reserve(N);
    for (std::uint64_t u = 0; u < N; ++u) {
        h.push_back(omega(q, power[u % power.size()], inverse));
    }
    std::vector<std::complex<double>> k = kernel_fft(h, !inverse);
    for (std::complex<double> &v : k) {
        v /= static_cast<double>(N);
    }
    return k;
}

std::vector<std::uint32_t> rader_input_map(std::uint64_t p)
{
    require_odd_prime("rader_input_map", p);
    const std::uint64_t g = primitive_root(p);
    std::vector<std::uint32_t> out;
    out.reserve(p - 1);
    std::uint64_t v = 1;
    for (std::uint64_t m = 0; m + 1 < p; ++m) {
        out.push_back(static_cast<std::uint32_t>(v));
        v = v * g % p;
    }
    return out;
}

std::vector<std::uint32_t> rader_output_map(std::uint64_t p)
{
    require_odd_prime("rader_output_map", p);
    std::vector<std::uint32_t> out{0};
    const std::vector<std::uint32_t> power = rader_input_map(p);
    out.insert(out.end(), power.begin(), power.end());
    return out;
}

format::plan rader(std::uint64_t p, const rader_options &opt)
{
    check_request("rader", p, opt);
    builder b(static_cast<std::uint32_t>(p), opt.inverse, opt.in_place);
    nested_pass whole;
    whole.q = static_cast<std::uint32_t>(p);
    // With IN_PLACE the plan names the shared memory only as buffer 1 (format section 4).
    whole.src = real_region(opt.in_place ? kOutId : kInId);
    whole.dst = real_region(kOutId);
    lowerer(b, opt).block(0, whole, opt.form, opt.m);
    b.lay_out_scratch();
    return b.take();
}

tree rader_tree(std::uint64_t p, const rader_options &opt)
{
    check_request("rader_tree", p, opt);
    return block_tree(p, opt.form, opt.m, opt);
}

} // namespace fcp::planner
