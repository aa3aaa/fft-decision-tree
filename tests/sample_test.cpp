// Stage B's training sample (planner/sample.hpp, docs/planners/sample.md): each seed's list is its
// top 16, then the random plans and neighbours drawn straight from its generator, with U4's ids;
// the union holds every plan of the three once. Model-free and untimed; every length passes
// require_non_test before anything uses it.
#include "neighbours.hpp"
#include "plan_space.hpp"
#include "prereg_lengths.hpp"
#include "random_plans.hpp"
#include "rng.hpp"
#include "sample.hpp"
#include "top_plans.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/tree.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::planner::sample {
namespace {

using space::plan_space;
using bytes_t = std::vector<std::uint8_t>;

std::uint64_t checked(std::uint64_t n)
{
    prereg::require_non_test(n);
    return n;
}

bytes_t bytes_of(const tree &t)
{
    return format::serialize(lower(t, false, false));
}

const generator kSplitMix = [](std::uint64_t start) -> std::function<std::uint64_t()> {
    return [st = ref::SplitMix64(start)]() mutable { return st.next(); };
};

// B1′'s 16 best plans of n, ids t01 to t16, as stand-in top plans.
std::vector<listed> stand_in_tops(plan_space &s, std::uint64_t n)
{
    top::b1prime_ranking b;
    std::vector<listed> out;
    for (const top::found &f : top::least(s, n, b, kTopPlans)) {
        char id[8];
        std::snprintf(id, sizeof id, "t%02zu", out.size() + 1);
        out.push_back({id, f.chosen});
    }
    return out;
}

void check_length(plan_space &s, std::uint64_t n, bool must_share)
{
    const std::vector<listed> tops = stand_in_tops(s, checked(n));
    ASSERT_EQ(tops.size(), kTopPlans) << n;
    const length_draw d = draw_length(s, n, tops, kSplitMix);
    EXPECT_EQ(d.n, n);
    std::vector<tree> top_trees;
    for (const listed &l : tops) {
        top_trees.push_back(l.t);
    }
    // Each seed's plans, drawn straight from its generator: random plans, then neighbours.
    std::vector<std::vector<random_plan>> direct;
    for (int f = 1; f <= 3; ++f) {
        ref::SplitMix64 g(generator_start(f, n));
        const auto next = [&g] { return g.next(); };
        std::vector<random_plan> plans = random_plans(s, n, f, top_trees, next, draw_rule::by_kind);
        std::vector<tree> taken;
        for (const random_plan &p : plans) {
            taken.push_back(p.t);
        }
        for (neighbour &nb : neighbours(s, n, f, top_trees, taken, next)) {
            plans.push_back(nb.plan);
        }
        direct.push_back(std::move(plans));
    }
    EXPECT_EQ(shared_ids(direct), d.shared);
    if (must_share) {
        EXPECT_GT(d.shared, 0u) << n;
    }
    std::map<std::string, bytes_t> by_id;
    for (int f = 1; f <= 3; ++f) {
        const std::vector<listed> list = seed_list(d, f);
        ASSERT_EQ(list.size(), kTopPlans + kRandomPlans + kNeighbours) << n << " seed " << f;
        std::set<std::string> ids;
        std::set<bytes_t> bytes;
        for (std::size_t i = 0; i < list.size(); ++i) {
            if (i < kTopPlans) {
                EXPECT_EQ(list[i].id, tops[i].id);
                EXPECT_EQ(list[i].t, tops[i].t);
            } else {
                const random_plan &p = direct[static_cast<std::size_t>(f - 1)][i - kTopPlans];
                EXPECT_EQ(list[i].id, p.id) << n << " seed " << f << " line " << i;
                EXPECT_EQ(list[i].t, p.t) << n << " seed " << f << " line " << i;
                // A plan keeps its own seed's id unless a lower seed drew it too (U4), maybe as
                // the other kind: a random plan of one seed can be a neighbour of another.
                const char kind = i < kTopPlans + kRandomPlans ? 'u' : 'n';
                if (list[i].id[1] == static_cast<char>('0' + f)) {
                    EXPECT_EQ(list[i].id[2], kind) << list[i].id;
                } else {
                    EXPECT_LT(list[i].id[1], static_cast<char>('0' + f)) << list[i].id;
                }
            }
            EXPECT_TRUE(ids.insert(list[i].id).second) << list[i].id;
            const bytes_t b = bytes_of(list[i].t);
            EXPECT_TRUE(bytes.insert(b).second) << n << ": two plans of seed " << f << " alike";
            const auto [it, fresh] = by_id.emplace(list[i].id, b);
            EXPECT_TRUE(fresh || it->second == b) << list[i].id << " names two plans";
        }
    }
    // The union: every id of the three lists once, the top plans first, no two plans alike.
    const std::vector<listed> u = union_list(d);
    EXPECT_EQ(u.size(), by_id.size());
    EXPECT_LE(u.size(), 64u);
    EXPECT_EQ(u.size(), kTopPlans + 3 * (kRandomPlans + kNeighbours) - d.shared);
    std::set<bytes_t> bytes;
    for (std::size_t i = 0; i < u.size(); ++i) {
        if (i < kTopPlans) {
            EXPECT_EQ(u[i].id, tops[i].id);
        }
        ASSERT_EQ(by_id.count(u[i].id), 1u) << u[i].id;
        EXPECT_EQ(bytes_of(u[i].t), by_id[u[i].id]);
        EXPECT_TRUE(bytes.insert(by_id[u[i].id]).second) << n << ": two plans of the union alike";
    }
    // The same draw again.
    const length_draw again = draw_length(s, n, tops, kSplitMix);
    for (int f = 1; f <= 3; ++f) {
        const std::vector<listed> a = seed_list(d, f), b = seed_list(again, f);
        ASSERT_EQ(a.size(), b.size());
        for (std::size_t i = 0; i < a.size(); ++i) {
            EXPECT_EQ(a[i].id, b[i].id);
            EXPECT_EQ(a[i].t, b[i].t);
        }
    }
}

TEST(SampleTest, TrainLengths)
{
    plan_space s;
    // Neighbours of the same top plan can come out alike in two seeds, so plans may be shared.
    check_length(s, 1024, false);
    check_length(s, 1237, false);
}

TEST(SampleTest, SharedPlansAtSixteen)
{
    // 16 has 106 trees, so the seeds share plans.
    plan_space s;
    check_length(s, 16, true);
}

TEST(SampleTest, Refusals)
{
    plan_space s;
    const std::uint64_t n = checked(1024);
    std::vector<listed> tops = stand_in_tops(s, n);
    std::vector<listed> fewer(tops.begin(), tops.end() - 1);
    EXPECT_THROW(draw_length(s, n, fewer, kSplitMix), std::invalid_argument);
    std::vector<listed> twice = tops;
    twice[3].id = twice[2].id;
    EXPECT_THROW(draw_length(s, n, twice, kSplitMix), std::invalid_argument);
    std::vector<listed> other = tops;
    other[0].t = from_text("stockham 16 dit [4 4]");
    EXPECT_THROW(draw_length(s, n, other, kSplitMix), std::invalid_argument);
    const length_draw d = draw_length(s, n, tops, kSplitMix);
    EXPECT_THROW(seed_list(d, 0), std::invalid_argument);
    EXPECT_THROW(seed_list(d, 4), std::invalid_argument);
}

} // namespace
} // namespace fcp::planner::sample
