// The lowering of whole trees (fcp/planner/compose.hpp; docs/lowerings/composition.md): an entry
// point's own plan for a tree it names, and one recursive emitter for every other tree.
//
// The contract (composition.md section 2). emit(t, B, m, src, dst) emits V = B*m DFTs of length
// n = t.n, in B adjacent vectors and m groups:
//
//   - element j of vector beta < V is position j*V + beta of src;
//   - output k of vector beta = c + B*a (c < B, a < m) is position (k + n*a)*B + c of dst;
//   - a place is a buffer and an optional map: position i is element i, or element map[i];
//   - src.buf != dst.buf, except at the root of an IN_PLACE plan, where both are OUT;
//   - src is dead when emit returns, and may be overwritten before that, after its last read;
//     positions below n*V of dst.buf may hold working data until the last op;
//   - the last op writes all n*V positions of dst in one op.
//
// So a node that reorders its input or output never emits an op for it: it hands its child a place
// with a composed map, and the child's first or last op reads or writes through it. The last op
// writing everything is what makes such a map a PERM table that its op covers (rule D2).
#include "fcp/planner/compose.hpp"

#include "builder.hpp"
#include "compose_size.hpp"
#include "convolution.hpp"
#include "passes.hpp"

#include "fcp/planner.hpp"
#include "fcp/planner/direct.hpp"
#include "fcp/planner/goodthomas.hpp"
#include "fcp/planner/numtheory.hpp"
#include "fcp/planner/validate.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fcp::planner {

using namespace fcp::format;

namespace {

// A structural name: what a table or a map is, and its parameters. Two ops that need the same name
// share one table.
using key = std::vector<std::uint64_t>;

enum : std::uint64_t { // the first entry of a key
    kTwiddles,
    kRoots,
    kRaderKernel,
    kChirp,
    kBluesteinKernel,
    kGtIn,
    kGtOut,
    kRaderIn,
    kRaderOut,
    kReversal,
    kGivenIn, // the maps emit_in_context is given: no other name starts with either
    kGivenOut,
};

// No count, stride or offset of a plan v1 holds passes its work area's cap.
std::uint32_t u32(std::uint64_t v)
{
    if (v > (std::uint64_t{1} << 28)) {
        throw unlowerable(v1_limit::work_elems,
                          "fcp::planner::lower: a transform on " + std::to_string(v) +
                              " elements, and plan format v1 takes at most 2^28");
    }
    return static_cast<std::uint32_t>(v);
}

struct place {
    std::uint8_t buf = 0;
    key name; // of the map; empty without one
    std::shared_ptr<const std::vector<std::uint32_t>> map;
};

class emitter {
  public:
    emitter(const tree &t, bool inverse, bool in_place, const builder_limits &limits)
        : b_(u32(t.n), inverse, in_place, limits)
    {
        emit(t, 1, 1, real(in_place ? kOutId : kInId), real(kOutId));
        finish();
    }

    // t in a context of its own (emit_in_context): V = B*m transforms from IN, through src_map
    // when there is one, to OUT, through dst_map when there is one, in a plan of length t.n*B*m.
    // The caller has checked the sizes and the maps.
    emitter(const tree &t, std::uint64_t B, std::uint64_t m,
            const std::vector<std::uint32_t> *src_map, const std::vector<std::uint32_t> *dst_map,
            bool inverse, const builder_limits &limits)
        : b_(u32(t.n * B * m), inverse, false, limits)
    {
        emit(t, B, m, given(kInId, src_map, kGivenIn), given(kOutId, dst_map, kGivenOut));
        finish();
    }

    format::plan take()
    {
        return b_.take();
    }

  private:
    void finish()
    {
        if (cells_) {
            b_.reserve(*cells_, cells_high_);
        }
        b_.lay_out_scratch();
    }

    builder b_;
    std::array<std::optional<std::uint8_t>, 3> temps_;
    std::optional<std::uint8_t> cells_; // x_0 and A_0 of the open Rader blocks, stacked
    std::uint32_t cells_top_ = 0;
    std::uint32_t cells_high_ = 0;
    std::map<key, std::uint8_t> tables_;
    std::map<key, std::shared_ptr<const std::vector<std::uint32_t>>> maps_;

    // ---- Places ---------------------------------------------------------------------------------

    static place real(std::uint8_t buf)
    {
        place p;
        p.buf = buf;
        return p;
    }

    // buf, or buf through a map the caller gives, named by its tag alone.
    static place given(std::uint8_t buf, const std::vector<std::uint32_t> *map, std::uint64_t tag)
    {
        place p = real(buf);
        if (map != nullptr) {
            p.name = {tag};
            p.map = std::make_shared<const std::vector<std::uint32_t>>(*map);
        }
        return p;
    }

    // The place whose position i is position f(i) of p, i < len.
    place through(const place &p, key name, std::uint64_t len,
                  const std::function<std::uint64_t(std::uint64_t)> &f)
    {
        place out;
        out.buf = p.buf;
        out.name = std::move(name);
        out.name.insert(out.name.end(), p.name.begin(), p.name.end());
        auto &map = maps_[out.name];
        if (!map) {
            std::vector<std::uint32_t> v(u32(len));
            for (std::uint64_t i = 0; i < len; ++i) {
                const std::uint64_t at = f(i);
                v[i] = p.map ? p.map->at(at) : u32(at);
            }
            map = std::make_shared<const std::vector<std::uint32_t>>(std::move(v));
        }
        out.map = map;
        return out;
    }

    // p as the SRC or the DST of an op. Its map becomes a table when the first op uses it: a plain
    // index table for SRC, a PERM one for DST.
    region source(const place &p)
    {
        return p.map ? table_region(p.buf, index_table(p, false)) : real_region(p.buf);
    }
    region destination(const place &p)
    {
        return p.map ? table_region(p.buf, index_table(p, true)) : real_region(p.buf);
    }
    std::uint8_t index_table(const place &p, bool permutation)
    {
        key k{permutation ? 1u : 0u};
        k.insert(k.end(), p.name.begin(), p.name.end());
        return table(
            k, [&] { return permutation ? b_.index_table(*p.map, perm) : b_.index_table(*p.map); });
    }
    static slot_spec slot(const region &r, std::vector<std::uint32_t> strides,
                          std::uint32_t inner = 0)
    {
        return r.table ? idx(r.buf, *r.table, 0, inner, std::move(strides))
                       : aff(r.buf, r.off, inner, std::move(strides));
    }

    // ---- Tables ---------------------------------------------------------------------------------

    std::uint8_t table(const key &k, const std::function<std::uint8_t()> &make)
    {
        const auto it = tables_.find(k);
        return it != tables_.end() ? it->second : tables_.emplace(k, make()).first->second;
    }
    // Index tables start their key with 0 or 1, COMPLEX ones with 2.
    std::uint8_t values(key k, const std::function<std::vector<std::complex<double>>()> &make)
    {
        k.insert(k.begin(), 2);
        return table(k, [&] { return b_.complex_table(make()); });
    }
    // Entry b*r + j is omega_{s*r}^(j*b), b < s, j < r: a DIT pass with s = l, a DIF one with
    // s = the product of the radices after it.
    std::uint8_t twiddles(std::uint32_t s, unsigned r)
    {
        return values({kTwiddles, s, r}, [&] { return pass_twiddles(s, r, b_.inverse()); });
    }
    std::uint8_t roots(unsigned r)
    {
        return table({2, kRoots, r}, [&] { return b_.roots(r); });
    }
    std::uint8_t kernel(const tree &t) // of a Rader block
    {
        return values({kRaderKernel, t.n, t.m},
                      [&] { return rader_kernel(t.n, t.m, rader_input_map(t.n), b_.inverse()); });
    }

    // ---- Buffers --------------------------------------------------------------------------------

    // The lowest transient that is neither a nor b, with room for elems elements. While a nested
    // transform runs, the only transient its callers still need is its source, so avoiding two
    // buffers is enough at any depth, and there are never more than three.
    std::uint8_t temp(std::uint64_t elems, std::uint8_t a, std::uint8_t b)
    {
        for (std::optional<std::uint8_t> &t : temps_) {
            if (!t) {
                t = b_.deferred_scratch();
            }
            if (*t != a && *t != b) {
                b_.reserve(*t, u32(elems));
                return *t;
            }
        }
        throw std::logic_error("fcp::planner::lower: two buffers cannot exclude three transients");
    }

    // The output of a step with `left` steps after it in a chain that ends in dst. The last step
    // but one never writes dst.buf, so the last never reads what it writes.
    place step(std::size_t left, std::uint64_t elems, const place &cur, const place &dst)
    {
        if (left == 0) {
            return dst;
        }
        if (left % 2 == 0 && cur.buf != dst.buf) {
            return real(dst.buf);
        }
        return real(temp(elems, cur.buf, dst.buf));
    }

    // ---- Nodes ----------------------------------------------------------------------------------

    void emit(const tree &t, std::uint64_t B, std::uint64_t m, const place &src, const place &dst)
    {
        switch (t.kind) {
        case candidate::codelet:
        case candidate::direct:
            leaf(t, B, m, src, dst);
            return;
        case candidate::cooley_tukey:
            split(t, B, m, src, dst, nullptr);
            return;
        case candidate::good_thomas:
            coprime(t, B, m, src, dst);
            return;
        case candidate::rader_unpadded:
        case candidate::rader_padded:
            rader_block(t, B, m, src, dst);
            return;
        case candidate::bluestein:
            bluestein_block(t, B, m, src, dst);
            return;
        case candidate::adapter: {
            const std::uint32_t elems = u32(t.n * B * m);
            const place x = real(temp(elems, src.buf, dst.buf));
            if (t.adapter == adapter_kind::to_scratch) {
                copy(x, src, elems);
                emit(t.children[0], B, m, x, dst);
            } else {
                emit(t.children[0], B, m, src, x);
                copy(dst, x, elems);
            }
            return;
        }
        }
        throw std::logic_error("fcp::planner::lower: unknown kind");
    }

    // Positions [0, elems) of src to dst.
    void copy(const place &dst, const place &src, std::uint32_t elems)
    {
        const region s = source(src);
        const region d = destination(dst);
        b_.copy(slot(d, {1}), slot(s, {1}), {elems});
    }

    // One op: the codelet, the GENERIC DFT, or the COPY of length 1.
    void leaf(const tree &t, std::uint64_t B, std::uint64_t m, const place &src, const place &dst)
    {
        if (t.n == 1) {
            copy(dst, src, u32(B * m));
            return;
        }
        const auto r = static_cast<unsigned>(t.n);
        const pass_shape shape{r, 1, u32(m), u32(B)};
        const region s = source(src);
        const region d = destination(dst);
        if (t.kind == candidate::codelet) {
            codelet_pass(b_, shape, s, d);
        } else {
            generic_dft_pass(b_, shape, s, d, roots(r));
        }
    }

    // The passes of a split (stockham-ct.md) on V vectors. Pass i has radix r, l before it and
    // `after` after it, and is e = l*B adjacent vectors in after*m groups of the length-r DFT: the
    // nested transform's own layout, so a child, whatever it is, is one call. The twiddles of a
    // codelet pass are its TW flag; any other pass has a CMUL, on its input under DIT and on its
    // output under DIF. `folded`: the Rader block whose kernel pass 1 takes as its TW_IN.
    void split(const tree &t, std::uint64_t B64, std::uint64_t m64, const place &src,
               const place &dst, const tree *folded)
    {
        const bool dit = t.order == split_order::dit;
        const std::uint32_t B = u32(B64);
        const std::uint32_t m = u32(m64);
        const std::uint32_t elems = u32(t.n * B64 * m64);
        const std::size_t k = t.radices.size();
        std::uint32_t l = 1;
        place cur = src;
        for (std::size_t i = 0; i < k; ++i) {
            const unsigned r = t.radices[i];
            const std::uint32_t after = u32(t.n / (std::uint64_t{l} * r));
            const std::uint32_t e = l * B; // at most elems, as is every product below
            const std::uint32_t M = after * m;
            const bool free = dit ? i == 0 : i + 1 == k;
            const tree *child = nullptr; // null: the default leaf
            if (t.children.size() > 1 || (t.children.size() == 1 && free)) {
                child = &t.children[t.children.size() > 1 ? i : 0];
            }
            const tree own = is_fixed_radix(r) ? codelet_node(r) : direct_node(r);
            const tree &pass = child != nullptr ? *child : own;
            const place out = step(k - 1 - i, elems, cur, dst);
            if (pass.kind == candidate::codelet && (!free || (i == 0 && folded != nullptr))) {
                const region s = source(cur);
                const region d = destination(out);
                if (folded != nullptr && i == 0) {
                    codelet_pass(b_, {r, 1, M, B}, s, d, kernel_aux(kernel(*folded), M));
                } else if (dit) {
                    codelet_pass(b_, {r, l, M, B}, s, d, twiddle_aux(twiddles(l, r), r));
                } else {
                    b_.dft_tw(r, kDftTwOut, slot(d, {1, r * e, r * e * m}, e),
                              slot(s, {1, e, e * m}, e * M), {e, m, after},
                              aff(twiddles(after, r), 0, 1, {0, 0, r}));
                }
            } else {
                if (!free && dit) {
                    pass_twiddle_cmul(b_, {r, l, M, B}, real_region(cur.buf), twiddles(l, r));
                }
                emit(pass, e, M, cur, out);
                if (!free && !dit) {
                    const slot_spec x = aff(out.buf, 0, 0, {1, e, r * e, r * e * m});
                    b_.cmul(x, x, aff(twiddles(after, r), 0, 0, {0, 1, 0, r}), {e, r, m, after});
                }
            }
            cur = out;
            l *= r;
        }
    }

    // Good-Thomas with k coprime factors (good-thomas.md section 7): the first stage reads through
    // the Ruritanian map, the last writes through the CRT map, and there are no twiddles.
    void coprime(const tree &t, std::uint64_t B, std::uint64_t m, const place &src,
                 const place &dst)
    {
        if (t.variant != gt_variant::scratch) {
            throw std::logic_error("fcp::planner::lower: the general emitter has no Good-Thomas "
                                   "variant but scratch");
        }
        const std::uint64_t n = t.n;
        const std::uint64_t V = B * m;
        const std::uint64_t elems = n * V;
        const std::size_t k = t.children.size();
        key factors{k};
        for (const tree &c : t.children) {
            factors.push_back(c.n);
        }
        key in{kGtIn, V};
        in.insert(in.end(), factors.begin(), factors.end());
        key out{kGtOut, B, m};
        out.insert(out.end(), factors.begin(), factors.end());

        // Position J*V + beta, J = (j_1, ..., j_k) with j_1 most significant, is input
        // sum_i (n/n_i) j_i mod n.
        const place gather = through(src, in, elems, [&](std::uint64_t pos) {
            std::uint64_t J = pos / V;
            std::uint64_t j = 0;
            for (std::size_t i = k; i-- > 0;) {
                const std::uint64_t ni = t.children[i].n;
                j = (j + n / ni * (J % ni)) % n;
                J /= ni;
            }
            return j * V + pos % V;
        });
        // Position (K + n*a)*B + c, K = k_1 + n_1 k_2 + n_1 n_2 k_3 + ..., is output k = the
        // residue mod n with k = k_i mod n_i: the sum of k_i e_i, e_i = 1 mod n_i and 0 mod the
        // others.
        std::vector<std::uint64_t> e;
        for (const tree &c : t.children) {
            const std::uint64_t rest = n / c.n;
            e.push_back(rest * mod_inverse(rest % c.n, c.n) % n);
        }
        const place scatter = through(dst, out, elems, [&](std::uint64_t pos) {
            const std::uint64_t cell = pos / B;
            std::uint64_t K = cell % n;
            std::uint64_t out_k = 0;
            for (std::size_t i = 0; i < k; ++i) {
                const std::uint64_t ni = t.children[i].n;
                out_k = (out_k + K % ni * e[i]) % n;
                K /= ni;
            }
            return (out_k + cell / n * n) * B + pos % B;
        });

        std::uint64_t before = 1;
        place cur = gather;
        for (std::size_t i = 0; i < k; ++i) {
            const tree &c = t.children[i];
            const place next = step(k - 1 - i, elems, cur, scatter);
            emit(c, B * before, m * (n / (before * c.n)), cur, next);
            cur = next;
            before *= c.n;
        }
    }

    // Rader's algorithm (rader.md): a correlation of length q - 1 by two transforms of length N.
    void rader_block(const tree &t, std::uint64_t B, std::uint64_t m, const place &src,
                     const place &dst)
    {
        const std::uint64_t q = t.n;
        const std::uint64_t N = t.m;
        const std::uint32_t V = u32(B * m);
        const bool padded = t.kind == candidate::rader_padded;
        const std::vector<std::uint32_t> power = rader_input_map(q); // g^mu

        // The correlation's input a_mu = x[g^mu], and x_0 after it.
        const place gather = through(src, {kRaderIn, q, V}, q * V, [&](std::uint64_t pos) {
            const std::uint64_t mu = pos / V;
            return (mu < q - 1 ? power[mu] : 0) * std::uint64_t{V} + pos % V;
        });
        const std::uint32_t x0 = cells_top_;
        const std::uint32_t a0 = x0 + V;
        cells_top_ = u32(std::uint64_t{a0} + V);
        cells_high_ = std::max(cells_high_, cells_top_);

        if (!cells_) {
            cells_ = b_.deferred_scratch();
        }
        const slot_spec to_x0 = aff(*cells_, x0, 0, {1});
        if (src.map) {
            const region g = source(gather);
            b_.copy(to_x0, idx(g.buf, *g.table, u32((q - 1) * V), 0, {1}), {V});
        } else {
            b_.copy(to_x0, aff(src.buf, 0, 0, {1}), {V});
        }

        place first = gather;
        if (padded) {
            first = real(temp(N * V, src.buf, dst.buf));
            copy(first, gather, u32((q - 1) * V));
            b_.zero(aff(first.buf, u32((q - 1) * V), 0, {1}), {u32((N - (q - 1)) * V)});
        }
        const place a = real(temp(N * V, first.buf, dst.buf));
        emit(t.children[0], V, 1, first, a);
        b_.copy(aff(*cells_, a0, 0, {1}), aff(a.buf, 0, 0, {1}), {V}); // A_0, before the kernel

        const place d = real(temp(std::max(N, q) * V, a.buf, dst.buf));
        if (t.fuse) {
            split(t.children[1], V, 1, a, d, &t);
        } else {
            const slot_spec x = aff(a.buf, 0, 0, {1, V});
            b_.cmul(x, x, aff(kernel(t), 0, 0, {0, 1}), {V, u32(N)});
            emit(t.children[1], V, 1, a, d);
        }

        // D_mu, mu < q - 1, is output g^mu less x_0; A_0 takes the next position, as output 0's.
        b_.copy(aff(d.buf, u32((q - 1) * V), 0, {1}), aff(*cells_, a0, 0, {1}), {V});
        const place scatter = through(dst, {kRaderOut, q, B, m}, q * V, [&](std::uint64_t pos) {
            const std::uint64_t mu = pos / V;
            const std::uint64_t beta = pos % V;
            return ((mu < q - 1 ? power[mu] : 0) + q * (beta / B)) * B + beta % B;
        });
        const region out = destination(scatter);
        b_.addb(slot(out, {1, V}), aff(d.buf, 0, 0, {1, V}), aff(*cells_, x0, 0, {1, 0}),
                {V, u32(q)});
        cells_top_ = x0;
    }

    // Bluestein's algorithm (bluestein.md): a convolution with the chirp by two transforms of
    // length M, the second leaving it reversed.
    void bluestein_block(const tree &t, std::uint64_t B64, std::uint64_t m64, const place &src,
                         const place &dst)
    {
        const std::uint64_t M = t.m;
        const std::uint32_t n = u32(t.n);
        const std::uint32_t B = u32(B64);
        const std::uint32_t m = u32(m64);
        const std::uint32_t V = u32(B64 * m64);
        const std::uint32_t elems = u32(M * V);
        const auto chirp = [&] {
            return values({kChirp, n}, [&] { return bluestein_chirp(n, b_.inverse()); });
        };

        const place r = real(temp(elems, src.buf, dst.buf));
        const region s = source(src);
        b_.cmul(aff(r.buf, 0, 0, {1, V}), slot(s, {1, V}), aff(chirp(), 0, 0, {0, 1}), {V, n});
        if (M > n) {
            b_.zero(aff(r.buf, n * V, 0, {1}), {elems - n * V});
        }
        const place a = real(temp(elems, r.buf, dst.buf));
        emit(t.children[0], V, 1, r, a);
        const std::uint8_t kernel = values({kBluesteinKernel, n, M}, [&] {
            return bluestein_kernel(bluestein_chirp(n, b_.inverse()), M, b_.inverse());
        });
        const slot_spec x = aff(a.buf, 0, 0, {1, V});
        b_.cmul(x, x, aff(kernel, 0, 0, {0, 1}), {V, u32(M)});
        const place d = real(temp(elems, a.buf, dst.buf));
        emit(t.children[1], V, 1, a, d);

        const place reversed =
            through(d, {kReversal, n, M, V}, std::uint64_t{n} * V,
                    [&](std::uint64_t pos) { return (M - pos / V) % M * V + pos % V; });
        const region from = source(reversed);
        const region to = destination(dst);
        b_.cmul(slot(to, {1, B, n * B}), slot(from, {1, V, B}), aff(chirp(), 0, 0, {0, 1, 0}),
                {B, n, m});
    }
};

format::plan call(const entry_point &e, const tree &t, bool inverse, bool in_place)
{
    switch (e.f) {
    case entry_point::function::direct:
        return direct(t.n, inverse, in_place);
    case entry_point::function::stockham: {
        stockham_options opt;
        opt.inverse = inverse;
        opt.in_place = in_place;
        opt.tw = e.order == split_order::dit ? twiddles::dit : twiddles::dif;
        opt.generic_pass = e.generic_pass;
        return stockham(t.n, e.radices, opt);
    }
    case entry_point::function::good_thomas:
        return good_thomas(e.n1, e.n2, e.variant, inverse, in_place);
    case entry_point::function::good_thomas_ct:
        return good_thomas_ct(e.n1, e.radices[0], e.radices[1], inverse, in_place);
    case entry_point::function::rader: {
        rader_options opt = e.rader;
        opt.inverse = inverse;
        opt.in_place = in_place;
        return rader(t.n, opt);
    }
    case entry_point::function::bluestein: {
        bluestein_options opt = e.bluestein;
        opt.inverse = inverse;
        opt.in_place = in_place;
        return bluestein(t.n, opt);
    }
    }
    throw std::logic_error("fcp::planner::lower: unknown entry point");
}

} // namespace

format::plan emit_general(const tree &t, bool inverse, bool in_place, const builder_limits &limits)
{
    return emitter(t, inverse, in_place, limits).take();
}

format::plan emit_in_context(const tree &t, std::uint64_t B, std::uint64_t m,
                             const std::vector<std::uint32_t> *src_map,
                             const std::vector<std::uint32_t> *dst_map, bool inverse,
                             const builder_limits &limits)
{
    validate_tree(t);
    if (B == 0 || m == 0) {
        throw std::invalid_argument("fcp::planner::emit_in_context: B and m must be at least 1");
    }
    constexpr std::uint64_t cap = std::uint64_t{1} << 28;
    if (t.n > cap || B > cap / t.n || m > cap / (t.n * B)) {
        throw unlowerable(v1_limit::work_elems,
                          "fcp::planner::emit_in_context: a context of more than 2^28 elements, "
                          "and plan format v1 takes at most 2^28");
    }
    const std::uint64_t extent = t.n * B * m;
    if (src_map != nullptr &&
        (src_map->size() != extent || std::any_of(src_map->begin(), src_map->end(),
                                                  [&](std::uint32_t i) { return i >= extent; }))) {
        throw std::invalid_argument("fcp::planner::emit_in_context: src_map needs " +
                                    std::to_string(extent) + " entries, each below that");
    }
    if (dst_map != nullptr) {
        std::vector<bool> hit(extent, false);
        bool is_perm = dst_map->size() == extent;
        for (std::size_t i = 0; is_perm && i < dst_map->size(); ++i) {
            const std::uint32_t at = (*dst_map)[i];
            is_perm = at < extent && !hit[at];
            if (is_perm) {
                hit[at] = true;
            }
        }
        if (!is_perm) {
            throw std::invalid_argument("fcp::planner::emit_in_context: dst_map is not a "
                                        "permutation of [0, " +
                                        std::to_string(extent) + ")");
        }
    }
    return emitter(t, B, m, src_map, dst_map, inverse, limits).take();
}

format::plan lower(const tree &t, bool inverse, bool in_place)
{
    const lowering_choice c = choose_lowering("lower", t, in_place);
    if (c.refused) {
        throw unlowerable(*c.refused, "fcp::planner::lower: a tree of length " +
                                          std::to_string(t.n) + ": " + c.why);
    }
    if (c.entry) {
        return call(*c.entry, t, inverse, in_place);
    }
    format::plan p = emit_general(t, inverse, in_place);
    // lowerable() promised a plan of exactly these sizes.
    if (size_of(p) != general_size(t, in_place)) {
        throw std::logic_error("fcp::planner::lower: the plan's sizes differ from general_size's");
    }
    check_unit_streams(p);
    return p;
}

} // namespace fcp::planner
