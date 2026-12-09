// B2's prediction as the order of the top-plans search (top_plans.hpp, docs/planners/top-plans.md
// section 4): the prediction of a whole tree's plan, and a lower bound on it over the trees that
// complete a partial one, both from the pieces of B2's DP (b2.cpp holds both). Out of place only.
//
// A fitted planner: train and unlisted lengths only before step 1 of docs/prereg.md section 2.
#pragma once

#include "b2.hpp"
#include "top_plans.hpp"

#include "fcp/planner/tree.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace fcp::planner::model {

class b2_ranking final : public top::ranking {
  public:
    // t and params as B2 takes them (b2_options with dp_state::context).
    explicit b2_ranking(const fixed_theta &t, const feature_params &params = {});
    ~b2_ranking() override;
    b2_ranking(const b2_ranking &) = delete;
    b2_ranking &operator=(const b2_ranking &) = delete;

    // At most the prediction of the plan of every tree that completes p, out of place; p is the
    // whole tree being searched, its root at the root.
    top::cost_t bound(const top::partial &p) override;
    // The prediction of lower(t, false, false)'s plan, Σ q_f · φ_f (b2.hpp), without lowering t
    // unless an entry point other than stockham() names it. t has a plan.
    top::cost_t cost(const tree &t) override;

  private:
    struct impl;
    std::unique_ptr<impl> m_;
};

// One of Stage B's top plans: its id (t01, t02, ...), which ranking took it, and what the search
// found (the tree, its cost under that ranking, its rank).
struct top_plan {
    std::string id;
    bool by_b2 = false;
    top::found f;
};

struct top_plans {
    std::vector<top_plan> plans;
    top::search_stats b1prime, b2; // the two searches
};

// Stage B's top plans of n (docs/fit.md section 4), out of place: the `each` plans with the least
// B1′ op count, then the `each` plans with the least prediction under t among the others (no plan
// with the bytes of one taken already), ties to the lower rank in space; ids in that order. Fewer
// when n has fewer plans. Each cost is checked against the lowered plan's (B1′: op_counts; B2:
// the features of its ops): std::logic_error if one differs.
top_plans stage_b_top(space::plan_space &space, std::uint64_t n, const fixed_theta &t,
                      const feature_params &params = {}, std::size_t each = 8);

} // namespace fcp::planner::model
