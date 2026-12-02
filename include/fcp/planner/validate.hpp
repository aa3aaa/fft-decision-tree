// The IR validator (M2, PR P3; docs/plan.md section 3): the planner's own invariants for a tree
// (tree.hpp) and the plan it was lowered to.
//
// It asserts planner invariants, not safety: fcp_load does those, so a bug injected in M3 still
// reaches the verifier (docs/plan.md section 5). Each check throws ir_violation naming the first
// violation it finds.
#pragma once

#include "fcp/plan.hpp"
#include "fcp/planner/tree.hpp"

#include <stdexcept>
#include <string>

namespace fcp::planner {

// What every check below throws: a planner invariant broken, so a planner bug. A logic_error, as
// errors.hpp asks of every bug, and neither not_implemented nor invalid_argument, so a test can
// tell a rejection from a stub or a malformed request.
class ir_violation : public std::logic_error {
  public:
    explicit ir_violation(const std::string &what) : std::logic_error(what) {}
};

// ---- The innermost-stride rule (docs/plan.md section 3, Batch dimension) ---------------------

// The executor stages op o, one invocation at a time, in the work area past the plan's SCRATCH:
// a DFT that is GENERIC or has an INDEXED DST or SRC. This is exactly the condition of
// core/load.c (exec_work_elems) and core/exec.c (the choice of exec_dft_staged).
bool is_staged(const format::op &o);

// Whether o meets the rule "lowering makes the innermost (SIMD) batch stride 1 on at least one
// of SRC and DST": o has no loop (ndims == 0); or o is staged (is_staged), because a staged op
// copies each invocation into contiguous stage blocks, so no codelet ever runs on its strides
// (decision D15; good-thomas.md, Batch stride); or SRC or DST is a slot (AFFINE or INDEXED) with
// strides[0] == 1. An INDEXED stride of 1 counts as unit for an element-wise op (CMUL, COPY,
// ZERO, SUM, ADDB): its addresses walk the index table at stride 1. AUX never counts.
bool has_unit_stream(const format::op &o);

// Throws ir_violation naming the first op of p that does not meet has_unit_stream. M1's
// check_innermost_stride (planner.hpp) is this rule.
void check_unit_streams(const format::plan &p);

// ---- The tree and the plan -------------------------------------------------------------------

// Tree well-formedness, at every node (tree.hpp says what each kind holds), using numtheory.hpp:
//   - the kind and enum fields are in range; every field a kind does not use is at its default
//     (stray_field); every n is >= 1, and every n and M at most 2^32 - 1, the largest length a
//     format v1 field holds (no format limit beyond that: lowering and fcp_load apply those);
//   - products: a cooley_tukey node's radices multiply to n, a good_thomas node's factors too;
//   - coprimality: good_thomas factors pairwise coprime, each >= 2;
//   - primality: a Rader node's p is an odd prime;
//   - M in its allowed set: p - 1 in form (a); the 7-smooth lengths in [2p - 3, next power of
//     two] in form (b) and [2n - 1, next power of two] for Bluestein (docs/plan.md section 3);
//   - the children: their number, and each child's n (the pass's radix, the factor, M, or n);
//   - a cooley_tukey node's children in the one form tree.hpp gives them (none, the twiddle-free
//     pass's, or one per pass), and a child for a radix above 64; every other radix in [2, 64];
//     fuse only where the kernel can be folded (tree.hpp).
void validate_tree(const tree &t);

// validate_tree, then the header against the tree (n == t.n, and flags exactly INVERSE as
// `inverse` asks and IN_PLACE as `in_place` asks; an in_place_by_copy adapter at the root needs
// IN_PLACE), then check_unit_streams over every op. It checks invariants, not that p is t's
// lowering op for op (the lowering's own tests do that), so M1's COPY ending passes against the
// tree of the default ending (tree.hpp).
void validate(const tree &t, const format::plan &p, bool inverse, bool in_place);

} // namespace fcp::planner
