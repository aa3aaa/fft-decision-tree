// The ops a node of a tree emits itself, in a context, as the general emitter (planner/compose.cpp)
// emits them, written as op shapes (features.hpp): B2's DP costs each candidate by them
// (docs/planners/b2.md section 4). Planner-internal.
//
// Each piece below is the code of compose.cpp's emitter for that piece, run on a builder of its
// own with stand-in buffer and table ids. The pass functions are the same ones compose.cpp calls
// (passes.hpp); the rest repeats compose.cpp's calls with the same arguments. No table or index
// map is built. general_shapes() walks a whole tree with these pieces, in emit()'s order, so a
// test can hold its result against the ops emit_general() writes.
#pragma once

#include "fcp/planner/tree.hpp"
#include "features.hpp"

#include <cstdint>
#include <vector>

namespace fcp::planner::model {

// Where a node is emitted: V = B * m transforms of length n, in B adjacent vectors and m groups
// (compose.cpp's contract), from a place to a place, each a buffer or a buffer through an index
// map. in_place: the root of an IN_PLACE plan, whose src and dst are both OUT.
struct context {
    std::uint64_t n = 1;
    std::uint64_t B = 1;
    std::uint64_t m = 1;
    bool src_mapped = false;
    bool dst_mapped = false;
    bool in_place = false;
    friend bool operator==(const context &, const context &) = default;
};

// The root's context.
context root_context(std::uint64_t n, bool in_place);

// #{(b, j) : b < s, j < r, s*r divides 4*j*b}: the entries of pass_twiddles(s, r) that are exactly
// 1, -1, i or -i (twiddle.cpp's omega gives exactly those at the quarter turns).
std::uint64_t trivial_twiddles(std::uint64_t s, unsigned r);

using shape_list = std::vector<op_shape>;

// ---- The pieces ---------------------------------------------------------------------------------
// Each appends the ops of its piece to out. Each throws what the builder throws for an op that
// does not fit format v1 (unlowerable: more than 4 loops, or a count past 2^28), as the emitter
// would.

// A leaf in context c: `direct 1` (a COPY), `codelet n` or `direct n`.
void leaf_ops(candidate kind, const context &c, shape_list &out);

// A twiddled pass of a split, of radix r with l = the product of the radices before it and
// `after` that of those after, in a node of context (B, m). `edge`: the pass reads the node's
// src (DIF pass 1) or writes its dst (DIT pass k); mapped: that place is mapped.
//   codelet_dit:  the codelet with TW_IN (reads a temporary, writes the node's dst if edge);
//   cmul_dit:     the CMUL before a pass that is not a codelet (on a temporary);
//   codelet_dif:  the codelet with TW_OUT (reads the node's src if edge, writes a temporary);
//   cmul_dif:     the CMUL after a pass that is not a codelet (on a temporary).
void codelet_dit(unsigned r, std::uint64_t l, std::uint64_t after, std::uint64_t B, std::uint64_t m,
                 bool edge_mapped, shape_list &out);
void cmul_dit(unsigned r, std::uint64_t l, std::uint64_t after, std::uint64_t B, std::uint64_t m,
              shape_list &out);
void codelet_dif(unsigned r, std::uint64_t l, std::uint64_t after, std::uint64_t B, std::uint64_t m,
                 bool edge_mapped, shape_list &out);
void cmul_dif(unsigned r, std::uint64_t l, std::uint64_t after, std::uint64_t B, std::uint64_t m,
              shape_list &out);

// Pass 1 of a Rader node's second transform with its kernel folded in (fuse): the codelet of
// radix r with TW_IN, on V vectors, `after` the product of the other radices.
void codelet_kernel(unsigned r, std::uint64_t after, std::uint64_t V, shape_list &out);

// A Rader node (form (a) when M = q - 1 and not padded) in context c, around its two transforms.
// pre: before the first; mid: between them (without the kernel CMUL when fused); post: after.
void rader_pre(std::uint64_t q, std::uint64_t M, bool padded, const context &c, shape_list &out);
void rader_mid(std::uint64_t q, std::uint64_t M, bool fused, const context &c, shape_list &out);
void rader_post(std::uint64_t q, std::uint64_t M, const context &c, shape_list &out);

// A Bluestein node of length n and convolution length M in context c.
void bluestein_pre(std::uint64_t M, const context &c, shape_list &out);
void bluestein_mid(std::uint64_t M, const context &c, shape_list &out);
void bluestein_post(std::uint64_t M, const context &c, shape_list &out);

// An adapter's COPY: to_scratch before its child (from src), in_place_by_copy after it (to dst).
void adapter_copy(adapter_kind kind, const context &c, shape_list &out);

// ---- Contexts of children -----------------------------------------------------------------------

// Pass i of a split of radices r_1..r_k (l before it, `after` after it) in context c.
context pass_context(const context &c, unsigned r, std::uint64_t l, std::uint64_t after, bool first,
                     bool last);
// Factor i of a Good-Thomas node in context c: before and after are the products of the factors
// before and after it.
context factor_context(const context &c, std::uint64_t ni, std::uint64_t before,
                       std::uint64_t after, bool first, bool last);
// The transforms of a convolution of length M in context c: the first reads src through a map
// (Rader unpadded) or a temporary (the others).
context transform_context(const context &c, std::uint64_t M, bool first_mapped);

// ---- Whole trees --------------------------------------------------------------------------------

// The ops emit_general(t, inverse, in_place) writes, as shapes, in its order: t is well formed and
// every Good-Thomas node has the variant scratch.
shape_list general_shapes(const tree &t, bool in_place);

// The ops the general emitter writes for t emitted in context c (t's n is c.n). folded: t is the
// second transform of a Rader node with fuse, a DIT split whose pass 1 takes the kernel.
shape_list shapes_in(const tree &t, const context &c, bool folded = false);

// ---- M1's passes (planner/stockham.cpp) ---------------------------------------------------------

// What a pass of an M1 plan runs: its codelet without twiddles, its codelet with TW_IN (DIT) or
// TW_OUT (DIF), or the GENERIC DFT.
enum class m1_kind : std::uint8_t { plain, twiddled, generic };

// Pass (l, r, m) of stockham(): one DFT op over the loops (b, a), counts (l, m). in_place_on_out:
// the pass reads and writes OUT (the last pass of an odd k under IN_PLACE, M1's default ending),
// so its DST and SRC name one buffer.
void m1_pass(unsigned r, std::uint64_t l, std::uint64_t m, split_order order, m1_kind kind,
             bool in_place_on_out, shape_list &out);

} // namespace fcp::planner::model
