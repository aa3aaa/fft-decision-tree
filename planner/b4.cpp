// B4 (b4.hpp; docs/planners/b4.md).
#include "b4.hpp"

#include "natural.hpp"
#include "plan_space.hpp"

#include "fcp/planner/compose.hpp"

#include <algorithm>
#include <numeric>
#include <utility>

namespace fcp::planner::model {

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
    std::vector<std::vector<std::uint8_t>> bytes;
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
        b4_plan p;
        p.plan = lower(depths, inverse, in_place);
        p.chosen = std::move(depths);
        p.time = v;
        p.key = std::move(k);
        bytes.push_back(format::serialize(p.plan));
        out.ranked.push_back(std::move(p));
    }
    std::vector<std::size_t> order(out.ranked.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        if (out.ranked[a].time != out.ranked[b].time) {
            return out.ranked[a].time < out.ranked[b].time;
        }
        return bytes[a] < bytes[b];
    });
    std::vector<b4_plan> ranked;
    ranked.reserve(order.size());
    for (const std::size_t i : order) {
        ranked.push_back(std::move(out.ranked[i]));
    }
    out.ranked = std::move(ranked);
    out.pieces = costs.pieces();
    out.wholes = costs.wholes();
    out.untimed = std::move(costs.left_out());
    return out;
}

} // namespace fcp::planner::model
