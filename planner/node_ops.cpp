// The ops of each piece of a tree in a context, as compose.cpp emits them (node_ops.hpp).
#include "node_ops.hpp"

#include "builder.hpp"
#include "passes.hpp"

#include "fcp/planner/errors.hpp"

#include <numeric>
#include <stdexcept>
#include <string>

namespace fcp::planner::model {

using namespace fcp::format;

namespace {

// Stand-in ids. Only whether two slots of one op name the same buffer matters (bare()), so each
// piece uses: the node's src 0 (1, OUT, at the root of an IN_PLACE plan), its dst 1, temporaries 2
// and 3, the Rader cells 4.
constexpr std::uint8_t kSrc = 0, kDst = 1, kTempA = 2, kTempB = 3, kCells = 4;
constexpr std::uint8_t kTw = 0, kRoots = 1, kKernel = 2, kChirp = 3, kMapIn = 4, kMapOut = 5;

// compose.cpp's u32: no count, stride or offset of a plan v1 holds passes its work area's cap.
std::uint32_t u32(std::uint64_t v)
{
    if (v > (std::uint64_t{1} << 28)) {
        throw unlowerable(v1_limit::work_elems,
                          "fcp::planner::model: a transform on " + std::to_string(v) +
                              " elements, and plan format v1 takes at most 2^28");
    }
    return static_cast<std::uint32_t>(v);
}

std::uint8_t src_buf(const context &c)
{
    return c.in_place ? kDst : kSrc;
}

region place(std::uint8_t buf, bool mapped, std::uint8_t map)
{
    return mapped ? table_region(buf, map) : real_region(buf);
}

slot_spec slot(const region &r, std::vector<std::uint32_t> strides, std::uint32_t inner = 0)
{
    return r.table ? idx(r.buf, *r.table, 0, inner, std::move(strides))
                   : aff(r.buf, r.off, inner, std::move(strides));
}

// compose.cpp's copy(): positions [0, elems) of src to dst.
void copy(builder &b, const region &dst, const region &src, std::uint32_t elems)
{
    b.copy(slot(dst, {1}), slot(src, {1}), {elems});
}

// The ops the builder holds, as shapes, the trivial count of a twiddled DFT set to `trivial`.
void take(const builder &b, shape_list &out, std::uint64_t trivial = 0)
{
    for (const op &o : b.peek().ops) {
        op_shape s = bare(o);
        if (o.opcode == kOpDft && (o.op_flags & (kDftTwIn | kDftTwOut)) != 0) {
            s.trivial = trivial;
        }
        out.push_back(s);
    }
}

builder scratch_builder(bool in_place = false)
{
    return builder(1, false, in_place);
}

} // namespace

context root_context(std::uint64_t n, bool in_place)
{
    context c;
    c.n = n;
    c.in_place = in_place;
    return c;
}

std::uint64_t trivial_twiddles(std::uint64_t s, unsigned r)
{
    const std::uint64_t S = s * r;
    std::uint64_t count = s; // j = 0
    for (std::uint64_t j = 1; j < r; ++j) {
        const std::uint64_t step = S / std::gcd(S, 4 * j); // b must be a multiple of it
        count += (s - 1) / step + 1;
    }
    return count;
}

void leaf_ops(candidate kind, const context &c, shape_list &out)
{
    builder b = scratch_builder(c.in_place);
    const region s = place(src_buf(c), c.src_mapped, kMapIn);
    const region d = place(kDst, c.dst_mapped, kMapOut);
    if (c.n == 1) {
        copy(b, d, s, u32(c.B * c.m));
    } else {
        const auto r = static_cast<unsigned>(c.n);
        const pass_shape shape{r, 1, u32(c.m), u32(c.B)};
        if (kind == candidate::codelet) {
            codelet_pass(b, shape, s, d);
        } else {
            generic_dft_pass(b, shape, s, d, kRoots);
        }
    }
    take(b, out);
}

void codelet_dit(unsigned r, std::uint64_t l, std::uint64_t after, std::uint64_t B, std::uint64_t m,
                 bool edge_mapped, shape_list &out)
{
    builder b = scratch_builder();
    const std::uint32_t M = u32(after * m);
    codelet_pass(b, {r, u32(l), M, u32(B)}, real_region(kTempA),
                 place(kTempB, edge_mapped, kMapOut), twiddle_aux(kTw, r));
    take(b, out, B * M * trivial_twiddles(l, r));
}

void cmul_dit(unsigned r, std::uint64_t l, std::uint64_t after, std::uint64_t B, std::uint64_t m,
              shape_list &out)
{
    builder b = scratch_builder();
    pass_twiddle_cmul(b, {r, u32(l), u32(after * m), u32(B)}, real_region(kTempA), kTw);
    take(b, out);
}

void codelet_dif(unsigned r, std::uint64_t l, std::uint64_t after, std::uint64_t B, std::uint64_t m,
                 bool edge_mapped, shape_list &out)
{
    builder b = scratch_builder();
    const std::uint32_t e = u32(l * B);
    const std::uint32_t m32 = u32(m);
    const std::uint32_t a32 = u32(after);
    const std::uint32_t M = u32(after * m);
    const region s = place(kTempA, edge_mapped, kMapIn);
    const region d = real_region(kTempB);
    b.dft_tw(r, kDftTwOut, slot(d, {1, r * e, r * e * m32}, e), slot(s, {1, e, e * m32}, e * M),
             {e, m32, a32}, aff(kTw, 0, 1, {0, 0, r}));
    take(b, out, std::uint64_t{e} * m * trivial_twiddles(after, r));
}

void cmul_dif(unsigned r, std::uint64_t l, std::uint64_t after, std::uint64_t B, std::uint64_t m,
              shape_list &out)
{
    builder b = scratch_builder();
    const std::uint32_t e = u32(l * B);
    const std::uint32_t m32 = u32(m);
    const slot_spec x = aff(kTempB, 0, 0, {1, e, r * e, r * e * m32});
    b.cmul(x, x, aff(kTw, 0, 0, {0, 1, 0, r}), {e, r, m32, u32(after)});
    take(b, out);
}

void codelet_kernel(unsigned r, std::uint64_t after, std::uint64_t V, shape_list &out)
{
    builder b = scratch_builder();
    const std::uint32_t M = u32(after);
    codelet_pass(b, {r, 1, M, u32(V)}, real_region(kTempA), real_region(kTempB),
                 kernel_aux(kKernel, M));
    take(b, out); // a kernel is never exactly a fourth root of unity (docs/planners/b2.md)
}

void rader_pre(std::uint64_t q, std::uint64_t M, bool padded, const context &c, shape_list &out)
{
    builder b = scratch_builder();
    const std::uint32_t V = u32(c.B * c.m);
    const slot_spec to_x0 = aff(kCells, 0, 0, {1});
    if (c.src_mapped) {
        b.copy(to_x0, idx(src_buf(c), kMapIn, u32((q - 1) * V), 0, {1}), {V});
    } else {
        b.copy(to_x0, aff(src_buf(c), 0, 0, {1}), {V});
    }
    if (padded) {
        copy(b, real_region(kTempA), table_region(src_buf(c), kMapIn), u32((q - 1) * V));
        b.zero(aff(kTempA, u32((q - 1) * V), 0, {1}), {u32((M - (q - 1)) * V)});
    }
    take(b, out);
}

void rader_mid(std::uint64_t /*q*/, std::uint64_t M, bool fused, const context &c, shape_list &out)
{
    builder b = scratch_builder();
    const std::uint32_t V = u32(c.B * c.m);
    b.copy(aff(kCells, V, 0, {1}), aff(kTempA, 0, 0, {1}), {V}); // A_0
    if (!fused) {
        const slot_spec x = aff(kTempA, 0, 0, {1, V});
        b.cmul(x, x, aff(kKernel, 0, 0, {0, 1}), {V, u32(M)});
    }
    take(b, out);
}

void rader_post(std::uint64_t q, std::uint64_t /*M*/, const context &c, shape_list &out)
{
    builder b = scratch_builder();
    const std::uint32_t V = u32(c.B * c.m);
    b.copy(aff(kTempB, u32((q - 1) * V), 0, {1}), aff(kCells, V, 0, {1}), {V});
    const region o = table_region(kDst, kMapOut);
    b.addb(slot(o, {1, V}), aff(kTempB, 0, 0, {1, V}), aff(kCells, 0, 0, {1, 0}), {V, u32(q)});
    take(b, out);
}

void bluestein_pre(std::uint64_t M, const context &c, shape_list &out)
{
    builder b = scratch_builder();
    const std::uint32_t V = u32(c.B * c.m);
    const std::uint32_t n = u32(c.n);
    const std::uint32_t elems = u32(M * V);
    const region s = place(src_buf(c), c.src_mapped, kMapIn);
    b.cmul(aff(kTempA, 0, 0, {1, V}), slot(s, {1, V}), aff(kChirp, 0, 0, {0, 1}), {V, n});
    if (M > c.n) {
        b.zero(aff(kTempA, n * V, 0, {1}), {elems - n * V});
    }
    take(b, out);
}

void bluestein_mid(std::uint64_t M, const context &c, shape_list &out)
{
    builder b = scratch_builder();
    const std::uint32_t V = u32(c.B * c.m);
    const slot_spec x = aff(kTempB, 0, 0, {1, V});
    b.cmul(x, x, aff(kKernel, 0, 0, {0, 1}), {V, u32(M)});
    take(b, out);
}

void bluestein_post(std::uint64_t /*M*/, const context &c, shape_list &out)
{
    builder b = scratch_builder();
    const std::uint32_t B = u32(c.B);
    const std::uint32_t m = u32(c.m);
    const std::uint32_t n = u32(c.n);
    const std::uint32_t V = u32(c.B * c.m);
    const region from = table_region(kTempA, kMapIn); // the second transform's output, reversed
    const region to = place(kDst, c.dst_mapped, kMapOut);
    b.cmul(slot(to, {1, B, n * B}), slot(from, {1, V, B}), aff(kChirp, 0, 0, {0, 1, 0}), {B, n, m});
    take(b, out);
}

void adapter_copy(adapter_kind kind, const context &c, shape_list &out)
{
    builder b = scratch_builder(c.in_place);
    const std::uint32_t elems = u32(c.n * c.B * c.m);
    if (kind == adapter_kind::to_scratch) {
        copy(b, real_region(kTempA), place(src_buf(c), c.src_mapped, kMapIn), elems);
    } else {
        copy(b, place(kDst, c.dst_mapped, kMapOut), real_region(kTempA), elems);
    }
    take(b, out);
}

context pass_context(const context &c, unsigned r, std::uint64_t l, std::uint64_t after, bool first,
                     bool last)
{
    context p;
    p.n = r;
    p.B = l * c.B;
    p.m = after * c.m;
    p.src_mapped = first && c.src_mapped;
    p.dst_mapped = last && c.dst_mapped;
    return p;
}

context factor_context(const context &c, std::uint64_t ni, std::uint64_t before,
                       std::uint64_t after, bool first, bool last)
{
    context p;
    p.n = ni;
    p.B = c.B * before;
    p.m = c.m * after;
    p.src_mapped = first; // the input map, composed with src's if it has one
    p.dst_mapped = last;  // the output map
    return p;
}

context transform_context(const context &c, std::uint64_t M, bool first_mapped)
{
    context p;
    p.n = M;
    p.B = c.B * c.m;
    p.m = 1;
    p.src_mapped = first_mapped;
    return p;
}

// ---- Whole trees --------------------------------------------------------------------------------

namespace {

void walk(const tree &t, const context &c, shape_list &out);

// compose.cpp's split(); folded: pass 1 takes a Rader kernel.
void walk_split(const tree &t, const context &c, shape_list &out, bool folded)
{
    const bool dit = t.order == split_order::dit;
    const std::size_t k = t.radices.size();
    std::uint64_t l = 1;
    for (std::size_t i = 0; i < k; ++i) {
        const unsigned r = t.radices[i];
        const std::uint64_t after = t.n / (l * r);
        const bool free = dit ? i == 0 : i + 1 == k;
        const tree *child = nullptr;
        if (t.children.size() > 1 || (t.children.size() == 1 && free)) {
            child = &t.children[t.children.size() > 1 ? i : 0];
        }
        const tree own = is_fixed_radix(r) ? codelet_node(r) : direct_node(r);
        const tree &pass = child != nullptr ? *child : own;
        if (pass.kind == candidate::codelet && (!free || (i == 0 && folded))) {
            if (folded && i == 0) {
                codelet_kernel(r, after, c.B, out);
            } else if (dit) {
                codelet_dit(r, l, after, c.B, c.m, i + 1 == k && c.dst_mapped, out);
            } else {
                codelet_dif(r, l, after, c.B, c.m, i == 0 && c.src_mapped, out);
            }
        } else {
            if (!free && dit) {
                cmul_dit(r, l, after, c.B, c.m, out);
            }
            walk(pass, pass_context(c, r, l, after, i == 0, i + 1 == k), out);
            if (!free && !dit) {
                cmul_dif(r, l, after, c.B, c.m, out);
            }
        }
        l *= r;
    }
}

void walk(const tree &t, const context &c, shape_list &out)
{
    switch (t.kind) {
    case candidate::codelet:
    case candidate::direct:
        leaf_ops(t.kind, c, out);
        return;
    case candidate::cooley_tukey:
        walk_split(t, c, out, false);
        return;
    case candidate::good_thomas: {
        if (t.variant != gt_variant::scratch) {
            throw std::invalid_argument("fcp::planner::model::general_shapes: a Good-Thomas node "
                                        "of a variant other than scratch");
        }
        std::uint64_t before = 1;
        const std::size_t k = t.children.size();
        for (std::size_t i = 0; i < k; ++i) {
            const tree &f = t.children[i];
            walk(f, factor_context(c, f.n, before, t.n / (before * f.n), i == 0, i + 1 == k), out);
            before *= f.n;
        }
        return;
    }
    case candidate::rader_unpadded:
    case candidate::rader_padded: {
        const bool padded = t.kind == candidate::rader_padded;
        rader_pre(t.n, t.m, padded, c, out);
        walk(t.children[0], transform_context(c, t.m, !padded), out);
        rader_mid(t.n, t.m, t.fuse, c, out);
        if (t.fuse) {
            walk_split(t.children[1], transform_context(c, t.m, false), out, true);
        } else {
            walk(t.children[1], transform_context(c, t.m, false), out);
        }
        rader_post(t.n, t.m, c, out);
        return;
    }
    case candidate::bluestein:
        bluestein_pre(t.m, c, out);
        walk(t.children[0], transform_context(c, t.m, false), out);
        bluestein_mid(t.m, c, out);
        walk(t.children[1], transform_context(c, t.m, false), out);
        bluestein_post(t.m, c, out);
        return;
    case candidate::adapter: {
        context inner = c;
        inner.in_place = false;
        if (t.adapter == adapter_kind::to_scratch) {
            adapter_copy(t.adapter, c, out);
            inner.src_mapped = false;
            walk(t.children[0], inner, out);
        } else {
            inner.dst_mapped = false;
            walk(t.children[0], inner, out);
            adapter_copy(t.adapter, c, out);
        }
        return;
    }
    }
    throw std::logic_error("fcp::planner::model::general_shapes: unknown kind");
}

} // namespace

shape_list general_shapes(const tree &t, bool in_place)
{
    shape_list out;
    walk(t, root_context(t.n, in_place), out);
    return out;
}

shape_list shapes_in(const tree &t, const context &c, bool folded)
{
    shape_list out;
    if (folded) {
        walk_split(t, c, out, true);
    } else {
        walk(t, c, out);
    }
    return out;
}

void m1_pass(unsigned r, std::uint64_t l, std::uint64_t m, split_order order, m1_kind kind,
             bool in_place_on_out, shape_list &out)
{
    builder b = scratch_builder();
    const std::uint32_t l32 = u32(l);
    const std::uint32_t m32 = u32(m);
    const std::uint8_t dst = in_place_on_out ? kTempA : kTempB;
    // stockham.cpp: element j of invocation (b, a) is src[b + l*a + (l*m)*j]; output k goes to
    // dst[b + (l*r)*a + l*k].
    const slot_spec s = aff(kTempA, 0, u32(l * m), {1, l32});
    const slot_spec d = aff(dst, 0, l32, {1, u32(l * r)});
    const std::vector<std::uint32_t> counts{l32, m32};
    std::uint64_t trivial = 0;
    if (kind == m1_kind::plain) {
        b.dft(r, d, s, counts);
    } else if (kind == m1_kind::generic) {
        b.generic_dft(r, d, s, b.roots(r), counts);
    } else if (order == split_order::dit) { // T[j*l + b] = w_{l*r}^(j*b), m invocations each
        b.dft_tw(r, kDftTwIn, d, s, counts, aff(kTw, 0, l32, {1, 0}));
        trivial = m * trivial_twiddles(l, r);
    } else { // T[k*m + a] = w_{r*m}^(a*k), l invocations each
        b.dft_tw(r, kDftTwOut, d, s, counts, aff(kTw, 0, m32, {0, 1}));
        trivial = l * trivial_twiddles(m, r);
    }
    take(b, out, trivial);
}

} // namespace fcp::planner::model
