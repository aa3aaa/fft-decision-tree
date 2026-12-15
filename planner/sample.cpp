// Stage B's training sample (sample.hpp, docs/planners/sample.md).

#include "sample.hpp"

#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fcp::planner::sample {

length_draw draw_length(space::plan_space &s, std::uint64_t n, const std::vector<listed> &tops,
                        const generator &g)
{
    if (tops.size() != kTopPlans) {
        throw std::invalid_argument("fcp::planner::sample: " + std::to_string(tops.size()) +
                                    " top plans at " + std::to_string(n) + ", not " +
                                    std::to_string(kTopPlans));
    }
    std::set<std::string> ids;
    std::vector<tree> top_trees;
    for (const listed &l : tops) {
        if (l.t.n != n || !ids.insert(l.id).second) {
            throw std::invalid_argument("fcp::planner::sample: top plan " + l.id + " at " +
                                        std::to_string(n) +
                                        " is of another length or repeats an id");
        }
        top_trees.push_back(l.t);
    }
    length_draw d;
    d.n = n;
    d.tops = tops;
    for (int f = 1; f <= 3; ++f) {
        seed_draw &sd = d.seeds[static_cast<std::size_t>(f - 1)];
        const std::function<std::uint64_t()> next = g(generator_start(f, n));
        sd.random = random_plans(s, n, f, top_trees, next, draw_rule::by_kind, &sd.random_st);
        std::vector<tree> taken;
        for (const random_plan &p : sd.random) {
            taken.push_back(p.t);
        }
        sd.near = neighbours(s, n, f, top_trees, taken, next, &sd.near_st);
    }
    // U4 over each seed's random plans and neighbours together.
    std::vector<std::vector<random_plan>> by_seed(3);
    for (std::size_t f = 0; f < 3; ++f) {
        by_seed[f] = d.seeds[f].random;
        for (const neighbour &nb : d.seeds[f].near) {
            by_seed[f].push_back(nb.plan);
        }
    }
    d.shared = shared_ids(by_seed);
    for (std::size_t f = 0; f < 3; ++f) {
        seed_draw &sd = d.seeds[f];
        for (std::size_t i = 0; i < sd.random.size(); ++i) {
            sd.random[i].id = by_seed[f][i].id;
        }
        for (std::size_t i = 0; i < sd.near.size(); ++i) {
            sd.near[i].plan.id = by_seed[f][sd.random.size() + i].id;
        }
    }
    return d;
}

std::vector<listed> seed_list(const length_draw &d, int f)
{
    if (f < 1 || f > 3) {
        throw std::invalid_argument("fcp::planner::sample: the fit seeds are 1 to 3, not " +
                                    std::to_string(f));
    }
    const seed_draw &sd = d.seeds[static_cast<std::size_t>(f - 1)];
    std::vector<listed> out = d.tops;
    for (const random_plan &p : sd.random) {
        out.push_back({p.id, p.t});
    }
    for (const neighbour &nb : sd.near) {
        out.push_back({nb.plan.id, nb.plan.t});
    }
    return out;
}

std::vector<listed> union_list(const length_draw &d)
{
    std::vector<listed> out;
    std::set<std::string> ids;
    for (int f = 1; f <= 3; ++f) {
        for (listed &l : seed_list(d, f)) {
            if (ids.insert(l.id).second) {
                out.push_back(std::move(l));
            }
        }
    }
    return out;
}

} // namespace fcp::planner::sample
