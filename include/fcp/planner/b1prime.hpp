// B1' (M2, PR P10; docs/plan.md section 4): the op-count DP with exact counts, a model-v1 planner
// (docs/prereg.md section 2). docs/planners/b1prime.md derives the counts, the DP and its tie
// order.
//
// It minimises the integer objective add + mul + 2*fma (counts.hpp) of the EXECUTED counts over the
// candidates of docs/plan.md section 3, padded ones only where N has a prime factor above 7. Ties
// are everywhere, and a fixed order decides them, so the tree is the same in every run and build.
//
// What it promises:
//   - for N <= 2^20, the minimum over all trees lowerable() accepts, and always a plan. Some of
//   them
//     have nodes that are no candidates, adapters and padded nodes at 7-smooth lengths. None of
//     these is ever cheaper (b1prime.md section 2);
//   - for N <= 2^28, the minimum over all trees whose convolution lengths are at most 2^28 (which
//     leaves something out only above 2^27), or unlowerable: the caps of format v1 hold for whole
//     trees, so the DP cannot skip on them, and it looks for no second best.
#pragma once

#include "fcp/planner/counts.hpp"
#include "fcp/planner/tree.hpp"

#include <cstdint>

namespace fcp::planner {

// False since PR P10. The registry (baselines.hpp) lists B1prime as pending while it is true.
inline constexpr bool kB1primePending = false;

// What lower(t, *, *) executes for one vector, that is, for t on its own: the closed forms of
// docs/planners/b1prime.md section 1. t is any tree validate_tree accepts, lowerable or not; other
// trees throw what it throws. Throws std::overflow_error past 2^64 - 1, which no tree with a plan
// comes near.
//
// Inside a plan, a node run on k vectors executes k * tree_count(node), and on top of it the
// twiddles its parent folds into its codelets: {0, 2r, 2r}, 6r in the objective, per invocation
//   - of a codelet of radix r that is a twiddled pass of a split;
//   - of pass 1, of radix r, of the second transform of a Rader node with `fuse`.
// In rehearsal mode (docs/prereg.md section 2) an op count stands in for the time of a node whose
// length is a test length. It is that of the run that is not timed: k * tree_count(node), and these
// twiddles where that run has them.
op_count tree_count(const tree &t);

struct counted_tree {
    tree chosen;    // K recorded (with_kernel_depths)
    op_count count; // tree_count(chosen)
};

// B1''s tree for n, with its count. It depends on neither direction nor placement: no count does,
// and the trees it makes lower in all four. n = 1 gives `direct 1` with count 0. Throws
// std::invalid_argument for n = 0 or n > 2^28, before any work.
counted_tree b1prime_tree(std::uint64_t n);

// That tree, lowered in the given direction and placement. Throws unlowerable (errors.hpp) when its
// plan passes a cap of format v1, which no n <= 2^20 does.
planned_tree b1prime(std::uint64_t n, bool inverse, bool in_place);

} // namespace fcp::planner
