// B0 (M2, PR P14; docs/plan.md section 4): the report's tree, a model-v1 planner (docs/prereg.md
// section 2), pinned by a unit test of its full tree for the 20 train lengths listed there. A
// first sketch; its rules wait on decisions D1 and D2.
#pragma once

#include "fcp/planner/tree.hpp"

#include <cstdint>

namespace fcp::planner {

// True until PR P14 lands, which sets it false. The registry (baselines.hpp) lists B0 as
// pending while it is true; it lives here so that only this baseline's own PR edits it.
inline constexpr bool kB0Pending = true;

// B0's tree for n, lowered in the given direction and placement.
planned_tree b0(std::uint64_t n, bool inverse, bool in_place);

} // namespace fcp::planner
