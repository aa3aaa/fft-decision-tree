// The audit sample of docs/prereg.md section 6: 64 plans per test length, drawn from B2's plan
// space (plan_space.hpp) by stratum, for Kendall τ_b, the prediction error and the held-out best.
// It does not depend on the model and times nothing, so it may run on any length (docs/prereg.md
// section 2). Frozen at model-v1 with the rest of the planner. Planner-internal: fcp_audit
// (audit_main.cpp) and the tests use it.
//
// The rule, as section 6 gives it:
//   - the generator restarts at kAuditSeed for each length;
//   - the strata are the root's candidate kind, 1 to 7 (docs/plan.md section 3; DIT and DIF are
//     both kind 3, and an adapter root takes its child's kind);
//   - the kAuditPlans places are dealt one at a time, round-robin over the strata in that order,
//     skipping any with no plans left; each place draws its plan when it is dealt;
//   - within a stratum, plans are drawn without replacement as ranks of the plan enumeration,
//     each rank below a count c by space::uniform_below;
//   - a length with at most kAuditPlans plans takes all of them.
//
// "Without replacement" is read this way: c is the number of the stratum's plans not yet taken,
// and the rank drawn, j < c, picks the j-th of those plans in rank order (from 0). So every place
// costs one draw, and a stratum can be emptied.
#pragma once

#include "natural.hpp"
#include "plan_space.hpp"

#include "fcp/planner/tree.hpp"

#include <cstdint>
#include <functional>
#include <vector>

namespace fcp::planner::audit {

inline constexpr std::uint64_t kAuditSeed = 0x4643504155444931ULL; // 'FCPAUDI1'
inline constexpr unsigned kAuditPlans = 64;

// The audit strata in their order: the candidate kinds 1 to 7.
inline constexpr candidate kStrata[] = {
    candidate::codelet,     candidate::direct,         candidate::cooley_tukey,
    candidate::good_thomas, candidate::rader_unpadded, candidate::rader_padded,
    candidate::bluestein,
};

struct audit_plan {
    unsigned place = 0; // the order it was dealt in, from 0 (rank order when all are taken)
    candidate stratum = candidate::direct;
    space::natural rank; // its rank among the plans of n (plan_space::at)
    tree t;              // plan_space::at(n, in_place, rank): no kernel_depth recorded
};

// The stratum of a root: its kind, or for an adapter its child's.
candidate stratum_of(const tree &t);

// The audit sample of n in the given placement, its draws taken from `next`. Section 6 asks for
// ref::SplitMix64 restarted at kAuditSeed for each n: fcp_audit does that (the planner does not
// link the reference). Throws what plan_space throws for an n outside [1, 2^20].
std::vector<audit_plan> audit_sample(space::plan_space &s, std::uint64_t n, bool in_place,
                                     const std::function<std::uint64_t()> &next);

} // namespace fcp::planner::audit
