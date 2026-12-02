// The sizes of a tree's plan and the choice of its lowering (compose_size.hpp). No code here emits
// anything or computes a table value.
#include "compose_size.hpp"

#include "fcp/planner/goodthomas.hpp"
#include "fcp/planner/kernel_fft.hpp"
#include "fcp/planner/validate.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace fcp::planner {

namespace {

// Saturating arithmetic: a size past 2^64 - 1 stays there, above every cap.
constexpr std::uint64_t kHuge = std::numeric_limits<std::uint64_t>::max();

std::uint64_t plus(std::uint64_t a, std::uint64_t b)
{
    return a > kHuge - b ? kHuge : a + b;
}

std::uint64_t times(std::uint64_t a, std::uint64_t b)
{
    return b != 0 && a > kHuge / b ? kHuge : a * b;
}

std::string str(std::uint64_t v)
{
    return std::to_string(v);
}

bool is_rader(const tree &t)
{
    return t.kind == candidate::rader_unpadded || t.kind == candidate::rader_padded;
}

bool is_leaf(const tree &t)
{
    return t.kind == candidate::codelet || t.kind == candidate::direct;
}

// The bytes of table data in the blob (docs/format.md section 2): COMPLEX entries of 16 bytes,
// INDEX_U32 ones of 4, padded to 8.
std::uint64_t complex_bytes(std::uint64_t len)
{
    return times(16, len);
}

std::uint64_t index_bytes(std::uint64_t len)
{
    return plus(times(4, len), len % 2 == 0 ? 0 : 4);
}

std::uint64_t blob_bytes(const plan_size &s, std::uint64_t table_data)
{
    const std::uint64_t fixed =
        plus(format::kHeaderSize, plus(times(format::kBufferEntrySize, s.buffers),
                                       times(format::kTableEntrySize, s.tables)));
    return plus(plus(fixed, times(format::kOpRecordSize, s.ops)), table_data);
}

// The child pass i of a cooley_tukey node has, or null for its default leaf (tree.hpp).
const tree *pass_child(const tree &t, std::size_t i)
{
    const std::size_t free_pass = t.order == split_order::dit ? 0 : t.radices.size() - 1;
    if (t.children.size() == 1) {
        return i == free_pass ? &t.children[0] : nullptr;
    }
    return t.children.empty() ? nullptr : &t.children[i];
}

// The general emitter's plan, measured: one walk over the tree with the same arguments as the
// emitter's calls (composition.md section 2), counting ops and work per vector, recording which
// tables an op reads and how far into each buffer the plan goes.
class measurer {
  public:
    plan_size run(const tree &t, bool in_place)
    {
        const place root_src{in_place ? kOut : kIn, "", 0};
        plan_size s;
        s.work = walk(t, 1, 1, root_src, {kOut, "", 0});
        s.ops = ops_;
        s.tables = tables_.size();
        s.buffers = 2;
        for (std::size_t b = kT0; b < extent_.size(); ++b) {
            s.buffers += extent_[b] != 0 ? 1 : 0;
            s.work_elems = plus(s.work_elems, extent_[b]);
        }
        std::uint64_t data = 0;
        for (const auto &[key, bytes] : tables_) {
            data = plus(data, bytes);
        }
        s.blob_bytes = blob_bytes(s, data);
        return s;
    }

  private:
    enum : unsigned { kIn, kOut, kT0, kT1, kT2, kCells };

    // Where a transform reads or writes: a buffer, through the map named `map` with `len` entries
    // when the name is not empty.
    struct place {
        unsigned buf;
        std::string map;
        std::uint64_t len;
    };

    std::uint64_t ops_ = 0;
    std::map<std::string, std::uint64_t> tables_; // name -> data bytes
    std::array<std::uint64_t, 6> extent_{};       // per buffer, IN and OUT unused
    std::uint64_t top_ = 0;                       // the cells of the open Rader blocks

    void reads(const place &p)
    {
        if (!p.map.empty()) {
            tables_.emplace("read " + p.map, index_bytes(p.len));
        }
    }
    void writes(const place &p)
    {
        if (!p.map.empty()) {
            tables_.emplace("write " + p.map, index_bytes(p.len));
        }
    }
    void values(const std::string &name, std::uint64_t len)
    {
        tables_.emplace(name, complex_bytes(len));
    }
    void twiddles(std::uint64_t s, std::uint64_t r)
    {
        values("twiddles " + str(s) + " " + str(r), times(s, r));
    }

    unsigned temp(std::uint64_t elems, unsigned a, unsigned b)
    {
        unsigned t = kT0;
        while (t == a || t == b) {
            ++t;
        }
        extent_[t] = std::max(extent_[t], elems);
        return t;
    }

    // The output of a step with `left` steps after it, of n*V elements.
    place step(std::uint64_t left, std::uint64_t elems, const place &cur, const place &dst)
    {
        if (left == 0) {
            return dst;
        }
        if (left % 2 == 0 && cur.buf != dst.buf) {
            return {dst.buf, "", 0};
        }
        return {temp(elems, cur.buf, dst.buf), "", 0};
    }

    // Returns the element-steps of t's ops per vector of t (W(P) is linear in the vectors).
    std::uint64_t walk(const tree &t, std::uint64_t B, std::uint64_t m, const place &src,
                       const place &dst)
    {
        const std::uint64_t V = times(B, m);
        switch (t.kind) {
        case candidate::codelet:
        case candidate::direct:
            ++ops_;
            reads(src);
            writes(dst);
            if (t.kind == candidate::direct && t.n > 1) {
                values("roots " + str(t.n), t.n);
                return t.n * t.n;
            }
            return t.n;
        case candidate::cooley_tukey:
            return split(t, B, m, src, dst);
        case candidate::good_thomas:
            return coprime(t, B, m, src, dst);
        case candidate::rader_unpadded:
        case candidate::rader_padded:
            return rader_block(t, B, m, src, dst);
        case candidate::bluestein:
            return bluestein_block(t, B, m, src, dst);
        case candidate::adapter: {
            const place x{temp(times(t.n, V), src.buf, dst.buf), "", 0};
            ++ops_;
            if (t.adapter == adapter_kind::to_scratch) {
                reads(src);
                return plus(t.n, walk(t.children[0], B, m, x, dst));
            }
            writes(dst);
            return plus(t.n, walk(t.children[0], B, m, src, x));
        }
        }
        throw std::logic_error("fcp::planner::general_size: unknown kind");
    }

    std::uint64_t split(const tree &t, std::uint64_t B, std::uint64_t m, const place &src,
                        const place &dst)
    {
        const bool dit = t.order == split_order::dit;
        const std::size_t k = t.radices.size();
        const std::uint64_t elems = times(t.n, times(B, m));
        std::uint64_t work = 0;
        std::uint64_t l = 1;
        place cur = src;
        for (std::size_t i = 0; i < k; ++i) {
            const std::uint64_t r = t.radices[i];
            const std::uint64_t after = t.n / (l * r);
            const bool free = dit ? i == 0 : i + 1 == k;
            const tree leaf = is_fixed_radix(t.radices[i]) ? codelet_node(r) : direct_node(r);
            const tree *child = pass_child(t, i);
            const tree &pass = child != nullptr ? *child : leaf;
            const place out = step(k - 1 - i, elems, cur, dst);
            if (!free) {
                twiddles(dit ? l : after, r);
                if (pass.kind != candidate::codelet) { // a CMUL of its own
                    ++ops_;
                    work = plus(work, t.n);
                }
            }
            work = plus(work, times(t.n / r, walk(pass, times(l, B), times(after, m), cur, out)));
            cur = out;
            l *= r;
        }
        return work;
    }

    std::uint64_t coprime(const tree &t, std::uint64_t B, std::uint64_t m, const place &src,
                          const place &dst)
    {
        if (t.variant != gt_variant::scratch) {
            throw std::logic_error("fcp::planner::general_size: the general emitter has no "
                                   "Good-Thomas variant but scratch");
        }
        const std::size_t k = t.children.size();
        const std::uint64_t V = times(B, m);
        const std::uint64_t elems = times(t.n, V);
        std::string factors;
        for (const tree &c : t.children) {
            factors += str(c.n) + "*";
        }
        const place gather{src.buf, "gt " + factors + " " + str(V) + ";" + src.map, elems};
        const place scatter{dst.buf, "gt " + factors + " " + str(B) + " " + str(m) + ";" + dst.map,
                            elems};
        std::uint64_t work = 0;
        std::uint64_t before = 1;
        place cur = gather;
        for (std::size_t i = 0; i < k; ++i) {
            const tree &c = t.children[i];
            const std::uint64_t after = t.n / (before * c.n);
            const place out = step(k - 1 - i, elems, cur, scatter);
            work =
                plus(work, times(t.n / c.n, walk(c, times(B, before), times(m, after), cur, out)));
            cur = out;
            before *= c.n;
        }
        return work;
    }

    std::uint64_t rader_block(const tree &t, std::uint64_t B, std::uint64_t m, const place &src,
                              const place &dst)
    {
        const std::uint64_t V = times(B, m);
        const std::uint64_t q = t.n;
        const std::uint64_t N = t.m;
        const bool padded = t.kind == candidate::rader_padded;
        const place gather{src.buf, "rader " + str(q) + " " + str(V) + ";" + src.map, times(q, V)};
        top_ = plus(top_, times(2, V));
        extent_[kCells] = std::max(extent_[kCells], top_);
        // x_0 out, A_0 out, A_0 back, the ADDB over q outputs.
        ops_ += 4;
        std::uint64_t work = 3 + q;
        if (!src.map.empty()) {
            reads(gather); // the x_0 COPY
        }
        place first_src = gather;
        if (padded) { // a COPY of q - 1 elements and a ZERO of the other N - q + 1
            ops_ += 2;
            work += N;
            reads(gather);
            first_src = {temp(times(N, V), src.buf, dst.buf), "", 0};
        }
        if (!t.fuse) {
            ++ops_;
            work += N;
        }
        values("rader kernel " + str(q) + " " + str(N), N);
        const place a{temp(times(N, V), first_src.buf, dst.buf), "", 0};
        work = plus(work, walk(t.children[0], V, 1, first_src, a));
        const place d{temp(times(std::max(N, q), V), a.buf, dst.buf), "", 0};
        work = plus(work, walk(t.children[1], V, 1, a, d));
        writes({dst.buf, "rader " + str(q) + " " + str(B) + " " + str(m) + ";" + dst.map,
                times(q, V)});
        top_ -= times(2, V);
        return work;
    }

    std::uint64_t bluestein_block(const tree &t, std::uint64_t B, std::uint64_t m, const place &src,
                                  const place &dst)
    {
        const std::uint64_t V = times(B, m);
        const std::uint64_t M = t.m;
        const std::uint64_t elems = times(M, V);
        // The CMULs by the chirp (n, twice) and the kernel (M); a ZERO of M - n if there are any.
        ops_ += M > t.n ? 4 : 3;
        std::uint64_t work = t.n + 2 * M;
        const place r{temp(elems, src.buf, dst.buf), "", 0};
        reads(src);
        values("chirp " + str(t.n), t.n);
        const place a{temp(elems, r.buf, dst.buf), "", 0};
        work = plus(work, walk(t.children[0], V, 1, r, a));
        values("bluestein kernel " + str(t.n) + " " + str(M), M);
        const place d{temp(elems, a.buf, dst.buf), "", 0};
        work = plus(work, walk(t.children[1], V, 1, a, d));
        reads({d.buf, "reversal " + str(t.n) + " " + str(M) + " " + str(V), times(t.n, V)});
        writes(dst);
        return work;
    }
};

// ---- The entry points -------------------------------------------------------------------------

// Whether some node's tree is a plain Stockham split that stockham() writes: GENERIC only on the
// twiddle-free pass (format v1 has no GENERIC DFT with twiddles), and no other child.
bool stockham_writes(const tree &t)
{
    if (t.children.size() > 1 || (t.children.size() == 1 && !is_leaf(t.children[0]))) {
        return false;
    }
    const std::size_t free_pass = t.order == split_order::dit ? 0 : t.radices.size() - 1;
    for (std::size_t i = 0; i < t.radices.size(); ++i) {
        if (i != free_pass && !is_fixed_radix(t.radices[i])) {
            return false;
        }
    }
    return true;
}

plan_size stockham_size(const entry_point &e, std::uint64_t n)
{
    const std::size_t k = e.radices.size();
    const std::size_t free_pass = e.order == split_order::dit ? 0 : k - 1;
    plan_size s;
    s.ops = k;
    s.buffers = k >= 2 ? 3 : 2;
    s.work_elems = k >= 2 ? n : 0;
    std::uint64_t data = 0;
    std::uint64_t l = 1;
    for (std::size_t i = 0; i < k; ++i) {
        const std::uint64_t r = e.radices[i];
        if (i != free_pass) { // one table for the twiddles of all passes
            data = plus(data, complex_bytes(e.order == split_order::dit ? l * r : n / l));
            s.work = plus(s.work, n);
        } else if (e.generic_pass || !is_fixed_radix(e.radices[i])) {
            data = plus(data, complex_bytes(r));
            s.work = plus(s.work, times(n, r));
            ++s.tables;
        } else {
            s.work = plus(s.work, n);
        }
        l *= r;
    }
    s.tables += k >= 2 ? 1 : 0;
    s.blob_bytes = blob_bytes(s, data);
    return s;
}

// rader()'s plan (rader.md sections 4 and 8), level by level: every block of a level has the same
// tree, and level d has 2^d of them, one in each transform of each block above.
plan_size rader_size(const tree &root, bool in_place)
{
    plan_size s;
    s.buffers = 3; // IN, OUT and V
    std::uint64_t data = 0;
    std::set<std::pair<std::uint64_t, std::uint64_t>> twiddles; // (l, r)
    std::set<std::uint64_t> roots;
    std::uint64_t B = 1;
    std::uint64_t blocks = 1;
    std::uint64_t copies = in_place ? 1 : 0; // blocks that copy x_0 out of their input first
    for (const tree *t = &root;;) {
        const bool padded = t->kind == candidate::rader_padded;
        const tree &inner = t->children[0];
        const std::uint64_t N = t->m;
        const bool leaf = is_leaf(inner);
        const std::size_t passes = leaf ? 1 : inner.radices.size();
        // Per block: the copy, form (b)'s gather and zeros, the CMUL unless folded, the ADDB.
        std::uint64_t ops = (padded ? 2 : 0) + (t->fuse ? 0 : 1) + 1;
        std::uint64_t work = (padded ? N : 0) + (t->fuse ? 0 : N) + t->n;
        // Twice: the passes of one transform, a nested block's own ops left to its level.
        if (leaf) {
            ops += 2;
            work += 2 * (inner.kind == candidate::codelet ? N : N * N);
            if (inner.kind == candidate::direct) {
                roots.insert(N);
            }
        }
        std::uint64_t l = 1;
        for (std::size_t i = 0; i < inner.radices.size(); ++i) {
            const unsigned r = inner.radices[i];
            if (i > 0) {
                twiddles.emplace(l, r);
            }
            if (is_fixed_radix(r)) {
                ops += 2;
                work += 2 * N;
            } else if (r <= kRadixMax) { // GENERIC, after a CMUL by the twiddles if there are any
                ops += i > 0 ? 4 : 2;
                work += 2 * (N * r + (i > 0 ? N : 0));
                roots.insert(r);
            }
            l *= r;
        }
        s.ops = plus(s.ops, plus(times(blocks, ops), copies));
        s.work = plus(s.work, times(B, plus(times(blocks, work), copies)));

        // V holds A_0, the N outputs and, where a block copies it, x_0; then one or two buffers
        // of the transforms.
        const std::uint64_t cells = t != &root || in_place ? 2 : 1;
        const bool one_buffer = passes == 1 || (!padded && t->fuse && passes == 2);
        const std::uint64_t buffers = one_buffer ? 1 : 2;
        s.buffers += buffers;
        s.work_elems = plus(s.work_elems, times(B, N + cells + buffers * N));

        // The kernel, the output map, and one gather per place the level's blocks read from:
        // through the gathers of the blocks around them, or from a CMUL's output.
        std::uint64_t depth = 0;
        for (std::uint64_t x = blocks; x > 1; x /= 2) {
            ++depth;
        }
        s.tables += 2 + depth + 1;
        data = plus(data, complex_bytes(N));
        data = plus(data, index_bytes(times(t->n, B)));
        data = plus(data, times(depth + 1, index_bytes(times(t->n - 1, B))));

        if (leaf || inner.children.empty()) {
            break;
        }
        B = times(B, inner.n / inner.radices[0]);
        copies = padded ? 0 : blocks; // the first transform's blocks read through the gather
        blocks = times(blocks, 2);
        t = &inner.children[0];
    }
    for (const auto &[l, r] : twiddles) {
        data = plus(data, complex_bytes(l * r));
    }
    for (const std::uint64_t r : roots) {
        data = plus(data, complex_bytes(r));
    }
    s.tables += twiddles.size() + roots.size();
    s.blob_bytes = blob_bytes(s, data);
    return s;
}

// ---- Checks that compose.hpp reports as std::invalid_argument ---------------------------------

constexpr std::uint64_t kKernelMax = std::uint64_t{1} << 28; // kernel_fft's largest length

void check_kernel_depths(const std::string &who, const tree &t)
{
    // A longer M has no K, and no plan either: both transforms need M work elements.
    if (t.kernel_depth && t.m <= kKernelMax && *t.kernel_depth != kernel_fft_depth(t.m)) {
        throw std::invalid_argument(
            who + "a convolution of length M = " + str(t.m) +
            " records K = " + str(*t.kernel_depth) +
            ", but the planner's kernel FFT has K = " + str(kernel_fft_depth(t.m)));
    }
    for (const tree &c : t.children) {
        check_kernel_depths(who, c);
    }
}

void clear_kernel_depths(tree &t)
{
    t.kernel_depth.reset();
    for (tree &c : t.children) {
        clear_kernel_depths(c);
    }
}

// Whether a and b are one tree, K aside.
bool same_shape(tree a, tree b)
{
    clear_kernel_depths(a);
    clear_kernel_depths(b);
    return a == b;
}

// A good_thomas node of another variant than scratch, somewhere in t.
bool has_other_variant(const tree &t)
{
    return (t.kind == candidate::good_thomas && t.variant != gt_variant::scratch) ||
           std::any_of(t.children.begin(), t.children.end(), has_other_variant);
}

bool longest_m_fits(const tree &t)
{
    return t.m <= kKernelMax && std::all_of(t.children.begin(), t.children.end(), longest_m_fits);
}

// The caps in the order first_over reports them.
struct cap {
    v1_limit limit;
    std::uint64_t plan_size::*value;
    const char *unit;
};
constexpr cap kCaps[] = {
    {v1_limit::ops, &plan_size::ops, "ops"},
    {v1_limit::buffers, &plan_size::buffers, "buffers"},
    {v1_limit::tables, &plan_size::tables, "tables"},
    {v1_limit::work_elems, &plan_size::work_elems, "work elements"},
    {v1_limit::work, &plan_size::work, "element-steps of work (rule W1)"},
    {v1_limit::blob_bytes, &plan_size::blob_bytes, "blob bytes"},
};

} // namespace

std::optional<v1_limit> first_over(const plan_size &s, const plan_caps &caps)
{
    for (const cap &c : kCaps) {
        if (s.*c.value > caps.max.*c.value) {
            return c.limit;
        }
    }
    return std::nullopt;
}

plan_size size_of(const format::plan &p)
{
    plan_size s;
    s.ops = p.ops.size();
    s.tables = p.tables.size();
    s.buffers = p.buffers.size();
    s.work_elems = p.work_elems;
    std::uint64_t data = 0;
    for (const format::table &t : p.tables) {
        data += t.kind == format::kTabComplex ? complex_bytes(t.len()) : index_bytes(t.len());
    }
    s.blob_bytes = blob_bytes(s, data);
    for (const format::op &o : p.ops) {
        unsigned elems[3] = {};
        op_schema(o.opcode, o.radix, o.op_flags, elems);
        std::uint64_t steps = std::max(elems[0], elems[1]);
        steps = (o.op_flags & format::kDftGeneric) != 0 ? steps * steps : steps;
        for (const std::uint32_t c : o.counts) {
            steps = times(steps, c);
        }
        s.work = plus(s.work, steps);
    }
    return s;
}

plan_size general_size(const tree &t, bool in_place)
{
    return measurer().run(t, in_place);
}

std::optional<entry_point> named(const tree &t)
{
    using function = entry_point::function;
    entry_point e;
    const auto if_same = [&](const tree &its) {
        return same_shape(t, its) ? std::optional<entry_point>(e) : std::nullopt;
    };
    if (!longest_m_fits(t)) {
        return std::nullopt; // the *_tree functions would look for its K
    }
    try {
        switch (t.kind) {
        case candidate::direct:
            e.f = function::direct;
            return e;
        case candidate::codelet:
            e.f = function::stockham;
            e.radices = {static_cast<unsigned>(t.n)};
            return if_same(stockham_tree(t.n, e.radices, e.order, e.generic_pass));
        case candidate::cooley_tukey:
            if (!stockham_writes(t)) {
                return std::nullopt;
            }
            e.f = function::stockham;
            e.radices = t.radices;
            e.order = t.order;
            e.generic_pass = !t.children.empty();
            return if_same(stockham_tree(t.n, e.radices, e.order, e.generic_pass));
        case candidate::good_thomas: {
            const tree &a = t.children[0];
            const tree &b = t.children[1];
            if (t.children.size() != 2 || !is_leaf(a)) {
                return std::nullopt;
            }
            e.n1 = a.n;
            e.variant = t.variant;
            if (is_leaf(b)) {
                e.f = function::good_thomas;
                e.n2 = b.n;
                return if_same(good_thomas_tree(e.n1, e.n2, e.variant));
            }
            if (b.kind != candidate::cooley_tukey || b.radices.size() != 2 ||
                b.radices[0] > kRadixMax || b.radices[1] > kRadixMax || b.n <= kRadixMax) {
                return std::nullopt;
            }
            e.f = function::good_thomas_ct;
            e.radices = b.radices;
            return if_same(good_thomas_ct_tree(e.n1, b.radices[0], b.radices[1]));
        }
        case candidate::rader_unpadded:
        case candidate::rader_padded: {
            e.f = function::rader;
            e.rader.form = t.kind == candidate::rader_padded ? rader_form::b : rader_form::a;
            e.rader.m = t.kind == candidate::rader_padded ? t.m : 0;
            e.rader.fuse = t.fuse;
            // The nested blocks share one form, and one of them may fuse where t cannot.
            const tree *block = &t;
            for (bool first = true;; first = false) {
                const tree &inner = block->children[0];
                if (inner.children.empty() || !is_rader(inner.children[0])) {
                    break;
                }
                block = &inner.children[0];
                if (first && block->kind == candidate::rader_padded) {
                    e.rader.child = rader_form::b;
                }
                e.rader.fuse = e.rader.fuse || block->fuse;
            }
            return if_same(rader_tree(t.n, e.rader));
        }
        case candidate::bluestein:
            e.f = function::bluestein;
            e.bluestein.m = t.m;
            e.bluestein.inner = t.children[0].kind == candidate::direct ? bluestein_inner::generic
                                                                        : bluestein_inner::stockham;
            return if_same(bluestein_tree(t.n, e.bluestein));
        case candidate::adapter:
            return std::nullopt;
        }
    } catch (const unlowerable &) {
        // The entry point has a tree for these arguments only where it has a plan.
    }
    return std::nullopt;
}

std::optional<plan_size> entry_size(const entry_point &e, const tree &t, bool in_place)
{
    if (e.f == entry_point::function::stockham) {
        return stockham_size(e, t.n);
    }
    if (e.f == entry_point::function::rader) {
        return rader_size(t, in_place);
    }
    return std::nullopt;
}

lowering_choice choose_lowering(const char *who, const tree &t, bool in_place)
{
    const std::string name = std::string("fcp::planner::") + who + ": ";
    try {
        validate_tree(t);
    } catch (const ir_violation &e) {
        throw std::invalid_argument(name + e.what());
    }
    if (t.kind == candidate::adapter && t.adapter == adapter_kind::in_place_by_copy && !in_place) {
        throw std::invalid_argument(
            name + "an in_place_by_copy adapter at the root serves an IN_PLACE request, and this "
                   "one is out of place");
    }
    check_kernel_depths(name, t);

    lowering_choice c;
    c.entry = named(t);
    if (c.entry) {
        const bool no_form = c.entry->f == entry_point::function::good_thomas &&
                             t.variant == gt_variant::direct && in_place;
        const std::optional<plan_size> size = entry_size(*c.entry, t, in_place);
        if (!no_form && (!size || !first_over(*size))) {
            return c;
        }
        // Good-Thomas direct IN_PLACE falls to the scope rule below. A Rader chain whose own
        // buffers pass 14 SCRATCH may still fit the general emitter, which takes at most 4.
        c.entry.reset();
    }
    if (has_other_variant(t)) {
        c.refused = v1_limit::scope;
        c.why = "Good-Thomas in the variants direct and rotated is lowered only as good_thomas() "
                "writes it: at the root, with the two leaves good_thomas_tree() gives it, and "
                "direct only out of place";
        return c;
    }
    const plan_size size = general_size(t, in_place);
    c.refused = first_over(size);
    for (const cap &x : kCaps) {
        if (c.refused == x.limit) {
            c.why = "its plan would have " + str(size.*x.value) + " " + x.unit +
                    ", and plan format v1 takes at most " + str(plan_caps{}.max.*x.value);
        }
    }
    return c;
}

bool lowerable(const tree &t, bool in_place)
{
    return !choose_lowering("lowerable", t, in_place).refused;
}

tree with_kernel_depths(tree t)
{
    if (is_rader(t) || t.kind == candidate::bluestein) {
        t.kernel_depth = kernel_fft_depth(t.m);
    }
    for (tree &c : t.children) {
        c = with_kernel_depths(std::move(c));
    }
    return t;
}

} // namespace fcp::planner
