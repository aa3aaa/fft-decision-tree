// The plans B2 searches (docs/planners/plan-space.md): the counting DP, enumeration by rank and the
// uniform draw, and B2's minimum over every plan of a length.
//
// Counting, ranks and draws do not depend on the model and may use any length (docs/prereg.md
// section 2). The tests that run B2, a fitted planner, use train and unlisted lengths only; every
// length here passes require_non_test before anything uses it.
#include "b2.hpp"
#include "features.hpp"
#include "natural.hpp"
#include "node_ops.hpp"
#include "plan_space.hpp"
#include "prereg_lengths.hpp"
#include "rng.hpp"

#include "fcp/planner/compose.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/goodthomas.hpp"
#include "fcp/planner/numtheory.hpp"
#include "fcp/planner/tree.hpp"
#include "fcp/planner/validate.hpp"

#include "builder.hpp"
#include "candidates.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <numeric>
#include <optional>
#include <ostream>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::planner::space {
// gtest prints a natural in decimal.
void PrintTo(const natural &x, std::ostream *os)
{
    *os << x.decimal();
}
} // namespace fcp::planner::space

namespace {

using namespace fcp;
using namespace fcp::planner;
using namespace fcp::planner::space;

__extension__ typedef unsigned __int128 u128;

std::uint64_t checked(std::uint64_t n)
{
    prereg::require_non_test(n);
    return n;
}

std::vector<std::uint64_t> train_lengths()
{
    std::vector<std::uint64_t> out;
    for (const std::uint64_t n :
         prereg::lengths_in(1, std::uint64_t{1} << 20, prereg::split::train)) {
        out.push_back(checked(n));
    }
    return out;
}

// The train and unlisted lengths below 400 with at most 10 000 plans out of place (the others
// below 400 are test lengths or have more): 3 to 25 728 plans each, in place or not.
const std::vector<std::uint64_t> kSmall = {1, 2, 3, 4, 5, 6, 10, 12, 16, 27, 64, 256};

natural from_u128(u128 v)
{
    return natural::from_words(
        {static_cast<std::uint64_t>(v), static_cast<std::uint64_t>(v >> 64)});
}

natural random_natural(ref::SplitMix64 &g, std::size_t words)
{
    std::vector<std::uint64_t> w(words);
    for (std::uint64_t &x : w) {
        x = g.next();
    }
    if (words > 0 && g.below(4) == 0) {
        w.back() >>= g.below(64); // a top word of any width
    }
    return natural::from_words(std::move(w));
}

tree strip_depths(tree t)
{
    t.kernel_depth.reset();
    for (tree &c : t.children) {
        c = strip_depths(std::move(c));
    }
    return t;
}

// The root kind of a plan, an adapter taking its child's: its stratum.
candidate stratum_of(const tree &t)
{
    return t.kind == candidate::adapter ? t.children.at(0).kind : t.kind;
}

// ---- A brute-force enumeration of B2's trees ----------------------------------------------------
//
// Written from docs/planners/b2.md section 4 directly, by generating every tree, with none of
// plan_space's counting or order: the two must give the same set.

bool fixed_radix(std::uint64_t n)
{
    return n <= 16 && is_fixed_radix(static_cast<unsigned>(n));
}

std::vector<std::uint64_t> factors_of(std::uint64_t n) // 1 < d < n, ascending
{
    std::vector<std::uint64_t> d = proper_divisors(n);
    std::sort(d.begin(), d.end());
    return d;
}

// Every ordered factorisation of n into parts >= 2 (one part included).
void factorisations(std::uint64_t n, std::vector<unsigned> &cur,
                    std::vector<std::vector<unsigned>> &out)
{
    cur.push_back(static_cast<unsigned>(n));
    out.push_back(cur);
    cur.pop_back();
    for (const std::uint64_t d : factors_of(n)) {
        cur.push_back(static_cast<unsigned>(d));
        factorisations(n / d, cur, out);
        cur.pop_back();
    }
}

// Every ordered factorisation of n into pairwise coprime parts >= 2.
void coprime_factorisations(std::uint64_t n, std::vector<std::uint64_t> &cur,
                            std::vector<std::vector<std::uint64_t>> &out)
{
    cur.push_back(n);
    out.push_back(cur);
    cur.pop_back();
    for (const std::uint64_t d : factors_of(n)) {
        if (std::gcd(d, n / d) == 1) {
            cur.push_back(d);
            coprime_factorisations(n / d, cur, out);
            cur.pop_back();
        }
    }
}

std::vector<tree> brute(std::uint64_t n, position pos, bool src, bool dst, bool in_place);

// Every way to pick one tree from each list.
template <class Make>
void product(const std::vector<std::vector<tree>> &choices, std::vector<tree> &cur, Make &&make)
{
    if (cur.size() == choices.size()) {
        make(cur);
        return;
    }
    for (const tree &t : choices[cur.size()]) {
        cur.push_back(t);
        product(choices, cur, make);
        cur.pop_back();
    }
}

std::vector<tree> brute_own(std::uint64_t n, position pos, bool src, bool dst)
{
    std::vector<tree> out;
    if (fixed_radix(n)) {
        out.push_back(codelet_node(n));
    }
    if (n <= 64) {
        out.push_back(direct_node(n));
    }
    if (pos != position::pass) { // splits: pass 1 reads src, the last pass writes dst
        std::vector<std::vector<unsigned>> fs;
        std::vector<unsigned> cur;
        factorisations(n, cur, fs);
        for (const std::vector<unsigned> &rs : fs) {
            if (rs.size() < 2) {
                continue;
            }
            std::vector<std::vector<tree>> choices;
            for (std::size_t i = 0; i < rs.size(); ++i) {
                choices.push_back(
                    brute(rs[i], position::pass, i == 0 && src, i + 1 == rs.size() && dst, false));
            }
            for (const split_order order : {split_order::dit, split_order::dif}) {
                std::vector<tree> pick;
                product(choices, pick, [&](const std::vector<tree> &p) {
                    out.push_back(stockham_passes_node(rs, order, p));
                });
            }
        }
    }
    if (pos !=
        position::factor) { // Good-Thomas: factor 1 through the input map, the last the output
        std::vector<std::vector<std::uint64_t>> fs;
        std::vector<std::uint64_t> cur;
        coprime_factorisations(n, cur, fs);
        for (const std::vector<std::uint64_t> &f : fs) {
            if (f.size() < 2) {
                continue;
            }
            std::vector<std::vector<tree>> choices;
            for (std::size_t i = 0; i < f.size(); ++i) {
                choices.push_back(brute(f[i], position::factor, i == 0, i + 1 == f.size(), false));
            }
            std::vector<tree> pick;
            product(choices, pick, [&](const std::vector<tree> &p) {
                out.push_back(gt_node(gt_variant::scratch, p));
            });
        }
    }
    for (const candidate kind :
         {candidate::rader_unpadded, candidate::rader_padded, candidate::bluestein}) {
        for (const std::uint64_t M : convolution_lengths(kind, n)) {
            const std::vector<tree> firsts =
                brute(M, position::any, kind == candidate::rader_unpadded, false, false);
            const std::vector<tree> seconds = brute(M, position::any, false, false, false);
            std::vector<tree> fused; // DIT splits of M whose pass 1 is a codelet
            if (kind != candidate::bluestein) {
                std::vector<std::vector<unsigned>> fs;
                std::vector<unsigned> cur;
                factorisations(M, cur, fs);
                for (const std::vector<unsigned> &rs : fs) {
                    if (rs.size() < 2 || !fixed_radix(rs[0])) {
                        continue;
                    }
                    std::vector<std::vector<tree>> choices{{codelet_node(rs[0])}};
                    for (std::size_t i = 1; i < rs.size(); ++i) {
                        choices.push_back(brute(rs[i], position::pass, false, false, false));
                    }
                    std::vector<tree> pick;
                    product(choices, pick, [&](const std::vector<tree> &p) {
                        fused.push_back(stockham_passes_node(rs, split_order::dit, p));
                    });
                }
            }
            for (const tree &a : firsts) {
                for (const tree &b : seconds) {
                    if (kind == candidate::bluestein) {
                        out.push_back(bluestein_node(n, M, a, b));
                    } else if (kind == candidate::rader_unpadded) {
                        out.push_back(rader_a_node(n, a, b));
                    } else {
                        out.push_back(rader_b_node(n, M, a, b));
                    }
                }
                for (const tree &b : fused) {
                    out.push_back(kind == candidate::rader_unpadded
                                      ? rader_a_node(n, a, b, std::nullopt, true)
                                      : rader_b_node(n, M, a, b, std::nullopt, true));
                }
            }
        }
    }
    return out;
}

std::vector<tree> brute(std::uint64_t n, position pos, bool src, bool dst, bool in_place)
{
    std::vector<tree> out = brute_own(n, pos, src, dst);
    if (src || in_place) {
        for (tree &t : brute_own(n, pos, false, dst)) {
            out.push_back(adapter_node(adapter_kind::to_scratch, std::move(t)));
        }
    }
    if (dst || in_place) {
        for (tree &t : brute_own(n, pos, src, false)) {
            out.push_back(adapter_node(adapter_kind::in_place_by_copy, std::move(t)));
        }
    }
    return out;
}

// ---- natural
// -------------------------------------------------------------------------------------

TEST(PlanSpaceNatural, AgreesWithMachineArithmetic)
{
    ref::SplitMix64 g(0x5350414345303031ULL);
    for (int i = 0; i < 2000; ++i) {
        const std::uint64_t a = g.next() >> g.below(64);
        const std::uint64_t b = (g.next() >> g.below(64)) | 1u;
        const natural x(a);
        const natural y(b);
        EXPECT_EQ(x + y, from_u128(static_cast<u128>(a) + b));
        EXPECT_EQ(x * y, from_u128(static_cast<u128>(a) * b));
        if (a >= b) {
            EXPECT_EQ(x - y, natural(a - b));
        }
        const quotient qr = divide(x * y + natural(a % b), y);
        EXPECT_EQ(qr.q, x) << a << " " << b;
        EXPECT_EQ(qr.r, natural(a % b));
        EXPECT_EQ(x < y, a < b);
        EXPECT_EQ(x.decimal(), std::to_string(a));
        EXPECT_EQ(natural::from_decimal(std::to_string(a)), x);
    }
}

TEST(PlanSpaceNatural, DividesWideNumbers)
{
    ref::SplitMix64 g(0x5350414345303032ULL);
    for (int i = 0; i < 400; ++i) {
        const natural a = random_natural(g, 1 + g.below(30));
        natural b = random_natural(g, 1 + g.below(20));
        if (b.is_zero()) {
            b = natural(1);
        }
        const quotient qr = divide(a, b);
        EXPECT_TRUE(qr.r < b);
        EXPECT_EQ(qr.q * b + qr.r, a);
        EXPECT_EQ(natural::from_decimal(a.decimal()), a);
        EXPECT_EQ((a + b) - b, a);
    }
}

TEST(PlanSpaceNatural, KnownValuesAndRefusals)
{
    const natural two64 = natural::from_words({0, 1});
    EXPECT_EQ(two64.decimal(), "18446744073709551616");
    EXPECT_EQ((two64 * two64).decimal(), "340282366920938463463374607431768211456");
    EXPECT_EQ(natural(10000000000000000000ULL).decimal(), "10000000000000000000");
    const natural e38 = natural::from_decimal("100000000000000000000000000000000000000");
    EXPECT_EQ(e38.decimal(), "100000000000000000000000000000000000000");
    EXPECT_EQ(divide(e38, natural(10000000000000000000ULL)).q.decimal(), "10000000000000000000");
    EXPECT_EQ(natural().decimal(), "0");
    EXPECT_EQ(two64.bit_width(), 65u);
    EXPECT_EQ(natural::from_words({5, 0, 0}).words().size(), 1u);
    EXPECT_THROW((void)two64.to_u64(), std::overflow_error);
    EXPECT_THROW((void)(natural(1) - natural(2)), std::domain_error);
    EXPECT_THROW((void)divide(natural(1), natural()), std::domain_error);
    EXPECT_THROW((void)natural::from_decimal("12a"), std::invalid_argument);
    EXPECT_THROW((void)natural::from_decimal(""), std::invalid_argument);
}

// ---- The uniform draw -------------------------------------------------------------------------

TEST(PlanSpaceSample, OneWordIsSplitMix64Below)
{
    ref::SplitMix64 pick(0x5350414345303033ULL);
    for (int i = 0; i < 2000; ++i) {
        const std::uint64_t c = (pick.next() >> pick.below(64)) | 1u;
        const std::uint64_t seed = pick.next();
        ref::SplitMix64 a(seed);
        ref::SplitMix64 b(seed);
        EXPECT_EQ(uniform_below(natural(c), [&] { return a.next(); }), natural(b.below(c)));
        EXPECT_EQ(a.next(), b.next()) << "as many words drawn";
    }
}

TEST(PlanSpaceSample, SeveralWordsFollowThePreregRule)
{
    // c = 2^64 + 1: c - 1 needs two words, so k = 2. 2^128 mod c = 1, so x is kept below
    // 2^128 - 1: the all-ones draw is drawn again, and the next one, 5 + 7·2^64, is kept.
    const natural c = natural::from_words({1, 1});
    const std::vector<std::uint64_t> words = {~0ULL, ~0ULL, 5, 7};
    std::size_t used = 0;
    const natural r = uniform_below(c, [&] { return words.at(used++); });
    EXPECT_EQ(used, 4u);
    EXPECT_EQ(r, divide(natural::from_words({5, 7}), c).r);
    EXPECT_THROW((void)uniform_below(natural(), [] { return std::uint64_t{0}; }),
                 std::invalid_argument);
    // Every value of a two-word c is reached, none above.
    const natural small = natural::from_words({3, 1}); // 2^64 + 3
    ref::SplitMix64 g(9);
    for (int i = 0; i < 200; ++i) {
        EXPECT_TRUE(uniform_below(small, [&] { return g.next(); }) < small);
    }
}

// ---- Counts -------------------------------------------------------------------------------------

TEST(PlanSpaceCount, SmallLengthsByHand)
{
    plan_space ps;
    // 1: direct 1; in place also each adapter around it.
    EXPECT_EQ(ps.count(checked(1), false), natural(1));
    EXPECT_EQ(ps.count(1, true), natural(3));
    // 2: codelet 2, direct 2.
    EXPECT_EQ(ps.count(checked(2), false), natural(2));
    // 3: codelet, direct, and Rader (a) with M = 2: a first transform reading through Rader's map
    // (codelet 2, direct 2, to_scratch around each: 4) times a second (codelet 2, direct 2; no
    // split of 2 to fuse).
    EXPECT_EQ(ps.count(checked(3), false), natural(10));
    // 4: codelet, direct, and the splits [2 2], DIT and DIF, two choices per pass.
    EXPECT_EQ(ps.count(checked(4), false), natural(10));
    EXPECT_EQ(ps.count(4, true), natural(30));
    // 6: direct; splits [2 3] and [3 2], 2·10 trees each way, DIT and DIF: 80; Good-Thomas
    // (2)(3) and (3)(2), each factor with its adapter (4·20 each): 160.
    EXPECT_EQ(ps.count(checked(6), false), natural(241));
    EXPECT_EQ(ps.count(6, false, candidate::direct), natural(1));
    EXPECT_EQ(ps.count(6, false, candidate::cooley_tukey), natural(80));
    EXPECT_EQ(ps.count(6, false, candidate::good_thomas), natural(160));
    EXPECT_EQ(ps.count(6, true), natural(723));
    // 10: Rader 5 (M = 4) has 28 first transforms (the 10 trees of 4, the 8 splits of 4 whose pass
    // 1 reads Rader's map with its to_scratch adapter, and to_scratch around the 10) and 12
    // second ones (10, and 2 fused), so a pass or factor of 5 has 2 + 336 = 338 trees. Splits:
    // [2 5] and [5 2], 2·338 each way, DIT and DIF: 2704. Good-Thomas (2)(5) and (5)(2), each
    // factor with its adapter: 2·(4·676) = 5408. With direct 10: 8113.
    EXPECT_EQ(ps.count(checked(10), false), natural(8113));
    EXPECT_THROW((void)ps.count(0, false), std::invalid_argument);
    EXPECT_THROW((void)ps.count((std::uint64_t{1} << 20) + 1, false), std::invalid_argument);
    EXPECT_THROW((void)ps.count(6, false, candidate::adapter), std::invalid_argument);
}

TEST(PlanSpaceCount, StrataAreRunsOfRanks)
{
    plan_space ps;
    const candidate kinds[] = {candidate::codelet,        candidate::direct,
                               candidate::cooley_tukey,   candidate::good_thomas,
                               candidate::rader_unpadded, candidate::rader_padded,
                               candidate::bluestein};
    for (const std::uint64_t n : train_lengths()) {
        for (const bool in_place : {false, true}) {
            natural sum;
            for (const candidate k : kinds) {
                ASSERT_EQ(ps.first_rank(n, in_place, k), sum);
                const natural c = ps.count(n, in_place, k);
                if (!c.is_zero()) {
                    EXPECT_EQ(stratum_of(ps.at(n, in_place, sum)), k) << n;
                    EXPECT_EQ(stratum_of(ps.at(n, in_place, sum + c - natural(1))), k) << n;
                }
                sum += c;
            }
            EXPECT_EQ(sum, ps.count(n, in_place)) << n;
        }
    }
}

// ---- Enumeration --------------------------------------------------------------------------------

TEST(PlanSpaceEnumeration, IsTheBruteForceSetInRankOrder)
{
    plan_space ps;
    for (const std::uint64_t n : kSmall) {
        checked(n);
        for (const bool in_place : {false, true}) {
            const std::vector<tree> all = brute(n, position::any, false, false, in_place);
            std::set<std::string> expect;
            for (const tree &t : all) {
                expect.insert(to_text(t));
            }
            ASSERT_EQ(expect.size(), all.size()) << "the brute force repeats a tree at " << n;
            ASSERT_EQ(ps.count(n, in_place), natural(all.size())) << n << " in place " << in_place;
            std::set<std::string> got;
            const std::uint64_t c = all.size();
            for (std::uint64_t r = 0; r < c; ++r) {
                const tree t = ps.at(n, in_place, natural(r));
                ASSERT_EQ(ps.rank(t, in_place), natural(r)) << to_text(t);
                ASSERT_NO_THROW(validate_tree(t)) << to_text(t);
                got.insert(to_text(t));
            }
            EXPECT_EQ(got, expect) << n << " in place " << in_place;
            EXPECT_THROW((void)ps.at(n, in_place, natural(c)), std::out_of_range);
        }
    }
}

TEST(PlanSpaceEnumeration, RanksRoundTripAtEveryTrainLength)
{
    plan_space ps;
    ref::SplitMix64 g(0x5350414345303034ULL);
    for (const std::uint64_t n : train_lengths()) {
        for (const bool in_place : {false, true}) {
            const natural c = ps.count(n, in_place);
            std::vector<natural> ranks = {natural(), c - natural(1)};
            for (int i = 0; i < 20; ++i) {
                ranks.push_back(uniform_below(c, [&] { return g.next(); }));
            }
            for (const natural &r : ranks) {
                const tree t = ps.at(n, in_place, r);
                ASSERT_EQ(ps.rank(t, in_place), r) << n << " " << to_text(t);
                ASSERT_NO_THROW(validate_tree(t)) << to_text(t);
            }
        }
    }
}

TEST(PlanSpaceEnumeration, RefusesTreesOutsideTheSpace)
{
    plan_space ps;
    const auto refused = [&](const tree &t, bool in_place) {
        EXPECT_THROW((void)ps.rank(t, in_place), std::invalid_argument) << to_text(t);
    };
    // A split as a split's pass: a longer split, not a plan of its own.
    refused(stockham_node({4, 3}, split_order::dit, stockham_node({2, 2}, split_order::dit)),
            false);
    // A Good-Thomas node of another variant, or as a Good-Thomas factor.
    refused(good_thomas_tree(4, 3, gt_variant::rotated), false);
    refused(gt_node(gt_variant::scratch,
                    {gt_node(gt_variant::scratch, {codelet_node(4), codelet_node(3)}),
                     codelet_node(5)}),
            false);
    // An adapter at an out-of-place root, whose places are not mapped.
    refused(adapter_node(adapter_kind::to_scratch, codelet_node(8)), false);
    EXPECT_NO_THROW((void)ps.rank(adapter_node(adapter_kind::to_scratch, codelet_node(8)), true));
    // An adapter around an adapter.
    refused(adapter_node(adapter_kind::to_scratch,
                         adapter_node(adapter_kind::in_place_by_copy, codelet_node(8))),
            true);
    // A split written with every pass though only its free pass is not the default.
    tree wide = stockham_node({4, 4}, split_order::dit);
    wide.children = {direct_node(4), codelet_node(4)};
    refused(wide, false);
    // A Rader length docs/plan.md does not offer, and Bluestein of a 7-smooth length.
    refused(rader_b_node(11, 36, stockham_node({6, 6}, split_order::dit),
                         stockham_node({6, 6}, split_order::dit)),
            false);
    refused(bluestein_node(12, 25, stockham_node({5, 5}, split_order::dit),
                           stockham_node({5, 5}, split_order::dit)),
            false);
}

// ---- B2 is the minimum over its plans -----------------------------------------------------------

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

// Every plan of n lowered once: its features, or none when lower() refuses it.
std::vector<std::optional<model::fvec>> features_of_all(plan_space &ps, std::uint64_t n,
                                                        bool in_place)
{
    const std::uint64_t c = ps.count(n, in_place).to_u64();
    std::vector<std::optional<model::fvec>> out;
    out.reserve(c);
    for (std::uint64_t r = 0; r < c; ++r) {
        try {
            out.emplace_back(model::features_of(
                model::shapes_of(lower(ps.at(n, in_place, natural(r)), false, in_place)),
                model::feature_params{}));
        } catch (const unlowerable &) {
            out.emplace_back();
        }
    }
    return out;
}

TEST(PlanSpaceB2, IsTheMinimumOverEveryPlan)
{
    plan_space ps;
    for (const std::uint64_t n : kSmall) {
        checked(n);
        for (const bool in_place : {false, true}) {
            const auto phis = features_of_all(ps, n, in_place);
            for (const std::uint64_t seed : {21u, 22u, 23u, 24u, 25u, 26u}) {
                const model::theta t = random_theta(seed);
                const model::fixed_theta q = model::to_fixed(t);
                const model::fixed_theta q_fit = model::to_fixed(model::b1prime_fit_theta(t));
                std::optional<model::cost_t> least;
                std::optional<model::cost_t> least_fit;
                for (const auto &phi : phis) {
                    if (!phi) {
                        continue;
                    }
                    const model::cost_t v = model::cost(q, *phi);
                    const model::cost_t w = model::cost(q_fit, *phi);
                    least = least ? std::min(*least, v) : v;
                    least_fit = least_fit ? std::min(*least_fit, w) : w;
                }
                ASSERT_TRUE(least) << n;
                const model::b2_plan p = model::b2(n, t, false, in_place);
                EXPECT_TRUE(p.cost == *least) << "B2 at " << n << " in place " << in_place
                                              << " seed " << seed << ": " << to_text(p.chosen);
                EXPECT_NO_THROW((void)ps.rank(strip_depths(p.chosen), in_place))
                    << to_text(p.chosen);
                const model::b2_plan f =
                    model::b1prime_fit(n, model::b1prime_fit_theta(t), false, in_place);
                EXPECT_TRUE(f.cost == *least_fit) << "B1'-fit at " << n << " seed " << seed;
                model::b2_options length_only;
                length_only.state = model::dp_state::length;
                const model::b2_plan m = model::b2(n, t, false, in_place, length_only);
                EXPECT_TRUE(m.cost >= *least) << "B2- at " << n;
                EXPECT_NO_THROW((void)ps.rank(strip_depths(m.chosen), in_place))
                    << to_text(m.chosen);
            }
        }
    }
}

// At larger train lengths, no uniformly drawn plan costs less than B2's choice, and B2's choice is
// one of the plans.
TEST(PlanSpaceB2, NoDrawnPlanCostsLess)
{
    plan_space ps;
    ref::SplitMix64 g(0x5350414345303035ULL);
    const std::vector<std::uint64_t> all = train_lengths();
    for (std::size_t i = 0; i < all.size(); i += 8) {
        const std::uint64_t n = all[i];
        if (n > 20000) {
            continue;
        }
        const bool in_place = (i / 8) % 2 == 1;
        const model::theta t = random_theta(31 + i);
        const model::fixed_theta q = model::to_fixed(t);
        const model::b2_plan p = model::b2(n, t, false, in_place);
        EXPECT_NO_THROW((void)ps.rank(strip_depths(p.chosen), in_place)) << to_text(p.chosen);
        const natural c = ps.count(n, in_place);
        for (int j = 0; j < 40; ++j) {
            const tree u = ps.at(n, in_place, uniform_below(c, [&] { return g.next(); }));
            try {
                const model::cost_t v =
                    model::cost(q, model::features_of(model::shapes_of(lower(u, false, in_place)),
                                                      model::feature_params{}));
                EXPECT_TRUE(v >= p.cost) << n << ": " << to_text(u);
            } catch (const unlowerable &) {
            }
        }
    }
}

} // namespace
