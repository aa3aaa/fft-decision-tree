// B4, the restricted-exhaustive measured planner (docs/planners/b4.md; docs/prereg.md section 6,
// docs/prereg-deviations.md entries 9 to 11). With at most 5,000 plans at n it times every plan
// whole. Above that it times every top-level choice whole: a split's order and first radix, a
// Good-Thomas node's ordered factors, a convolution's kind and M (B3m's lengths), a leaf, an
// adapter, each with the rest of its tree as B3m's DP chose it. Its pieces and B3m's are timed by
// the same piece_timer, once per list of op shapes. Planner-internal, as b3m.hpp.
//
// B4 plans test lengths only in E0 and T0 (docs/prereg.md section 2). Every test and every other
// caller runs it on train or unlisted lengths, in rehearsal mode where the timer is the harness's.
#pragma once

#include "b3m.hpp"
#include "dp_costs.hpp"

#include "fcp/planner/tree.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fcp::planner::model {

// At most this many plans at n, B4 times every one (docs/prereg.md section 6).
inline constexpr std::uint64_t kB4EveryPlan = 5000;

// A timed plan, as its tree. The plan is lower(chosen, inverse, in_place), and B4 keeps none: the
// 603 of n = 516698 take 10 GB, the largest 45 MB.
struct b4_plan {
    tree chosen; // K recorded
    cost_t time = kNoCost;
    root_key key; // its top-level choice
};

struct b4_result {
    bool every_plan = false;      // at most kB4EveryPlan plans at n: each was timed whole
    std::string plans;            // the number of plans at n (the plan space's count), in decimal
    std::vector<b4_plan> ranked;  // the timed plans, fastest first, a tie to the smaller plan bytes
    std::size_t no_plan = 0;      // plans or top-level choices that lower() refuses: not timed
    std::size_t pieces = 0;       // distinct lists of op shapes the timer was asked about
    std::size_t wholes = 0;       // trees the timer was asked about whole
    std::vector<no_time> untimed; // pieces and trees with no time, each once, as met
};

// B4 for n: its plans in time order. Its choice is the first of them that passes the checks of
// docs/prereg.md section 4, which E0 runs in this order; ranked is empty when B4 has no plan.
// Throws std::invalid_argument for n outside [1, 2^20], and what the timer throws.
b4_result b4(std::uint64_t n, bool inverse, bool in_place, piece_timer &timer);

} // namespace fcp::planner::model
