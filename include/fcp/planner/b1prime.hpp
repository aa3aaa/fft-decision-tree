// B1' (M2, PR P10; docs/plan.md section 4): the op-count DP with exact counts, a model-v1 planner
// (docs/prereg.md section 2). A first sketch.
//
// Candidates in a fixed, documented order (docs/plan.md section 3); padded candidates only when N
// has a prime factor above 7. The caps hold for whole trees (compose.hpp), so lowerable() is asked
// about the tree the DP chose, not about its candidates; an N whose tree has no plan is reported.
// The objective is add + mul + 2*fma of op_counts (counts.hpp) in integers, ties broken by the
// fixed order.
#pragma once

#include "fcp/planner/tree.hpp"

#include <cstdint>

namespace fcp::planner {

// True until PR P10 lands, which sets it false. The registry (baselines.hpp) lists B1prime as
// pending while it is true; it lives here so that only this baseline's own PR edits it.
inline constexpr bool kB1primePending = true;

// B1''s tree for n, lowered in the given direction and placement.
planned_tree b1prime(std::uint64_t n, bool inverse, bool in_place);

} // namespace fcp::planner
