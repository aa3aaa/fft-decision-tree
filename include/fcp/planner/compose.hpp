// Lowering a whole tree (M2, PR P7): every node kind, nested in any other, in plan format v1.
// docs/lowerings/composition.md derives the layouts, gives the exact sizes, and lists which trees
// have no plan and why.
//
// A tree that an entry point of M1 or M2 names (stockham, direct, good_thomas, good_thomas_ct,
// rader, bluestein: the tree equals that function's *_tree) lowers to that entry point's plan,
// byte for byte, so composition changes no plan that existed before it. Every other tree goes
// through one recursive emitter (planner/compose.cpp).
//
// What a caller has to know:
//   - false from lowerable() means "a correct algorithm that lower() has no plan for", and nothing
//     else. Either the plan would pass a cap of format v1, or the tree has a Good-Thomas node of
//     variant direct or rotated and is not good_thomas()'s own (v1_limit::scope: a limit of the
//     composer, not always of the format; the same split lowers as scratch). A malformed tree
//     throws, from both functions, so a search never skips its own bug.
//   - Placement is an argument: gt ... direct has no IN_PLACE form, and the work area of some trees
//     is larger IN_PLACE (an IN_PLACE plan cannot use OUT between its first two ops). Direction
//     changes table values only, never the answer.
//   - The caps on ops, tables, the work area, W and the blob are properties of the whole tree
//     (tables are shared), so a parent of lowerable trees can itself be unlowerable.
#pragma once

#include "fcp/plan.hpp"
#include "fcp/planner/tree.hpp"

namespace fcp::planner {

// The plan for t. Throws, before any table value is computed:
//   - std::invalid_argument where validate_tree refuses t (with its message); for an
//     in_place_by_copy adapter at the root with in_place false (that adapter serves IN_PLACE
//     requests); and for a kernel_depth other than the K the planner's kernel FFT has for that M
//     (kernel_fft_depth), since accuracy_depth(t) would then bound the wrong plan. A K that is not
//     recorded is fine: no byte depends on it;
//   - unlowerable (errors.hpp) for a well-formed tree without a plan, with the first limit it
//     passes in the order scope, ops, tables, work_elems, work, blob_bytes. No tree reaches the
//     caps on buffers, loop dimensions and indexed bases (composition.md).
format::plan lower(const tree &t, bool inverse, bool in_place);

// True exactly when lower(t, inverse, in_place) returns a plan, for either direction. Decided from
// the tree alone, by arithmetic on its exact sizes: nothing is emitted and no table is computed, so
// a test that compares the two is not vacuous. Throws what lower throws as std::invalid_argument.
bool lowerable(const tree &t, bool in_place);

// t with K = kernel_fft_depth(M) recorded in every Rader and Bluestein node, as accuracy_depth(t)
// needs and as rader_tree and bluestein_tree record it. A planner that builds trees from the make
// functions of tree.hpp calls it once, on the tree it chose. Throws std::invalid_argument for a
// node with M = 0 or M > 2^28, which has no K (and no plan).
tree with_kernel_depths(tree t);

} // namespace fcp::planner
