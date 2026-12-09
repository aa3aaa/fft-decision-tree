// The search behind Stage B's top 16 (planner/top_plans.hpp, docs/planners/top-plans.md): that it
// returns the trees of a length in (cost, rank) order, exactly, against a brute force over every
// tree of the plan space.
//
// B2 is a fitted planner: the tests that rank by its prediction use train and unlisted lengths
// only (docs/prereg.md section 2). Every length here passes require_non_test before anything uses
// it, B1′'s included, though op counts are not fitted.
#include "b1prime_dp.hpp"
#include "b2.hpp"
#include "b2_top.hpp"
#include "builder.hpp"
#include "candidates.hpp"
#include "features.hpp"
#include "natural.hpp"
#include "plan_space.hpp"
#include "prereg_lengths.hpp"
#include "top_plans.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/b1prime.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/counts.hpp"
#include "fcp/planner/tree.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::planner;
using namespace fcp::planner::top;
using space::natural;
using space::plan_space;
using space::position;

std::uint64_t checked(std::uint64_t n)
{
    prereg::require_non_test(n);
    return n;
}

// The train and unlisted lengths below 400 with at most 10 000 plans out of place, as in
// plan_space_test.cpp.
const std::vector<std::uint64_t> kSmall = {1, 2, 3, 4, 5, 6, 10, 12, 16, 27, 64, 256};

// Every tree costs 0: the search must give the rank order itself.
struct zero_ranking final : ranking {
    cost_t bound(const partial &) override
    {
        return 0;
    }
    cost_t cost(const tree &) override
    {
        return 0;
    }
};

struct entry {
    std::string text;
    cost_t cost;
    natural rank;
};

std::vector<entry> entries(const std::vector<found> &f)
{
    std::vector<entry> out;
    for (const found &x : f) {
        out.push_back({to_text(x.chosen), x.cost, x.rank});
    }
    return out;
}

void expect_same(const std::vector<entry> &got, const std::vector<entry> &want, std::uint64_t n)
{
    ASSERT_EQ(got.size(), want.size()) << "n = " << n;
    for (std::size_t i = 0; i < got.size(); ++i) {
        EXPECT_EQ(got[i].text, want[i].text) << "n = " << n << ", place " << i;
        EXPECT_TRUE(got[i].cost == want[i].cost) << "n = " << n << ", place " << i;
        EXPECT_EQ(got[i].rank, want[i].rank) << "n = " << n << ", place " << i;
    }
}

// Every tree of n out of place, lowered once, the table shared by the tests: its plan's bytes and
// features when it has a plan.
struct lowered_tree {
    tree t;
    bool has_plan = false;
    std::vector<std::uint8_t> bytes;
    model::fvec phi{};
};

const std::vector<lowered_tree> &lowered_all(plan_space &ps, std::uint64_t n)
{
    static std::map<std::uint64_t, std::vector<lowered_tree>> cache;
    if (const auto it = cache.find(n); it != cache.end()) {
        return it->second;
    }
    std::vector<lowered_tree> all;
    const std::uint64_t c = ps.count(n, false).to_u64();
    for (std::uint64_t i = 0; i < c; ++i) {
        lowered_tree x;
        x.t = ps.at(n, false, natural(i));
        if (lowerable(x.t, false)) {
            const format::plan p = lower(x.t, false, false);
            x.has_plan = true;
            x.bytes = format::serialize(p);
            x.phi = model::features_of(model::shapes_of(p), model::feature_params{});
        }
        all.push_back(std::move(x));
    }
    return cache.emplace(n, std::move(all)).first->second;
}

// The trees of n in (cost, rank) order, by cost(tree). With plans_only, the trees without a plan
// are left out, and so is each tree whose plan's bytes an earlier one has.
std::vector<entry> brute(plan_space &ps, std::uint64_t n,
                         const std::function<cost_t(const lowered_tree &)> &cost, bool plans_only)
{
    const std::vector<lowered_tree> &all = lowered_all(ps, n);
    std::vector<std::pair<cost_t, std::size_t>> order;
    for (std::size_t i = 0; i < all.size(); ++i) {
        if (!plans_only || all[i].has_plan) {
            order.emplace_back(cost(all[i]), i);
        }
    }
    std::sort(order.begin(), order.end());
    std::vector<entry> out;
    std::set<std::vector<std::uint8_t>> seen;
    for (const auto &[v, i] : order) {
        if (plans_only && !seen.insert(all[i].bytes).second) {
            continue;
        }
        out.push_back({to_text(all[i].t), v, natural(i)});
    }
    return out;
}

std::vector<entry> brute(plan_space &ps, std::uint64_t n, ranking &r, bool plans_only)
{
    return brute(ps, n, [&](const lowered_tree &x) { return r.cost(x.t); }, plans_only);
}

// The first k of v, or all of it.
std::vector<entry> first_of(const std::vector<entry> &v, std::size_t k)
{
    return {v.begin(), v.begin() + static_cast<std::ptrdiff_t>(std::min(k, v.size()))};
}

// Every `stride`-th train length from 2 to top, of those with a factor above 7 and of the others.
std::vector<std::uint64_t> some_train_lengths(std::uint64_t top, std::size_t stride)
{
    std::vector<std::uint64_t> out;
    std::size_t padded = 0;
    std::size_t other = 0;
    for (const std::uint64_t n : prereg::lengths_in(2, top, prereg::split::train)) {
        if ((offers_padded(checked(n)) ? padded++ : other++) % stride == 0) {
            out.push_back(n);
        }
    }
    return out;
}

partial root(std::uint64_t n)
{
    partial p;
    p.what = open::any;
    p.s = {n, position::any, false, false, false};
    return p;
}

search_options every_tree()
{
    search_options o;
    o.plans_only = false;
    return o;
}

// ---- The order --------------------------------------------------------------------------------

TEST(TopPlans, ZeroCostIsTheRankOrder)
{
    plan_space ps;
    zero_ranking z;
    for (const std::uint64_t n : kSmall) {
        checked(n);
        const std::uint64_t c = ps.count(n, false).to_u64();
        search_stats st;
        const std::vector<found> f = least(ps, n, z, c + 1, {}, every_tree(), &st);
        ASSERT_EQ(f.size(), c) << "n = " << n;
        for (std::uint64_t i = 0; i < c; ++i) {
            EXPECT_EQ(to_text(f[i].chosen), to_text(ps.at(n, false, natural(i))))
                << "n = " << n << ", rank " << i;
            EXPECT_EQ(f[i].rank, natural(i)) << "n = " << n;
        }
        EXPECT_EQ(st.no_plan + st.same_plan + st.excluded + st.unbounded, 0u) << "n = " << n;
    }
}

TEST(TopPlans, B1primeIsTheBruteForceOrder)
{
    plan_space ps;
    b1prime_ranking b;
    for (const std::uint64_t n : kSmall) {
        checked(n);
        const std::uint64_t c = ps.count(n, false).to_u64();
        expect_same(entries(least(ps, n, b, c + 1, {}, every_tree())), brute(ps, n, b, false), n);
        const std::vector<entry> plans = brute(ps, n, b, true);
        expect_same(entries(least(ps, n, b, 400)), first_of(plans, 400), n);
    }
}

// The bound of the root is the least count over every tree, and that of a whole tree its count.
TEST(TopPlans, B1primeBoundIsTheLeastCount)
{
    plan_space ps;
    b1prime_ranking b;
    for (const std::uint64_t n : kSmall) {
        checked(n);
        const std::vector<entry> all = brute(ps, n, b, false);
        ASSERT_FALSE(all.empty());
        EXPECT_TRUE(b.bound(root(n)) == all.front().cost) << "n = " << n;
        const std::uint64_t c = ps.count(n, false).to_u64();
        for (std::uint64_t i = 0; i < c; i += 7) {
            const tree t = ps.at(n, false, natural(i));
            const partial w = whole(t);
            ASSERT_TRUE(is_whole(w));
            EXPECT_EQ(to_text(to_tree(w)), to_text(t));
            EXPECT_TRUE(b.cost(t) == objective(tree_count(t, executed_rules()))) << to_text(t);
            EXPECT_TRUE(b.bound(w) == b.cost(t)) << to_text(t);
        }
    }
}

// At train lengths, the first plan is B1′'s, at B1′'s count, and the next ones cost no less.
TEST(TopPlans, B1primeFirstIsB1prime)
{
    plan_space ps;
    b1prime_ranking b;
    std::size_t done = 0;
    for (const std::uint64_t n : some_train_lengths(std::uint64_t{1} << 14, 2)) {
        const std::vector<found> f = least(ps, n, b, 8);
        ASSERT_FALSE(f.empty()) << "n = " << n;
        const cost_t want = objective(b1prime_tree(n).count);
        EXPECT_TRUE(f.front().cost == want) << "n = " << n;
        EXPECT_TRUE(b.bound(root(n)) == want) << "n = " << n;
        for (std::size_t i = 1; i < f.size(); ++i) {
            EXPECT_TRUE(f[i - 1].cost < f[i].cost ||
                        (f[i - 1].cost == f[i].cost && f[i - 1].rank < f[i].rank))
                << "n = " << n << ", place " << i;
        }
        std::set<std::vector<std::uint8_t>> bytes;
        for (const found &x : f) {
            EXPECT_TRUE(lowerable(x.chosen, false)) << to_text(x.chosen);
            EXPECT_TRUE(bytes.insert(format::serialize(lower(x.chosen, false, false))).second)
                << "n = " << n << ": a plan twice";
            EXPECT_EQ(ps.rank(x.chosen, false), x.rank) << to_text(x.chosen);
        }
        ++done;
    }
    EXPECT_GT(done, 15u);
}

// What exclude() holds true for is passed over, and the rest keep their order; and two runs agree.
TEST(TopPlans, ExcludeAndDeterminism)
{
    plan_space ps;
    b1prime_ranking b;
    for (const std::uint64_t n : {checked(64), checked(256)}) {
        const std::vector<found> first = least(ps, n, b, 12);
        ASSERT_EQ(first.size(), 12u) << "n = " << n;
        std::set<std::string> taken;
        for (std::size_t i = 0; i < 4; ++i) {
            taken.insert(to_text(first[i].chosen));
        }
        search_stats st;
        const std::vector<found> rest = least(
            ps, n, b, 8, [&](const tree &t) { return taken.count(to_text(t)) != 0; }, {}, &st);
        EXPECT_EQ(st.excluded, 4u) << "n = " << n;
        const std::vector<entry> all = entries(first);
        const std::vector<entry> want(all.begin() + 4, all.end());
        expect_same(entries(rest), want, n);
        expect_same(entries(least(ps, n, b, 12)), entries(first), n);
    }
}

TEST(TopPlans, StopsPastTheStepCap)
{
    plan_space ps;
    b1prime_ranking b;
    search_options o;
    o.max_steps = 3;
    EXPECT_THROW((void)least(ps, checked(256), b, 16, {}, o), std::runtime_error);
}

// ---- B2's prediction --------------------------------------------------------------------------

model::theta random_theta(std::uint64_t seed)
{
    std::mt19937_64 rng(seed);
    std::uniform_real_distribution<double> u(0.0, 1.0);
    model::theta t{};
    for (double &v : t) {
        v = u(rng) < 0.15 ? 0.0 : std::exp(4 * u(rng) - 2);
    }
    return t;
}

// The prediction of t's plan, by lowering it.
cost_t lowered(const model::fixed_theta &q, const tree &t)
{
    return model::cost(
        q, model::features_of(model::shapes_of(lower(t, false, false)), model::feature_params{}));
}

// B2's order by lowering every tree: the brute force's.
struct lowered_ranking final : ranking {
    explicit lowered_ranking(const model::fixed_theta &t) : q(t) {}
    cost_t bound(const partial &) override
    {
        return 0;
    }
    cost_t cost(const tree &t) override
    {
        return lowered(q, t);
    }
    model::fixed_theta q;
};

TEST(TopPlansB2, CostIsThePlansPrediction)
{
    plan_space ps;
    for (const std::uint64_t n : kSmall) {
        checked(n);
        for (const std::uint64_t seed : {41u, 42u, 43u}) {
            const model::fixed_theta q = model::to_fixed(random_theta(seed));
            model::b2_ranking b(q);
            for (const lowered_tree &x : lowered_all(ps, n)) {
                if (!x.has_plan) {
                    continue;
                }
                const cost_t v = b.cost(x.t);
                ASSERT_TRUE(v == model::cost(q, x.phi)) << "seed " << seed << ": " << to_text(x.t);
                EXPECT_TRUE(b.bound(whole(x.t)) <= v) << "seed " << seed << ": " << to_text(x.t);
            }
        }
    }
}

// The whole order at the smaller lengths, its first 300 plans at 256.
TEST(TopPlansB2, IsTheBruteForceOrder)
{
    plan_space ps;
    for (const std::uint64_t n : kSmall) {
        checked(n);
        for (const std::uint64_t seed : {51u, 52u, 53u, 54u}) {
            const model::fixed_theta q = model::to_fixed(random_theta(seed));
            const std::vector<entry> plans =
                brute(ps, n, [&](const lowered_tree &x) { return model::cost(q, x.phi); }, true);
            model::b2_ranking b(q);
            expect_same(entries(least(ps, n, b, 300)), first_of(plans, 300), n);
            EXPECT_TRUE(b.bound(root(n)) <= plans.front().cost) << "n = " << n;
        }
    }
}

// At train lengths, the first plan has B2's minimum when B2's tree has a plan, every plan found
// costs what its lowered plan does, and the order holds.
TEST(TopPlansB2, FirstIsB2AtTrainLengths)
{
    plan_space ps;
    std::size_t done = 0;
    std::uint64_t seed = 61;
    for (const std::uint64_t n : some_train_lengths(4096, 3)) {
        const model::fixed_theta q = model::to_fixed(random_theta(seed++));
        model::b2_ranking b(q);
        const std::vector<found> f = least(ps, n, b, 4);
        ASSERT_FALSE(f.empty()) << "n = " << n;
        const model::dp_tree d = model::b2_tree(n, q, false);
        if (lowerable(d.chosen, false)) {
            EXPECT_TRUE(f.front().cost == d.cost)
                << "n = " << n << ": " << to_text(f.front().chosen) << " against B2's "
                << to_text(d.chosen);
        }
        EXPECT_TRUE(f.front().cost >= d.cost) << "n = " << n;
        EXPECT_TRUE(b.bound(root(n)) <= f.front().cost) << "n = " << n;
        for (std::size_t i = 0; i < f.size(); ++i) {
            EXPECT_TRUE(f[i].cost == lowered(q, f[i].chosen)) << to_text(f[i].chosen);
            if (i > 0) {
                EXPECT_TRUE(f[i - 1].cost < f[i].cost ||
                            (f[i - 1].cost == f[i].cost && f[i - 1].rank < f[i].rank))
                    << "n = " << n << ", place " << i;
            }
        }
        ++done;
    }
    EXPECT_GT(done, 10u);
}

// Trees drawn uniformly at train lengths with a convolution: the cost is the lowered plan's.
TEST(TopPlansB2, CostOfDrawnTrees)
{
    plan_space ps;
    std::mt19937_64 rng(0x544f503136ull);
    std::size_t checked_trees = 0;
    for (const std::uint64_t n : prereg::lengths_in(2, 8000, prereg::split::train)) {
        if (!offers_padded(checked(n))) {
            continue;
        }
        const model::fixed_theta q = model::to_fixed(random_theta(n));
        model::b2_ranking b(q);
        const natural c = ps.count(n, false);
        for (int j = 0; j < 10; ++j) {
            const tree t = ps.at(n, false, space::uniform_below(c, [&] { return rng(); }));
            if (!lowerable(t, false)) {
                continue;
            }
            EXPECT_TRUE(b.cost(t) == lowered(q, t)) << to_text(t);
            EXPECT_TRUE(b.bound(whole(t)) <= b.cost(t)) << to_text(t);
            ++checked_trees;
        }
    }
    EXPECT_GT(checked_trees, 60u);
}

// The rule of fit.md section 4: B1′'s plans first, then B2's among the others, none twice.
TEST(TopPlansB2, StageBTop)
{
    plan_space ps;
    for (const std::uint64_t n : some_train_lengths(4096, 8)) {
        const model::fixed_theta q = model::to_fixed(random_theta(n + 7));
        const model::top_plans t = model::stage_b_top(ps, n, q);
        b1prime_ranking b1;
        const std::vector<found> first = least(ps, n, b1, 8);
        ASSERT_GE(t.plans.size(), first.size()) << "n = " << n;
        std::set<std::vector<std::uint8_t>> bytes;
        std::set<std::string> ids;
        for (std::size_t i = 0; i < t.plans.size(); ++i) {
            const model::top_plan &p = t.plans[i];
            EXPECT_EQ(p.by_b2, i >= first.size()) << "n = " << n;
            if (i < first.size()) {
                EXPECT_EQ(to_text(p.f.chosen), to_text(first[i].chosen)) << "n = " << n;
            }
            EXPECT_TRUE(bytes.insert(format::serialize(lower(p.f.chosen, false, false))).second)
                << "n = " << n << ": a plan twice";
            EXPECT_TRUE(ids.insert(p.id).second);
            EXPECT_EQ(p.id.size(), 3u);
        }
        if (ps.count(n, false) > natural(1000)) {
            EXPECT_EQ(t.plans.size(), 16u) << "n = " << n;
        }
        const model::top_plans again = model::stage_b_top(ps, n, q);
        ASSERT_EQ(again.plans.size(), t.plans.size());
        for (std::size_t i = 0; i < t.plans.size(); ++i) {
            EXPECT_EQ(to_text(again.plans[i].f.chosen), to_text(t.plans[i].f.chosen));
        }
    }
}

} // namespace
