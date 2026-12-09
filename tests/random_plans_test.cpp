// Stage B's random plans (planner/random_plans.hpp, docs/planners/random-plans.md): both draw rules
// follow U1 to U4 exactly, against a simulation that walks the generator itself, and each is as
// uniform as it says. Model-free and untimed; every length passes require_non_test before anything
// uses it.
#include "audit.hpp"
#include "natural.hpp"
#include "plan_space.hpp"
#include "prereg_lengths.hpp"
#include "random_plans.hpp"
#include "rng.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/tree.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::planner::sample {
namespace {

using space::natural;
using space::plan_space;
using bytes_t = std::vector<std::uint8_t>;

constexpr draw_rule kRules[] = {draw_rule::by_tree, draw_rule::by_kind};

std::string name(draw_rule r)
{
    return r == draw_rule::by_tree ? "by_tree" : "by_kind";
}

std::uint64_t checked(std::uint64_t n)
{
    prereg::require_non_test(n);
    return n;
}

std::vector<random_plan> drawn(plan_space &s, std::uint64_t n, int f, draw_rule rule,
                               const std::vector<tree> &taken = {}, random_stats *stats = nullptr,
                               std::size_t count = kRandomPlans,
                               std::uint64_t max_tries = kMaxTries)
{
    ref::SplitMix64 g(generator_start(f, checked(n)));
    return random_plans(s, n, f, taken, [&g] { return g.next(); }, rule, stats, count, max_tries);
}

// A tree of n out of place: its root's kind, whether it has a plan, and its plan's bytes.
struct row {
    tree t;
    candidate kind = candidate::direct;
    bool has_plan = false;
    bytes_t bytes;
};

row row_of(plan_space &s, std::uint64_t n, const natural &r)
{
    row w;
    w.t = s.at(n, false, r);
    w.kind = audit::stratum_of(w.t);
    w.has_plan = lowerable(w.t, false);
    if (w.has_plan) {
        w.bytes = format::serialize(lower(w.t, false, false));
    }
    return w;
}

// Every tree of n, by rank.
std::vector<row> table_of(plan_space &s, std::uint64_t n)
{
    const std::uint64_t c = s.count(checked(n), false).to_u64();
    std::vector<row> out;
    out.reserve(c);
    for (std::uint64_t r = 0; r < c; ++r) {
        out.push_back(row_of(s, n, natural(r)));
    }
    return out;
}

// A kind's run of ranks.
struct run {
    natural first, count;
};

// The runs of the kinds with trees, in the kinds' order 1 to 7, from the table's own roots; each
// kind's trees must be consecutive ranks.
std::vector<run> runs_of(const std::vector<row> &table)
{
    std::vector<run> out;
    for (const candidate k : audit::kStrata) {
        std::vector<std::uint64_t> ranks;
        for (std::uint64_t r = 0; r < table.size(); ++r) {
            if (table[r].kind == k) {
                ranks.push_back(r);
            }
        }
        if (!ranks.empty()) {
            EXPECT_EQ(ranks.back() - ranks.front() + 1, ranks.size())
                << "kind " << static_cast<int>(k);
            out.push_back({natural(ranks.front()), natural(ranks.size())});
        }
    }
    return out;
}

// The same from plan_space, for lengths too large for a table.
std::vector<run> runs_of(plan_space &s, std::uint64_t n)
{
    std::vector<run> out;
    for (const candidate k : audit::kStrata) {
        const natural c = s.count(n, false, k);
        if (c != natural(0)) {
            out.push_back({s.first_rank(n, false, k), c});
        }
    }
    return out;
}

// The rule, simulated: a separate generator with the same start, the kinds' runs given, each drawn
// tree's row computed afresh, repeats found by full bytes.
struct simulated {
    std::vector<natural> ranks;
    random_stats stats;
};

simulated simulate(plan_space &s, std::uint64_t n, int f, draw_rule rule,
                   const std::vector<run> &runs, const std::set<bytes_t> &taken, std::size_t count,
                   std::uint64_t max_tries)
{
    ref::SplitMix64 g(generator_start(f, n));
    const auto next = [&g] { return g.next(); };
    const natural c = s.count(n, false);
    const auto draw = [&]() -> natural {
        if (rule == draw_rule::by_tree) {
            return space::uniform_below(c, next);
        }
        const run &k = runs[space::uniform_below(natural(runs.size()), next).to_u64()];
        return k.first + space::uniform_below(k.count, next);
    };
    simulated out;
    std::set<bytes_t> mine;
    for (std::size_t place = 0; place < count; ++place) {
        bool placed = false;
        for (std::uint64_t k = 0; k < max_tries; ++k) {
            const natural r = draw();
            ++out.stats.draws;
            const row w = row_of(s, n, r);
            if (!w.has_plan) {
                ++out.stats.no_plan;
            } else if (taken.count(w.bytes) != 0 || !mine.insert(w.bytes).second) {
                ++out.stats.repeats;
            } else {
                out.ranks.push_back(r);
                placed = true;
                break;
            }
        }
        if (!placed) {
            break;
        }
    }
    out.stats.empty = count - out.ranks.size();
    return out;
}

// The draw against the simulation, for every seed, both rules and 6 and 40 places.
void expect_the_rule(plan_space &s, std::uint64_t n, const std::vector<run> &runs,
                     const std::vector<tree> &taken, std::uint64_t max_tries)
{
    std::set<bytes_t> taken_bytes;
    for (const tree &t : taken) {
        taken_bytes.insert(format::serialize(lower(t, false, false)));
    }
    for (int f = 1; f <= 3; ++f) {
        for (const draw_rule rule : kRules) {
            for (const std::size_t count : {kRandomPlans, std::size_t{40}}) {
                SCOPED_TRACE("n = " + std::to_string(n) + ", f = " + std::to_string(f) + ", " +
                             name(rule) + ", count = " + std::to_string(count));
                random_stats st;
                const std::vector<random_plan> got =
                    drawn(s, n, f, rule, taken, &st, count, max_tries);
                const simulated want = simulate(s, n, f, rule, runs, taken_bytes, count, max_tries);
                ASSERT_EQ(got.size(), want.ranks.size());
                for (std::size_t i = 0; i < got.size(); ++i) {
                    const row w = row_of(s, n, want.ranks[i]);
                    EXPECT_EQ(got[i].rank, want.ranks[i]);
                    EXPECT_EQ(to_text(got[i].t), to_text(w.t));
                    EXPECT_EQ(got[i].size, w.bytes.size());
                    EXPECT_EQ(got[i].hash, fnv1a(w.bytes));
                    char id[16];
                    std::snprintf(id, sizeof id, "f%du%02zu", f, i + 1);
                    EXPECT_EQ(got[i].id, id);
                }
                EXPECT_EQ(st.draws, want.stats.draws);
                EXPECT_EQ(st.no_plan, want.stats.no_plan);
                EXPECT_EQ(st.repeats, want.stats.repeats);
                EXPECT_EQ(st.empty, want.stats.empty);
            }
        }
    }
}

TEST(RandomPlans, SeedsAndStarts)
{
    for (int f = 1; f <= 3; ++f) {
        std::string text;
        for (int b = 7; b >= 0; --b) {
            text += static_cast<char>((kFitSeeds[f - 1] >> (8 * b)) & 0xFF);
        }
        EXPECT_EQ(text, "FCPFIT0" + std::to_string(f));
        EXPECT_EQ(generator_start(f, 16), kFitSeeds[f - 1] ^ (std::uint64_t{16} << 8));
    }
    // Every (seed, n) up to 2^20 starts apart, and never where the folds' generator starts.
    std::vector<std::uint64_t> starts;
    starts.reserve(std::size_t{3} << 20);
    for (int f = 1; f <= 3; ++f) {
        for (std::uint64_t n = 1; n <= (std::uint64_t{1} << 20); ++n) {
            starts.push_back(generator_start(f, n));
        }
    }
    std::sort(starts.begin(), starts.end());
    EXPECT_EQ(std::adjacent_find(starts.begin(), starts.end()), starts.end());
    for (const std::uint64_t seed : kFitSeeds) {
        EXPECT_FALSE(std::binary_search(starts.begin(), starts.end(), seed));
    }
    EXPECT_THROW(generator_start(0, 16), std::invalid_argument);
    EXPECT_THROW(generator_start(4, 16), std::invalid_argument);
    EXPECT_THROW(generator_start(1, std::uint64_t{1} << 56), std::invalid_argument);
    plan_space s;
    ref::SplitMix64 g(1);
    EXPECT_THROW(random_plans(
                     s, 16, 0, {}, [&g] { return g.next(); }, draw_rule::by_kind),
                 std::invalid_argument);
}

TEST(RandomPlans, HashesAreFnv1aOfThePlansBytes)
{
    EXPECT_EQ(fnv1a({}), 0xcbf29ce484222325ULL);
    EXPECT_EQ(fnv1a({'a'}), 0xaf63dc4c8601ec8cULL);
    EXPECT_EQ(fnv1a({'f', 'o', 'o', 'b', 'a', 'r'}), 0x85944171f73967e8ULL);
    plan_space s;
    for (const row &w : table_of(s, 16)) {
        std::size_t size = 0;
        EXPECT_EQ(plan_hash(w.t, &size), fnv1a(w.bytes));
        EXPECT_EQ(size, w.bytes.size());
    }
}

// Equal hashes are not enough: plan_set compares in full.
TEST(RandomPlans, PlanSetComparesInFull)
{
    plan_space s;
    const std::vector<row> table = table_of(s, 16);
    std::map<bytes_t, std::vector<const row *>> by_bytes;
    for (const row &w : table) {
        by_bytes[w.bytes].push_back(&w);
    }
    ASSERT_GE(by_bytes.size(), 3u);
    auto it = by_bytes.begin();
    const row &a = *it->second.front();
    ++it;
    const row &b = *it->second.front();
    plan_set set;
    set.add(a.t, 7, "a");
    EXPECT_EQ(set.find(b.t, 7), nullptr);
    ASSERT_NE(set.find(a.t, 7), nullptr);
    EXPECT_EQ(*set.find(a.t, 7), "a");
    EXPECT_EQ(set.find(a.t, 8), nullptr);
    set.add(b.t, 7, "b");
    ASSERT_NE(set.find(b.t, 7), nullptr);
    EXPECT_EQ(*set.find(b.t, 7), "b");
    // Every tree of 16 lowers to its own bytes (so a repeat is the same tree drawn again); the
    // full compare is what keeps it so if two trees ever share a plan.
    EXPECT_EQ(by_bytes.size(), table.size());
}

// At small lengths, against a table of every tree, with the kinds' runs taken from the trees' own
// roots and part of the plans taken (as a seed's top 16 would be). Every tree there has a plan, so
// 1237 and 4421 follow, prime_rough train lengths where many trees have none, with the runs from
// plan_space.
TEST(RandomPlans, IsTheRule)
{
    plan_space s;
    for (const std::uint64_t n : {4u, 5u, 6u, 12u, 16u, 27u, 64u, 256u}) {
        const std::vector<row> table = table_of(s, n);
        for (const row &w : table) {
            ASSERT_TRUE(w.has_plan) << "n = " << n;
        }
        std::set<bytes_t> seen;
        std::vector<tree> taken;
        for (std::size_t r = 0; r < table.size() && taken.size() < 16; r += 3) {
            if (table[r].has_plan && seen.insert(table[r].bytes).second) {
                taken.push_back(table[r].t);
            }
        }
        expect_the_rule(s, n, runs_of(table), taken, 200);
    }
    for (const std::uint64_t n : {1237u, 4421u}) {
        checked(n);
        ASSERT_EQ(prereg::split_of(n), prereg::split::train);
        // Taken: the first two plans that seed 1 draws by kind.
        std::vector<tree> taken;
        for (const random_plan &p : drawn(s, n, 1, draw_rule::by_kind, {}, nullptr, 2)) {
            taken.push_back(p.t);
        }
        ASSERT_EQ(taken.size(), 2u);
        expect_the_rule(s, n, runs_of(s, n), taken, 60);
        // So the rule test above saw trees with no plan drawn again.
        random_stats st;
        drawn(s, n, 1, draw_rule::by_tree, taken, &st, 40, 60);
        EXPECT_GT(st.no_plan, 0u);
    }
}

// A train length of each class between 1 000 and 10 000 where drawing by tree finds plans, both
// rules: six plans with plans, none twice; the counts add up; a taken plan stays out; the same
// start gives the same plans, and the seeds give different ones.
TEST(RandomPlans, SixUsablePlansAtTrainLengths)
{
    plan_space s;
    // pow2, coprime, large_pf, prime_smooth, prime_rough, smooth.
    for (const std::uint64_t n : {1024u, 1176u, 1089u, 1051u, 1237u, 1215u}) {
        checked(n);
        ASSERT_EQ(prereg::split_of(n), prereg::split::train);
        for (const draw_rule rule : kRules) {
            SCOPED_TRACE("n = " + std::to_string(n) + ", " + name(rule));
            std::vector<std::vector<random_plan>> by_seed;
            for (int f = 1; f <= 3; ++f) {
                random_stats st;
                const std::vector<random_plan> a = drawn(s, n, f, rule, {}, &st);
                ASSERT_EQ(a.size(), kRandomPlans);
                EXPECT_EQ(st.empty, 0u);
                EXPECT_EQ(st.draws, kRandomPlans + st.no_plan + st.repeats);
                for (std::size_t i = 0; i < a.size(); ++i) {
                    EXPECT_EQ(a[i].t.n, n);
                    EXPECT_TRUE(lowerable(a[i].t, false));
                    for (std::size_t j = 0; j < i; ++j) {
                        EXPECT_FALSE(same_plan(a[i].t, a[j].t));
                    }
                }
                for (const random_plan &p : drawn(s, n, f, rule, {a[0].t})) {
                    EXPECT_FALSE(same_plan(p.t, a[0].t));
                }
                const std::vector<random_plan> again = drawn(s, n, f, rule);
                ASSERT_EQ(again.size(), a.size());
                for (std::size_t k = 0; k < a.size(); ++k) {
                    EXPECT_EQ(again[k].rank, a[k].rank);
                }
                by_seed.push_back(a);
            }
            EXPECT_NE(by_seed[0][0].rank, by_seed[1][0].rank);
            EXPECT_NE(by_seed[1][0].rank, by_seed[2][0].rank);
        }
    }
}

// Why by_kind: at 13049 and 101833 (prime_rough) nested Rader trees fill almost all of the space,
// so drawing by tree finds no plan, and drawing by kind finds them at once.
TEST(RandomPlans, ByKindFindsPlansWhereByTreeFindsNone)
{
    plan_space s;
    for (const std::uint64_t n : {13049u, 101833u}) {
        checked(n);
        ASSERT_EQ(prereg::split_of(n), prereg::split::train);
        SCOPED_TRACE("n = " + std::to_string(n));
        random_stats st;
        EXPECT_TRUE(drawn(s, n, 1, draw_rule::by_tree, {}, &st, 3, 300).empty());
        EXPECT_EQ(st.no_plan, 300u);
        EXPECT_EQ(st.empty, 3u);
        const std::vector<random_plan> got = drawn(s, n, 1, draw_rule::by_kind, {}, &st, 3, 300);
        EXPECT_EQ(got.size(), 3u);
        EXPECT_LT(st.draws, 30u);
    }
}

// When the length runs out of usable plans, the place stays empty after max_tries draws and the
// draw stops there.
TEST(RandomPlans, StopsWhenNoPlanIsLeft)
{
    plan_space s;
    const std::uint64_t n = checked(16);
    std::map<bytes_t, tree> all;
    for (const row &w : table_of(s, n)) {
        if (w.has_plan) {
            all.emplace(w.bytes, w.t);
        }
    }
    ASSERT_GE(all.size(), 4u);
    std::vector<tree> every;
    for (const auto &[bytes, t] : all) {
        every.push_back(t);
    }
    random_stats st;
    EXPECT_TRUE(drawn(s, n, 1, draw_rule::by_kind, every, &st, kRandomPlans, 50).empty());
    EXPECT_EQ(st.draws, 50u);
    EXPECT_EQ(st.no_plan + st.repeats, 50u);
    EXPECT_EQ(st.empty, kRandomPlans);

    // Two plans left: both are found, then the third place gives up.
    const std::vector<tree> most(every.begin() + 2, every.end());
    const std::vector<random_plan> got =
        drawn(s, n, 2, draw_rule::by_kind, most, &st, kRandomPlans, 400);
    ASSERT_EQ(got.size(), 2u);
    for (const random_plan &p : got) {
        EXPECT_TRUE(same_plan(p.t, every[0]) || same_plan(p.t, every[1]));
    }
    EXPECT_FALSE(same_plan(got[0].t, got[1].t));
    EXPECT_EQ(st.empty, kRandomPlans - 2);
}

double chi2_bound(std::size_t cells)
{
    // cells - 1 degrees of freedom: mean d, sd sqrt(2d). Six standard deviations above.
    const double d = static_cast<double>(cells - 1);
    return d + 6.0 * std::sqrt(2.0 * d);
}

// Drawn one at a time from one stream, at 16 (where every tree has a plan, so this checks the
// weights; the rule test checks that trees without one are drawn again): by tree every tree alike;
// by kind each kind alike, and a tree of a kind with c_k trees in proportion to 1 / c_k.
TEST(RandomPlans, EachRuleIsUniformAsItSays)
{
    plan_space s;
    const std::uint64_t n = checked(16);
    const std::vector<row> table = table_of(s, n);
    const std::vector<run> runs = runs_of(table);
    ASSERT_GE(runs.size(), 3u);
    for (const row &w : table) {
        ASSERT_TRUE(w.has_plan);
    }
    for (const draw_rule rule : kRules) {
        SCOPED_TRACE(name(rule));
        std::vector<double> p(table.size(), 0.0);
        std::vector<std::size_t> kind_of(table.size(), 0);
        for (std::size_t k = 0; k < runs.size(); ++k) {
            const std::uint64_t first = runs[k].first.to_u64();
            const std::uint64_t c = runs[k].count.to_u64();
            for (std::uint64_t r = first; r < first + c; ++r) {
                p[r] = rule == draw_rule::by_tree
                           ? 1.0 / static_cast<double>(table.size())
                           : 1.0 / (static_cast<double>(runs.size()) * static_cast<double>(c));
                kind_of[r] = k;
            }
        }
        ref::SplitMix64 g(generator_start(1, n));
        std::vector<double> hits(table.size(), 0.0);
        constexpr std::size_t kDraws = 40'000;
        for (std::size_t i = 0; i < kDraws; ++i) {
            const std::vector<random_plan> one =
                random_plans(s, n, 1, {}, [&g] { return g.next(); }, rule, nullptr, 1);
            ASSERT_EQ(one.size(), 1u);
            hits[one[0].rank.to_u64()] += 1;
        }
        double chi2 = 0;
        std::vector<double> kind_hits(runs.size(), 0.0);
        std::vector<double> kind_p(runs.size(), 0.0);
        for (std::size_t r = 0; r < table.size(); ++r) {
            const double expected = static_cast<double>(kDraws) * p[r];
            chi2 += (hits[r] - expected) * (hits[r] - expected) / expected;
            kind_hits[kind_of[r]] += hits[r];
            kind_p[kind_of[r]] += p[r];
        }
        EXPECT_LT(chi2, chi2_bound(table.size()));
        // The kinds on their own, a sharper test of the kind draw.
        double kind_chi2 = 0;
        for (std::size_t k = 0; k < runs.size(); ++k) {
            const double expected = static_cast<double>(kDraws) * kind_p[k];
            kind_chi2 += (kind_hits[k] - expected) * (kind_hits[k] - expected) / expected;
        }
        EXPECT_LT(kind_chi2, chi2_bound(runs.size()));
    }
}

TEST(RandomPlans, SharedIdsTakeTheLowestSeeds)
{
    // Five distinct plans of 16.
    plan_space s;
    const std::uint64_t n = checked(16);
    std::map<bytes_t, tree> distinct;
    for (const row &w : table_of(s, n)) {
        distinct.emplace(w.bytes, w.t);
    }
    ASSERT_GE(distinct.size(), 5u);
    std::vector<tree> t;
    for (const auto &[bytes, u] : distinct) {
        t.push_back(u);
    }
    const auto p = [&t](const std::string &id, std::size_t k) {
        random_plan r;
        r.id = id;
        r.t = t[k];
        r.hash = plan_hash(t[k], &r.size);
        return r;
    };
    std::vector<std::vector<random_plan>> by_seed = {
        {p("f1u01", 1), p("f1u02", 2)},
        {p("f2u01", 3), p("f2u02", 1)},
        {p("f3u01", 3), p("f3u02", 4), p("f3u03", 1)},
    };
    EXPECT_EQ(shared_ids(by_seed), 3u);
    EXPECT_EQ(by_seed[1][1].id, "f1u01");
    EXPECT_EQ(by_seed[2][0].id, "f2u01");
    EXPECT_EQ(by_seed[2][1].id, "f3u02");
    EXPECT_EQ(by_seed[2][2].id, "f1u01");
    EXPECT_EQ(shared_ids(by_seed), 0u);

    // A plan with another's hash but other bytes keeps its id.
    std::vector<std::vector<random_plan>> clash = {{p("f1u01", 0)}, {p("f2u01", 2)}};
    clash[1][0].hash = clash[0][0].hash;
    EXPECT_EQ(shared_ids(clash), 0u);
    EXPECT_EQ(clash[1][0].id, "f2u01");

    // On real draws at 16, where the seeds share plans: equal ids go with equal plans across the
    // three seeds.
    std::vector<std::vector<random_plan>> real;
    for (int f = 1; f <= 3; ++f) {
        real.push_back(drawn(s, n, f, draw_rule::by_kind));
    }
    EXPECT_GT(shared_ids(real), 0u);
    std::vector<const random_plan *> all;
    for (const std::vector<random_plan> &plans : real) {
        for (const random_plan &q : plans) {
            all.push_back(&q);
        }
    }
    for (std::size_t i = 0; i < all.size(); ++i) {
        for (std::size_t j = 0; j < i; ++j) {
            EXPECT_EQ(all[i]->id == all[j]->id, same_plan(all[i]->t, all[j]->t));
        }
    }
}

} // namespace
} // namespace fcp::planner::sample
