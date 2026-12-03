// B1 (M2, PR P13; docs/plan.md section 4): the op-count DP with the report's cost formulas as
// written, a model-v1 planner (docs/prereg.md section 2). It chooses the tree those formulas call
// cheapest. They are not the counts its plans execute: B1' (b1prime.hpp) has those.
// docs/planners/b1.md states the formulas, the DP and what follows from them.
#pragma once

#include "fcp/planner/tree.hpp"

#include <cstdint>

namespace fcp::planner {

// True until PR P13 lands, which sets it false. The registry (baselines.hpp) lists B1 as
// pending while it is true; it lives here so that only this baseline's own PR edits it.
inline constexpr bool kB1Pending = true;

struct costed_tree {
    tree chosen;        // K recorded (with_kernel_depths)
    std::uint64_t cost; // what the report's formulas charge for it
};

// B1's tree for n, with its cost. It depends on neither direction nor placement. n = 1 gives
// `direct 1` with cost 0. Throws std::invalid_argument for n = 0 or n > 2^28, before any work, and
// unlowerable (errors.hpp) when every algorithm the formulas cover needs a convolution longer than
// 2^28, which no n <= 2^27 does.
costed_tree b1_tree(std::uint64_t n);

// That tree, lowered in the given direction and placement. Throws unlowerable when its plan passes
// a cap of format v1.
planned_tree b1(std::uint64_t n, bool inverse, bool in_place);

} // namespace fcp::planner
