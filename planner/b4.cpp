// B4 (b4.hpp; docs/planners/b4.md).
#include "b4.hpp"

#include "natural.hpp"
#include "plan_space.hpp"

#include "fcp/planner/compose.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace fcp::planner::model {

namespace {

// Fastest first, a tie to the smaller plan bytes. Bytes are made for one run of equal times at a
// time and dropped after it, not kept for every plan (b4.hpp).
void rank(std::vector<b4_plan> &plans, bool inverse, bool in_place)
{
    std::stable_sort(plans.begin(), plans.end(),
                     [](const b4_plan &a, const b4_plan &b) { return a.time < b.time; });
    for (auto from = plans.begin(); from != plans.end();) {
        const auto to =
            std::find_if(from, plans.end(), [&](const b4_plan &p) { return p.time != from->time; });
        if (to - from > 1) {
            std::vector<std::pair<std::vector<std::uint8_t>, b4_plan>> tied;
            for (auto i = from; i != to; ++i) {
                std::vector<std::uint8_t> bytes =
                    format::serialize(lower(i->chosen, inverse, in_place));
                tied.emplace_back(std::move(bytes), std::move(*i));
            }
            std::stable_sort(tied.begin(), tied.end(),
                             [](const auto &a, const auto &b) { return a.first < b.first; });
            std::transform(tied.begin(), tied.end(), from,
                           [](auto &t) { return std::move(t.second); });
        }
        from = to;
    }
}

} // namespace

b4_result b4(std::uint64_t n, bool inverse, bool in_place, piece_timer &timer)
{
    space::plan_space ps;
    const space::natural count = ps.count(n, in_place); // throws outside [1, 2^20]
    measured_costs costs(timer);
    b4_result out;
    out.plans = count.decimal();
    out.every_plan = count <= space::natural(kB4EveryPlan);
    // The trees to time whole, each under its top-level choice.
    std::vector<std::pair<root_key, tree>> trees;
    if (out.every_plan) {
        for (std::uint64_t r = 0; r < count.to_u64(); ++r) {
            tree t = ps.at(n, in_place, space::natural(r));
            root_key k = key_of(t);
            trees.emplace_back(std::move(k), std::move(t));
        }
    } else {
        for (root_choice &c : dp_root_choices(n, in_place, costs, b3m_rules(inverse))) {
            trees.emplace_back(std::move(c.key), std::move(c.chosen));
        }
    }
    for (auto &[k, t] : trees) {
        tree depths = with_kernel_depths(t);
        if (!lowerable(depths, in_place)) {
            ++out.no_plan;
            continue;
        }
        const cost_t v = costs.whole(t, inverse, in_place);
        if (v == kNoCost) {
            continue;
        }
        out.ranked.push_back({std::move(depths), v, std::move(k)});
    }
    rank(out.ranked, inverse, in_place);
    out.pieces = costs.pieces();
    out.wholes = costs.wholes();
    out.untimed = std::move(costs.left_out());
    return out;
}

} // namespace fcp::planner::model
