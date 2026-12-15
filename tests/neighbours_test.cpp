// Stage B's neighbours (planner/neighbours.hpp, docs/planners/neighbours.md): at small lengths each
// place takes exactly the trees of the space that agree with its top plan outside it, checked
// against every tree of the length; the draw is as uniform as the rule says; and at train lengths
// it follows the rule word for word, against a simulation that walks its own generator. Model-free
// and untimed; every length passes require_non_test before anything uses it.
#include "natural.hpp"
#include "neighbours.hpp"
#include "plan_space.hpp"
#include "prereg_lengths.hpp"
#include "random_plans.hpp"
#include "rng.hpp"
#include "top_plans.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/tree.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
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

std::uint64_t checked(std::uint64_t n)
{
    prereg::require_non_test(n);
    return n;
}

bytes_t bytes_of(const tree &t)
{
    return format::serialize(lower(t, false, false));
}

std::vector<tree> every_tree(plan_space &s, std::uint64_t n)
{
    const std::uint64_t c = s.count(checked(n), false).to_u64();
    std::vector<tree> out;
    for (std::uint64_t r = 0; r < c; ++r) {
        out.push_back(s.at(n, false, natural(r)));
    }
    return out;
}

// ---- An independent reading of "the nodes below the root" ------------------------------------

// The trees a split's passes run, as tree.hpp words the canonical form: all k children, or the
// twiddle-free pass's one child and default leaves, or default leaves only.
std::vector<tree> passes(const tree &t)
{
    const std::size_t k = t.radices.size();
    if (t.children.size() == k) {
        return t.children;
    }
    std::vector<tree> out;
    for (std::size_t i = 0; i < k; ++i) {
        const bool free_pass = t.order == split_order::dit ? i == 0 : i + 1 == k;
        if (free_pass && t.children.size() == 1) {
            out.push_back(t.children[0]);
            continue;
        }
        const unsigned r = t.radices[i];
        const bool fixed = r == 2 || r == 3 || r == 4 || r == 5 || r == 7 || r == 8 || r == 16;
        out.push_back(fixed ? codelet_node(r) : direct_node(r));
    }
    return out;
}

std::vector<tree> below(const tree &t)
{
    return t.kind == candidate::cooley_tukey ? passes(t) : t.children;
}

tree no_depth(tree t)
{
    t.kernel_depth.reset();
    for (tree &c : t.children) {
        c = no_depth(c);
    }
    return t;
}

// Every field of a node but its children.
bool same_head(const tree &a, const tree &b)
{
    return a.kind == b.kind && a.n == b.n && a.radices == b.radices && a.order == b.order &&
           a.variant == b.variant && a.m == b.m && a.fuse == b.fuse && a.adapter == b.adapter;
}

// Whether a and b are the same tree everywhere but at the end of path, kernel_depth ignored.
bool agree_outside(const tree &a, const tree &b, const std::vector<std::size_t> &path,
                   std::size_t depth = 0)
{
    if (depth == path.size()) {
        return true;
    }
    if (!same_head(a, b)) {
        return false;
    }
    const std::vector<tree> x = below(a), y = below(b);
    if (x.size() != y.size() || path[depth] >= x.size()) {
        return false;
    }
    for (std::size_t i = 0; i < x.size(); ++i) {
        if (i != path[depth] && no_depth(x[i]) != no_depth(y[i])) {
            return false;
        }
    }
    return agree_outside(x[path[depth]], y[path[depth]], path, depth + 1);
}

std::size_t nodes_below(const tree &t)
{
    std::size_t c = 0;
    for (const tree &u : below(t)) {
        c += 1 + nodes_below(u);
    }
    return c;
}

tree subtree(const tree &t, const std::vector<std::size_t> &path, std::size_t depth = 0)
{
    return depth == path.size() ? t : subtree(below(t)[path[depth]], path, depth + 1);
}

// ---- Places, against every tree of small lengths ----------------------------------------------

// For each top plan of n (every `every`-th tree) and each of its places: the trees the place
// takes, put there, are exactly the trees of n that agree with the top plan outside the place, each
// once, the top plan among them. Counts each kind of place seen in *kinds.
void check_places(plan_space &s, std::uint64_t n, std::size_t every,
                  std::map<place::takes, std::size_t> &kinds)
{
    const std::vector<tree> all = every_tree(s, n);
    for (std::size_t j = 0; j < all.size(); j += every) {
        const tree &top = all[j];
        const std::vector<place> ps = places_of(top);
        ASSERT_EQ(ps.size(), nodes_below(top)) << to_text(top);
        for (const place &p : ps) {
            ++kinds[p.what];
            EXPECT_EQ(no_depth(p.now), no_depth(subtree(top, p.path))) << to_text(top);
            std::set<std::uint64_t> made;
            const std::uint64_t c = count_at(s, p).to_u64();
            for (std::uint64_t r = 0; r < c; ++r) {
                const tree u = replaced(top, p, tree_at(s, p, natural(r)));
                ASSERT_NO_THROW(made.insert(s.rank(u, false).to_u64()))
                    << to_text(top) << " -> " << to_text(u);
            }
            EXPECT_EQ(made.size(), c) << to_text(top) << ": a place took a tree twice";
            std::set<std::uint64_t> fit;
            for (std::uint64_t r = 0; r < all.size(); ++r) {
                if (agree_outside(top, all[r], p.path)) {
                    fit.insert(r);
                }
            }
            EXPECT_EQ(made, fit) << to_text(top) << ", place of depth " << p.path.size();
            EXPECT_TRUE(made.count(j) == 1) << to_text(top);
        }
    }
}

TEST(NeighboursTest, PlacesTakeExactlyTheTreesThatFit)
{
    plan_space s;
    std::map<place::takes, std::size_t> kinds;
    // Every tree of the unlisted lengths up to 6 and of 16, and about 50 of 10 and of 12.
    for (const std::uint64_t n : {2u, 3u, 4u, 5u, 6u, 16u}) {
        check_places(s, checked(n), 1, kinds);
    }
    for (const std::uint64_t n : {10u, 12u}) {
        check_places(s, checked(n), s.count(n, false).to_u64() / 50 + 1, kinds);
    }
    // Every kind of place came up.
    EXPECT_GT(kinds[place::takes::slot], 0u);
    EXPECT_GT(kinds[place::takes::fused], 0u);
    EXPECT_GT(kinds[place::takes::inner], 0u);
    EXPECT_GT(kinds[place::takes::fused_pass], 0u);
}

TEST(NeighboursTest, PassesArePlacesWrittenOrNot)
{
    // stockham 16 dit [4 4] writes no child: its two passes are its places, each a pass of 4.
    const tree t = from_text("stockham 16 dit [4 4]");
    const std::vector<place> ps = places_of(t);
    ASSERT_EQ(ps.size(), 2u);
    for (std::size_t i = 0; i < 2; ++i) {
        EXPECT_EQ(ps[i].path, std::vector<std::size_t>{i});
        EXPECT_EQ(ps[i].what, place::takes::slot);
        EXPECT_EQ(ps[i].at.pos, space::position::pass);
        EXPECT_EQ(ps[i].at.n, 4u);
        EXPECT_EQ(ps[i].now, codelet_node(4));
    }
    // A redraw of the twiddled pass to direct 4 writes every pass out; back to the codelet, none.
    const tree u = replaced(t, ps[1], direct_node(4));
    EXPECT_EQ(to_text(u), "stockham 16 dit [4 4] (codelet 4) (direct 4)");
    EXPECT_EQ(replaced(u, places_of(u)[1], codelet_node(4)), t);
    // A leaf has no place.
    EXPECT_TRUE(places_of(codelet_node(16)).empty());
    EXPECT_TRUE(places_of(direct_node(16)).empty());
}

TEST(NeighboursTest, FusedSecondTransformsStayFused)
{
    plan_space s;
    // Rader 5 (a), M = 4, fused: the second transform's place takes the fused transforms of 4,
    // and its pass 1 is the codelet, the one tree there.
    const tree t = from_text("rader 5 a M=4 fuse (codelet 4) (stockham 4 dit [2 2])");
    ASSERT_NO_THROW(s.rank(t, false));
    const std::vector<place> ps = places_of(t);
    ASSERT_EQ(ps.size(), 4u);
    EXPECT_EQ(ps[1].what, place::takes::fused);
    EXPECT_EQ(count_at(s, ps[1]), s.fused_count(4));
    EXPECT_EQ(ps[2].what, place::takes::fused_pass);
    EXPECT_EQ(count_at(s, ps[2]), natural(1));
    EXPECT_EQ(ps[3].what, place::takes::slot);
    for (std::uint64_t r = 0; r < s.fused_count(4).to_u64(); ++r) {
        const tree u = replaced(t, ps[1], tree_at(s, ps[1], natural(r)));
        EXPECT_TRUE(u.fuse);
        EXPECT_NO_THROW(s.rank(u, false)) << to_text(u);
    }
    EXPECT_THROW(tree_at(s, ps[2], natural(1)), std::out_of_range);
    // Unfused, the same place takes the unfused trees of 4.
    const tree v = from_text("rader 5 a M=4 (codelet 4) (codelet 4)");
    const std::vector<place> qs = places_of(v);
    ASSERT_EQ(qs.size(), 2u);
    EXPECT_EQ(qs[1].what, place::takes::slot);
    EXPECT_EQ(count_at(s, qs[1]), s.count({4, space::position::any, false, false, false}));
}

// ---- The draw ---------------------------------------------------------------------------------

std::vector<neighbour> drawn(plan_space &s, std::uint64_t n, int f, const std::vector<tree> &tops,
                             const std::vector<tree> &taken, neighbour_stats *stats = nullptr,
                             std::size_t count = kNeighbours, std::uint64_t max_tries = kMaxTries)
{
    ref::SplitMix64 g(generator_start(f, checked(n)));
    return neighbours(s, n, f, tops, taken, [&g] { return g.next(); }, stats, count, max_tries);
}

double chi2_bound(std::size_t cells)
{
    // cells - 1 degrees of freedom: mean d, sd sqrt(2d). Six standard deviations above.
    const double d = static_cast<double>(cells) - 1.0;
    return d + 6.0 * std::sqrt(2.0 * d);
}

TEST(NeighboursTest, UniformAsTheRuleSays)
{
    plan_space s;
    const std::uint64_t n = checked(12);
    const std::vector<tree> all = every_tree(s, n);
    // A leaf, which is skipped, and six top plans whose places take 2 to 40 trees, not all alike,
    // so that "a place, then one of its trees" differs from "one of all (place, tree) pairs".
    std::vector<tree> tops = {direct_node(12)};
    std::set<std::uint64_t> sizes;
    for (std::size_t r = 0; r < all.size() && tops.size() < 7; r += 7) {
        std::set<std::uint64_t> here;
        for (const place &q : places_of(all[r])) {
            here.insert(count_at(s, q).to_u64());
        }
        if (here.size() >= 2 && *here.rbegin() <= 40 && lowerable(all[r], false)) {
            tops.push_back(all[r]);
            sizes.insert(here.begin(), here.end());
        }
    }
    ASSERT_EQ(tops.size(), 7u);
    ASSERT_GE(sizes.size(), 3u);
    std::map<std::uint64_t, double> p; // the rule's chance of each first draw, by rank
    std::size_t with_places = 0;
    for (const tree &t : tops) {
        with_places += places_of(t).empty() ? 0 : 1;
    }
    ASSERT_EQ(with_places, 6u);
    for (const tree &t : tops) {
        const std::vector<place> ps = places_of(t);
        for (const place &q : ps) {
            const std::uint64_t c = count_at(s, q).to_u64();
            for (std::uint64_t r = 0; r < c; ++r) {
                const tree u = replaced(t, q, tree_at(s, q, natural(r)));
                p[s.rank(u, false).to_u64()] += 1.0 / static_cast<double>(with_places) /
                                                static_cast<double>(ps.size()) /
                                                static_cast<double>(c);
            }
        }
    }
    // A draw is kept when it has a plan and is not a top plan: the rule's chances, given that.
    std::set<bytes_t> top_bytes;
    for (const tree &t : tops) {
        top_bytes.insert(bytes_of(t));
    }
    double kept = 0;
    for (auto it = p.begin(); it != p.end();) {
        const tree &u = all[it->first];
        if (!lowerable(u, false) || top_bytes.count(bytes_of(u)) != 0) {
            it = p.erase(it);
        } else {
            kept += it->second;
            ++it;
        }
    }
    ASSERT_GE(p.size(), 20u);
    constexpr int kDraws = 40'000;
    ref::SplitMix64 g(0x4e45494748423031ULL);
    std::map<std::uint64_t, int> hits;
    for (int d = 0; d < kDraws; ++d) {
        const std::vector<neighbour> one =
            neighbours(s, n, 1, tops, {}, [&g] { return g.next(); }, nullptr, 1);
        ASSERT_EQ(one.size(), 1u);
        EXPECT_NE(one[0].from, 0u);
        ++hits[one[0].plan.rank.to_u64()];
    }
    double chi2 = 0;
    for (const auto &[r, q] : p) {
        const double expected = kDraws * q / kept;
        const double h = hits.count(r) != 0 ? hits[r] : 0;
        chi2 += (h - expected) * (h - expected) / expected;
    }
    for (const auto &[r, h] : hits) {
        EXPECT_EQ(p.count(r), 1u) << "drew rank " << r << ", which the rule never keeps";
    }
    EXPECT_LT(chi2, chi2_bound(p.size()));
}

// The rule, simulated with a separate generator of the same start: the seed's random plans first,
// then each neighbour by its three words, repeats found by full bytes.
struct simulated {
    std::vector<std::string> texts;
    std::vector<std::size_t> from, at;
    neighbour_stats stats;
};

simulated simulate(plan_space &s, std::uint64_t n, int f, const std::vector<tree> &tops,
                   std::size_t count)
{
    ref::SplitMix64 g(generator_start(f, n));
    const auto next = [&g] { return g.next(); };
    std::set<bytes_t> seen;
    for (const tree &t : tops) {
        seen.insert(bytes_of(t));
    }
    for (const random_plan &r : random_plans(s, n, f, tops, next, draw_rule::by_kind)) {
        seen.insert(bytes_of(r.t));
    }
    std::vector<std::size_t> eligible;
    for (std::size_t j = 0; j < tops.size(); ++j) {
        if (nodes_below(tops[j]) != 0) {
            eligible.push_back(j);
        }
    }
    simulated out;
    while (out.texts.size() < count) {
        bool placed = false;
        for (std::uint64_t tries = 0; tries < kMaxTries && !placed; ++tries) {
            const std::size_t j = eligible[g.below(static_cast<std::uint64_t>(eligible.size()))];
            const std::vector<place> ps = places_of(tops[j]);
            const std::size_t i = g.below(ps.size());
            const natural c = count_at(s, ps[i]);
            const tree u =
                replaced(tops[j], ps[i], tree_at(s, ps[i], space::uniform_below(c, next)));
            ++out.stats.draws;
            EXPECT_TRUE(agree_outside(tops[j], u, ps[i].path));
            if (!lowerable(u, false)) {
                ++out.stats.no_plan;
                continue;
            }
            if (!seen.insert(bytes_of(u)).second) {
                ++out.stats.repeats;
                continue;
            }
            out.texts.push_back(to_text(u));
            out.from.push_back(j);
            out.at.push_back(i);
            placed = true;
        }
        if (!placed) {
            break;
        }
    }
    out.stats.empty = count - out.texts.size();
    return out;
}

// B1′'s 8 best plans of n, as stand-in top plans.
std::vector<tree> b1prime_tops(plan_space &s, std::uint64_t n)
{
    top::b1prime_ranking b;
    std::vector<tree> out;
    for (const top::found &f : top::least(s, n, b, 8)) {
        out.push_back(f.chosen);
    }
    return out;
}

TEST(NeighboursTest, TrainLengthsFollowTheRuleWordForWord)
{
    plan_space s;
    // One train length of each class (as random_plans_test.cpp), one with a large prime factor
    // (13049), 16, whose top plans include the leaf codelet 16, and 1637, where neighbours drawn
    // have no plan.
    neighbour_stats total;
    std::size_t leaves = 0;
    for (const std::uint64_t n : {16u, 1024u, 1051u, 1089u, 1176u, 1215u, 1237u, 1637u, 13049u}) {
        checked(n);
        const std::vector<tree> tops = b1prime_tops(s, n);
        ASSERT_FALSE(tops.empty()) << n;
        for (const tree &t : tops) {
            leaves += places_of(t).empty() ? 1 : 0;
        }
        for (int f = 1; f <= 3; ++f) {
            ref::SplitMix64 g(generator_start(f, n));
            const auto next = [&g] { return g.next(); };
            const std::vector<random_plan> random =
                random_plans(s, n, f, tops, next, draw_rule::by_kind);
            std::vector<tree> taken;
            for (const random_plan &r : random) {
                taken.push_back(r.t);
            }
            neighbour_stats st;
            const std::vector<neighbour> got = neighbours(s, n, f, tops, taken, next, &st);
            const simulated sim = simulate(s, n, f, tops, kNeighbours);
            ASSERT_EQ(got.size(), sim.texts.size()) << n << " seed " << f;
            EXPECT_EQ(got.size(), kNeighbours) << n << " seed " << f;
            std::set<bytes_t> sample;
            for (const tree &t : tops) {
                sample.insert(bytes_of(t));
            }
            for (const tree &t : taken) {
                sample.insert(bytes_of(t));
            }
            for (std::size_t i = 0; i < got.size(); ++i) {
                const random_plan &p = got[i].plan;
                char id[8];
                std::snprintf(id, sizeof id, "f%dn%02zu", f, i + 1);
                EXPECT_EQ(p.id, id);
                EXPECT_EQ(to_text(p.t), sim.texts[i]) << n << " seed " << f << " place " << i;
                EXPECT_EQ(got[i].from, sim.from[i]);
                EXPECT_EQ(got[i].place, sim.at[i]);
                EXPECT_EQ(p.rank, s.rank(p.t, false));
                const bytes_t b = bytes_of(p.t);
                EXPECT_EQ(p.hash, fnv1a(b));
                EXPECT_EQ(p.size, b.size());
                EXPECT_TRUE(sample.insert(b).second) << n << ": a plan already in the sample";
                const std::vector<place> qs = places_of(tops[got[i].from]);
                EXPECT_TRUE(agree_outside(tops[got[i].from], p.t, qs[got[i].place].path));
            }
            EXPECT_EQ(st.draws, sim.stats.draws);
            EXPECT_EQ(st.no_plan, sim.stats.no_plan);
            EXPECT_EQ(st.repeats, sim.stats.repeats);
            EXPECT_EQ(st.empty, 0u);
            EXPECT_EQ(st.draws, kNeighbours + st.no_plan + st.repeats);
            total.no_plan += st.no_plan;
            total.repeats += st.repeats;
        }
        // The same seed draws the same neighbours; the seeds draw different ones.
        neighbour_stats a, b;
        const std::vector<neighbour> x = drawn(s, n, 1, tops, {}, &a);
        const std::vector<neighbour> y = drawn(s, n, 1, tops, {}, &b);
        const std::vector<neighbour> z = drawn(s, n, 2, tops, {});
        ASSERT_EQ(x.size(), y.size());
        for (std::size_t i = 0; i < x.size(); ++i) {
            EXPECT_EQ(x[i].plan.t, y[i].plan.t);
        }
        EXPECT_EQ(a.draws, b.draws);
        bool differ = false;
        for (std::size_t i = 0; i < x.size() && i < z.size(); ++i) {
            differ = differ || x[i].plan.t != z[i].plan.t;
        }
        EXPECT_TRUE(differ) << n;
    }
    // The branches the rule's text names were taken: a leaf top plan skipped, a neighbour with no
    // plan drawn again, and a repeat drawn again.
    EXPECT_GT(leaves, 0u);
    EXPECT_GT(total.no_plan, 0u);
    EXPECT_GT(total.repeats, 0u);
}

TEST(NeighboursTest, LeafTopPlansAreSkipped)
{
    plan_space s;
    const std::uint64_t n = checked(16);
    neighbour_stats st;
    // No top plan with a place: no draw at all, every place empty.
    EXPECT_TRUE(drawn(s, n, 1, {codelet_node(16), direct_node(16)}, {}, &st).empty());
    EXPECT_EQ(st.draws, 0u);
    EXPECT_EQ(st.empty, kNeighbours);
    // With one, every neighbour edits it.
    // With one, every neighbour edits it. stockham 16 dif [2 8] has 2 neighbours outside the
    // sample, so the third place is left empty after max_tries draws, all repeats.
    const tree t = from_text("stockham 16 dif [2 8]");
    const std::vector<neighbour> got =
        drawn(s, n, 2, {codelet_node(16), t, direct_node(16)}, {}, &st);
    ASSERT_EQ(got.size(), 2u);
    for (const neighbour &nb : got) {
        EXPECT_EQ(nb.from, 1u);
    }
    EXPECT_EQ(st.empty, kNeighbours - 2);
    EXPECT_EQ(st.repeats, kMaxTries);
}

TEST(NeighboursTest, RunningOut)
{
    plan_space s;
    const std::uint64_t n = checked(4);
    const std::vector<tree> all = every_tree(s, n);
    // Every tree of 4 is a top plan or taken: nothing is left, and the draw stops after max_tries.
    std::vector<tree> tops, taken;
    for (std::size_t r = 0; r < all.size(); ++r) {
        if (lowerable(all[r], false)) {
            (places_of(all[r]).empty() ? taken : tops).push_back(all[r]);
        }
    }
    ASSERT_FALSE(tops.empty());
    neighbour_stats st;
    EXPECT_TRUE(drawn(s, n, 1, tops, taken, &st, 3, 50).empty());
    EXPECT_EQ(st.draws, 50u);
    EXPECT_EQ(st.empty, 3u);
    // Two top plans freed, each reached by the top plans kept: both are found, then the draw stops.
    const auto reach_of = [&s](const std::vector<tree> &from) {
        std::set<std::uint64_t> reach;
        for (const tree &t : from) {
            for (const place &p : places_of(t)) {
                for (std::uint64_t r = 0; r < count_at(s, p).to_u64(); ++r) {
                    reach.insert(s.rank(replaced(t, p, tree_at(s, p, natural(r))), false).to_u64());
                }
            }
        }
        return reach;
    };
    std::vector<tree> kept = tops;
    std::set<std::uint64_t> freed;
    for (std::size_t j = 0; j < kept.size() && freed.size() < 2;) {
        std::vector<tree> others = kept;
        others.erase(others.begin() + static_cast<std::ptrdiff_t>(j));
        const std::uint64_t r = s.rank(kept[j], false).to_u64();
        if (reach_of(others).count(r) != 0) {
            freed.insert(r);
            kept = others;
        } else {
            ++j;
        }
    }
    ASSERT_EQ(freed.size(), 2u);
    ASSERT_FALSE(kept.empty());
    const std::set<std::uint64_t> reach = reach_of(kept);
    for (const std::uint64_t r : freed) {
        ASSERT_EQ(reach.count(r), 1u);
    }
    const std::vector<neighbour> got = drawn(s, n, 1, kept, taken, &st, 3, 500);
    ASSERT_EQ(got.size(), 2u);
    for (const neighbour &nb : got) {
        EXPECT_EQ(freed.count(nb.plan.rank.to_u64()), 1u);
    }
    EXPECT_EQ(st.empty, 1u);
}

TEST(NeighboursTest, SharedIdsOverRandomPlansAndNeighbours)
{
    // U4 over a seed's random plans and neighbours together: equal ids go with equal plans across
    // the three seeds, and within a seed every id is different.
    plan_space s;
    const std::uint64_t n = checked(16);
    const std::vector<tree> tops = b1prime_tops(s, n);
    std::vector<std::vector<random_plan>> by_seed;
    for (int f = 1; f <= 3; ++f) {
        ref::SplitMix64 g(generator_start(f, n));
        const auto next = [&g] { return g.next(); };
        std::vector<random_plan> plans = random_plans(s, n, f, tops, next, draw_rule::by_kind);
        std::vector<tree> taken;
        for (const random_plan &r : plans) {
            taken.push_back(r.t);
        }
        for (neighbour &nb : neighbours(s, n, f, tops, taken, next)) {
            plans.push_back(std::move(nb.plan));
        }
        EXPECT_EQ(plans.size(), kRandomPlans + kNeighbours);
        by_seed.push_back(std::move(plans));
    }
    const std::size_t changed = shared_ids(by_seed);
    EXPECT_GT(changed, 0u); // 16 has 106 trees: the seeds share some
    std::map<std::string, bytes_t> by_id;
    for (const std::vector<random_plan> &plans : by_seed) {
        std::set<std::string> ids;
        for (const random_plan &p : plans) {
            EXPECT_TRUE(ids.insert(p.id).second) << p.id;
            const bytes_t b = bytes_of(p.t);
            const auto [it, fresh] = by_id.emplace(p.id, b);
            EXPECT_TRUE(fresh || it->second == b) << p.id;
        }
    }
    std::map<bytes_t, std::string> by_bytes;
    for (const auto &[id, b] : by_id) {
        EXPECT_TRUE(by_bytes.emplace(b, id).second) << "one plan under two ids: " << id;
    }
}

TEST(NeighboursTest, Refusals)
{
    plan_space s;
    const std::uint64_t n = checked(16);
    const tree t = from_text("stockham 16 dit [4 4]");
    ref::SplitMix64 g(1);
    const auto next = [&g] { return g.next(); };
    EXPECT_THROW(neighbours(s, n, 0, {t}, {}, next), std::invalid_argument);
    EXPECT_THROW(neighbours(s, n, 4, {t}, {}, next), std::invalid_argument);
    // A top plan of another length, or outside the space (a split as a split's pass).
    EXPECT_THROW(neighbours(s, n, 1, {from_text("stockham 8 dit [2 4]")}, {}, next),
                 std::invalid_argument);
    const tree nested = from_text("stockham 16 dit [4 4] (stockham 4 dit [2 2]) (codelet 4)");
    EXPECT_THROW(neighbours(s, n, 1, {nested}, {}, next), std::invalid_argument);
    // A split not in its canonical form, and a place not below the tree.
    EXPECT_THROW(places_of(from_text("stockham 16 dit [4 4] (codelet 4) (codelet 4)")),
                 std::invalid_argument);
    place far = places_of(t)[0];
    far.path = {5};
    EXPECT_THROW(replaced(t, far, codelet_node(4)), std::invalid_argument);
    far.path = {0, 0};
    EXPECT_THROW(replaced(t, far, codelet_node(4)), std::invalid_argument);
    EXPECT_THROW(tree_at(s, places_of(t)[0], count_at(s, places_of(t)[0])), std::out_of_range);
    // A place of another tree, or a tree of another length at a place.
    const place other = places_of(from_text("gt 12 scratch (codelet 3) (codelet 4)"))[0];
    EXPECT_THROW(replaced(t, other, codelet_node(4)), std::invalid_argument);
    EXPECT_THROW(replaced(t, places_of(t)[0], codelet_node(8)), std::invalid_argument);
    // A length outside [1, 2^20], with or without top plans.
    EXPECT_THROW(neighbours(s, 0, 1, {}, {}, next), std::invalid_argument);
    EXPECT_THROW(neighbours(s, (std::uint64_t{1} << 20) + 1, 1, {}, {}, next),
                 std::invalid_argument);
}

} // namespace
} // namespace fcp::planner::sample
