// The registry of the model-v1 op-count planners (docs/prereg.md section 2): B1' (b1prime.hpp),
// B1 (b1.hpp) and B0 (b0.hpp), by name, with their planning entry points and an explicit set of
// those still pending. The exit test plans every length with each entry through plan_each, so a
// baseline joins it when its PR lands and clears its own pending flag (kB1primePending and the
// others, in the baseline's own header), without touching the test or this registry; a missing
// baseline cannot pass silently (M2 critique B4). The pending set must be empty at the format
// freeze (M2, PR P15).
#pragma once

#include "fcp/planner/tree.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fcp::planner {

using baseline_fn = planned_tree (*)(std::uint64_t n, bool inverse, bool in_place);

struct baseline {
    std::string_view name; // "B1prime" (B1'), "B1", "B0"
    baseline_fn plan;
    bool pending; // its PR has not landed: plan() throws not_implemented
};

// B1prime, B1 and B0, in that order.
std::span<const baseline> baselines();

// The entry with this name. Throws std::out_of_range for any other name.
const baseline &find_baseline(std::string_view name);

// What planning a set of lengths with one baseline, in one direction and placement, gave. Every
// call lands in exactly one of planned, unlowerable, pending and failed.
struct baseline_tally {
    std::string name;
    std::size_t tried = 0;             // lengths planned
    std::size_t planned = 0;           // plans returned, each handed to `use`
    std::size_t unlowerable = 0;       // documented unlowerable trees (errors.hpp, a v1_limit)
    std::size_t pending = 0;           // not_implemented from a baseline marked pending
    std::size_t failed = 0;            // anything else
    std::vector<std::string> failures; // the first kMaxFailuresKept failures, described

    // Nothing failed. A documented unlowerable (any v1_limit, scope included) is not a failure,
    // so ok() holds for a baseline that planned nothing: a caller that needs plans, as the exit
    // test does, checks planned against tried as well.
    bool ok() const
    {
        return failed == 0;
    }
    // The counts on one line, then one line per kept failure.
    std::string report() const;
};

inline constexpr std::size_t kMaxFailuresKept = 16;

// Plans every n in ns with b, in the given direction and placement, and hands each plan to
// use(n, plan); exceptions from `use` propagate. A failure is:
//   - any exception from b.plan other than not_implemented (from a pending baseline) and
//     unlowerable with a v1_limit value;
//   - not_implemented from a baseline that is not marked pending;
//   - a plan from a baseline still marked pending (its flag is stale).
// An unlowerable is counted, not failed: the caller bounds the counts (see ok()). It prints
// nothing, so an aggregate case over test lengths prints nothing per length: the caller reports
// the tally once, at the end.
baseline_tally plan_each(const baseline &b, std::span<const std::uint64_t> ns, bool inverse,
                         bool in_place,
                         const std::function<void(std::uint64_t, const planned_tree &)> &use);

} // namespace fcp::planner
