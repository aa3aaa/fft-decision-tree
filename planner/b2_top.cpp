// Stage B's top plans (b2_top.hpp, docs/fit.md section 4). b2_ranking itself is in b2.cpp, beside
// the DP whose pieces it costs.

#include "b2_top.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/counts.hpp"

#include <cstdio>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace fcp::planner::model {

namespace {

std::string id_of(std::size_t i)
{
    char buf[16];
    std::snprintf(buf, sizeof buf, "t%02zu", i);
    return buf;
}

} // namespace

top_plans stage_b_top(space::plan_space &space, std::uint64_t n, const fixed_theta &t,
                      const feature_params &params, std::size_t each)
{
    top_plans out;
    top::b1prime_ranking b1;
    std::vector<top::found> first = top::least(space, n, b1, each, {}, {}, &out.b1prime);
    std::set<std::vector<std::uint8_t>> taken;
    for (const top::found &f : first) {
        const format::plan p = lower(f.chosen, false, false);
        if (top::cost_t{objective(op_counts(p))} != f.cost) {
            throw std::logic_error("fcp::planner::model::stage_b_top: B1′'s count of " +
                                   to_text(f.chosen) + " is not its plan's");
        }
        taken.insert(format::serialize(p));
    }
    b2_ranking b2(t, params);
    std::vector<top::found> second = top::least(
        space, n, b2, each,
        [&](const tree &u) { return taken.count(format::serialize(lower(u, false, false))) != 0; },
        {}, &out.b2);
    for (const top::found &f : second) {
        if (cost(t, features_of(shapes_of(lower(f.chosen, false, false)), params)) != f.cost) {
            throw std::logic_error("fcp::planner::model::stage_b_top: B2's prediction of " +
                                   to_text(f.chosen) + " is not its plan's");
        }
    }
    for (top::found &f : first) {
        out.plans.push_back({id_of(out.plans.size() + 1), false, std::move(f)});
    }
    for (top::found &f : second) {
        out.plans.push_back({id_of(out.plans.size() + 1), true, std::move(f)});
    }
    return out;
}

} // namespace fcp::planner::model
