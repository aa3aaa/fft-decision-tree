// Stage B's training sample (docs/fit.md section 4, docs/planners/sample.md): for each train
// length, the top 16 and, for each of the three fit seeds, 6 random plans (random_plans.hpp) and
// 10 neighbours (neighbours.hpp), as the plan lists fcp_fit reads (one per seed) and fcp_stageb
// times (their union). Model-free and untimed: the top 16 come from fcp_top16's list.
#pragma once

#include "neighbours.hpp"
#include "plan_space.hpp"
#include "random_plans.hpp"

#include "fcp/planner/tree.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace fcp::planner::sample {

inline constexpr std::size_t kTopPlans = 16;

// One line of a plan list.
struct listed {
    std::string id;
    tree t;
};

struct seed_draw {
    std::vector<random_plan> random; // ids f<f>u01 ..., or a lower seed's (U4)
    std::vector<neighbour> near;     // ids f<f>n01 ..., or a lower seed's (U4)
    random_stats random_st;
    neighbour_stats near_st;
};

struct length_draw {
    std::uint64_t n = 0;
    std::vector<listed> tops; // as given
    std::array<seed_draw, 3> seeds;
    std::size_t shared = 0; // ids U4 changed
};

// The generator's words from a start: for Stage B, SplitMix64 (the planner does not link the
// reference, so the caller supplies it).
using generator = std::function<std::function<std::uint64_t()>(std::uint64_t start)>;

// The sample of n. For each seed f in turn, one generator started at generator_start(f, n) draws
// the random plans (by kind, with the top plans taken) and then the neighbours (with the top plans
// and those random plans taken). Then U4 runs over each seed's random plans and neighbours
// together. std::invalid_argument unless there are kTopPlans top plans, all of length n, with
// ids that differ; otherwise throws what random_plans and neighbours throw.
length_draw draw_length(space::plan_space &s, std::uint64_t n, const std::vector<listed> &tops,
                        const generator &g);

// Seed f's list at n: the top plans, then its random plans, then its neighbours.
std::vector<listed> seed_list(const length_draw &d, int f);

// The list fcp_stageb times at n: the top plans, then each seed's random plans and neighbours in
// seed order, each id once. U4 gives one plan one id, so no two lines have the same bytes.
std::vector<listed> union_list(const length_draw &d);

} // namespace fcp::planner::sample
