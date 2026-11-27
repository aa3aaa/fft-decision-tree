// B1 (M2, PR P13; docs/plan.md section 4): the op-count DP with the report's cost formulas as
// written, a model-v1 planner (docs/prereg.md section 2). A first sketch; its rules wait on
// decision D1.
#pragma once

#include "fcp/planner/tree.hpp"

#include <cstdint>

namespace fcp::planner {

// True until PR P13 lands, which sets it false. The registry (baselines.hpp) lists B1 as
// pending while it is true; it lives here so that only this baseline's own PR edits it.
inline constexpr bool kB1Pending = true;

// B1's tree for n, lowered in the given direction and placement.
planned_tree b1(std::uint64_t n, bool inverse, bool in_place);

} // namespace fcp::planner
