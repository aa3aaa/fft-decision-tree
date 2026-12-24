// B3m's DP (docs/planners/b3m.md) and B4 (docs/planners/b4.md), with their costs measured, here by
// a stand-in timer whose "times" are B2's predictions under a θ. Under that timer B3m's minimum is
// an exact oracle: the least prediction over every plan of the plan space whose convolutions take
// B3m's lengths. B4's is the least over every plan where it times them all, and the least over its
// top-level choices where it does not. Nothing is timed.
//
// docs/prereg.md section 2: no planner of M4 runs on a test length before step 1. Every length
// here is a train length or unlisted, and each passes require_non_test before anything plans it.
#include "b2.hpp"
#include "b3m.hpp"
#include "b4.hpp"
#include "candidates.hpp"
#include "dp_costs.hpp"
#include "features.hpp"
#include "natural.hpp"
#include "node_ops.hpp"
#include "plan_space.hpp"
#include "prereg_lengths.hpp"
#include "rng.hpp"

#include "fcp/planner/compose.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/goodthomas.hpp"
#include "fcp/planner/rader.hpp"
#include "fcp/planner/tree.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::planner;
using namespace fcp::planner::model;

std::vector<std::uint64_t> train(std::uint64_t lo, std::uint64_t hi, std::size_t every = 1)
{
    std::vector<std::uint64_t> out;
    const std::vector<std::uint64_t> all = prereg::lengths_in(lo, hi, prereg::split::train);
    for (std::size_t i = 0; i < all.size(); i += every) {
        prereg::require_non_test(all[i]);
        out.push_back(all[i]);
    }
    return out;
}

// A θ with about 15% of its coefficients 0 and the rest spread over e^-2 to e^2.
theta random_theta(std::uint64_t seed)
{
    std::mt19937_64 rng(seed);
    std::uniform_real_distribution<double> u(0.0, 1.0);
    theta t{};
    for (double &v : t) {
        v = u(rng) < 0.15 ? 0.0 : std::exp(4 * u(rng) - 2);
    }
    return t;
}

bool has_cmul(const shape_list &s)
{
    return std::any_of(s.begin(), s.end(),
                       [](const op_shape &x) { return x.op.opcode == format::kOpCmul; });
}

// A DFT op with its twiddles applied after it: a DIF pass's codelet.
bool has_tw_out(const shape_list &s)
{
    return std::any_of(s.begin(), s.end(), [](const op_shape &x) {
        return x.op.opcode == format::kOpDft && (x.op.op_flags & format::kDftTwOut) != 0;
    });
}

// A timer whose time for a piece or a root tree is B2's prediction of its ops under q. refuse, when
// set, takes a piece's or a root plan's ops and says it has no time.
class theta_timer final : public piece_timer {
  public:
    explicit theta_timer(const fixed_theta &q) : q_(q) {}

    std::optional<cost_t> piece(const piece_ref &p, const shape_list &s) override
    {
        ++piece_calls;
        kinds.insert(p.kind);
        keys.push_back(shapes_key(s));
        if (refuse && refuse(s)) {
            ++refused;
            return std::nullopt;
        }
        return cost(q_, features_of(s, feature_params{}));
    }

    std::optional<cost_t> whole(const tree &t, bool inverse, bool in_place) override
    {
        ++whole_calls;
        trees.push_back(to_text(t));
        shape_list s;
        try {
            s = shapes_of(lower(t, inverse, in_place));
        } catch (const unlowerable &) {
            return std::nullopt;
        }
        if (refuse && refuse(s)) {
            ++refused;
            return std::nullopt;
        }
        return cost(q_, features_of(s, feature_params{})) + (extra ? extra(t) : 0);
    }

    std::function<bool(const shape_list &)> refuse;
    // What a whole tree's time adds to its prediction: times that are not a sum of pieces.
    std::function<cost_t(const tree &)> extra;
    std::size_t piece_calls = 0;
    std::size_t whole_calls = 0;
    std::size_t refused = 0;
    std::set<piece_kind> kinds;
    std::vector<std::string> keys;
    std::vector<std::string> trees;

  private:
    fixed_theta q_;
};

// Whether every convolution in t takes one of B3m's lengths.
bool b3m_lengths_only(const tree &t)
{
    if (t.kind == candidate::rader_padded || t.kind == candidate::bluestein) {
        const std::vector<std::uint64_t> ms = b3m_lengths(t.kind, t.n);
        if (std::find(ms.begin(), ms.end(), t.m) == ms.end()) {
            return false;
        }
    }
    return std::all_of(t.children.begin(), t.children.end(), b3m_lengths_only);
}

bool offers_more_than_b3m(const tree &t)
{
    if (t.kind == candidate::rader_padded || t.kind == candidate::bluestein) {
        if (b3m_lengths(t.kind, t.n).size() < convolution_lengths(t.kind, t.n).size()) {
            return true;
        }
    }
    return std::any_of(t.children.begin(), t.children.end(), offers_more_than_b3m);
}

tree without_depths(tree t)
{
    t.kernel_depth.reset();
    for (tree &c : t.children) {
        c = without_depths(std::move(c));
    }
    return t;
}

std::vector<std::uint8_t> bytes_of(const tree &t, bool inverse, bool in_place)
{
    return format::serialize(lower(with_kernel_depths(t), inverse, in_place));
}

// Lengths whose every plan can be listed: no prime factor above 7, so no padded convolution, and
// B3m's lengths are B2's. Their plans hold Rader's unpadded nodes, CMULs and both placements.
const std::vector<std::uint64_t> kSmall = {2, 3, 4, 5, 6, 10, 12, 16, 27, 64};

// Lengths with padded convolutions, too many plans to list (11 has about 3.7e15): 11, 19, 23 and
// some train lengths.
std::vector<std::uint64_t> padded_lengths()
{
    std::vector<std::uint64_t> out = {11, 19, 23};
    for (const std::uint64_t n : train(2, 20000)) {
        if (offers_padded(n)) {
            out.push_back(n);
        }
    }
    for (const std::uint64_t n : out) {
        prereg::require_non_test(n);
    }
    return out;
}

// The least of u's prediction under q over 60 plans drawn uniformly from n's plan space whose
// convolutions take B3m's lengths and that keep passes the filter, or none.
std::optional<cost_t> least_drawn(space::plan_space &ps, ref::SplitMix64 &g, std::uint64_t n,
                                  bool in_place, const fixed_theta &q,
                                  const std::function<bool(const shape_list &)> &keep,
                                  std::size_t &drawn)
{
    std::optional<cost_t> least;
    const space::natural c = ps.count(n, in_place);
    for (int j = 0; j < 60; ++j) {
        const tree u = ps.at(n, in_place, space::uniform_below(c, [&] { return g.next(); }));
        if (!b3m_lengths_only(u)) {
            continue;
        }
        shape_list s;
        try {
            s = shapes_of(lower(u, false, in_place));
        } catch (const unlowerable &) {
            continue;
        }
        if (!keep(s)) {
            continue;
        }
        const cost_t v = cost(q, features_of(s, feature_params{}));
        least = least ? std::min(*least, v) : v;
        ++drawn;
    }
    return least;
}

// ---- The convolution lengths ----------------------------------------------------------------

TEST(B3mLengths, FourSmallestAndTheSmallestPowerOfTwo)
{
    prereg::require_non_test(11);
    // 7-smooth M in [2*11 - 3, 32]: 20 21 24 25 27 28 30 32.
    EXPECT_EQ(b3m_lengths(candidate::rader_padded, 11),
              (std::vector<std::uint64_t>{20, 21, 24, 25, 32}));
    // in [2*11 - 1, 32]: 21 24 25 27 28 30 32.
    EXPECT_EQ(b3m_lengths(candidate::bluestein, 11),
              (std::vector<std::uint64_t>{21, 24, 25, 27, 32}));
    EXPECT_EQ(b3m_lengths(candidate::rader_unpadded, 11), (std::vector<std::uint64_t>{10}));
    // 7-smooth lengths offer none.
    EXPECT_TRUE(b3m_lengths(candidate::bluestein, 12).empty());
}

TEST(B3mLengths, AreASubsetWithTheRuleAtEveryTrainLength)
{
    std::size_t cut = 0;
    for (const std::uint64_t n : train(2, std::uint64_t{1} << 20)) {
        for (const candidate k :
             {candidate::rader_unpadded, candidate::rader_padded, candidate::bluestein}) {
            const std::vector<std::uint64_t> all = convolution_lengths(k, n);
            const std::vector<std::uint64_t> got = b3m_lengths(k, n);
            if (k == candidate::rader_unpadded || all.size() <= 4) {
                EXPECT_EQ(got, all) << n;
                continue;
            }
            ASSERT_GE(got.size(), 4u) << n;
            EXPECT_TRUE(std::equal(all.begin(), all.begin() + 4, got.begin())) << n;
            const auto pow2 = std::find_if(all.begin(), all.end(),
                                           [](std::uint64_t M) { return (M & (M - 1)) == 0; });
            ASSERT_NE(pow2, all.end()) << n; // the range ends at a power of two
            EXPECT_EQ(got.back(), *pow2) << n;
            EXPECT_EQ(got.size(), pow2 - all.begin() < 4 ? 4u : 5u) << n;
            EXPECT_TRUE(std::is_sorted(got.begin(), got.end())) << n;
            cut += all.size() - got.size();
        }
    }
    EXPECT_GT(cut, 1000u);
}

// ---- The DP over measured pieces --------------------------------------------------------------

// B3m's minimum, under a timer that times by θ, is the least prediction over every plan whose
// convolutions take B3m's lengths; its tree is one of them, and costs that much.
TEST(B3mDp, IsTheMinimumOverEveryPlanWithItsLengths)
{
    space::plan_space ps;
    for (const std::uint64_t n : kSmall) {
        prereg::require_non_test(n);
        for (const bool in_place : {false, true}) {
            const std::uint64_t count = ps.count(n, in_place).to_u64();
            ASSERT_LT(count, 200000u) << n;
            std::vector<std::optional<fvec>> phis;
            for (std::uint64_t r = 0; r < count; ++r) {
                const tree t = ps.at(n, in_place, space::natural(r));
                ASSERT_TRUE(b3m_lengths_only(t)) << to_text(t);
                try {
                    phis.emplace_back(
                        features_of(shapes_of(lower(t, false, in_place)), feature_params{}));
                } catch (const unlowerable &) {
                    phis.emplace_back();
                }
            }
            for (const std::uint64_t seed : {31u, 32u, 33u}) {
                const fixed_theta q = to_fixed(random_theta(seed));
                std::optional<cost_t> least;
                for (const auto &phi : phis) {
                    if (phi) {
                        const cost_t v = cost(q, *phi);
                        least = least ? std::min(*least, v) : v;
                    }
                }
                ASSERT_TRUE(least) << n;
                theta_timer timer(q);
                const b3m_result got = b3m(n, false, in_place, timer);
                ASSERT_TRUE(got.planned) << n << ": " << got.none;
                EXPECT_TRUE(got.time == *least) << "n = " << n << " in place " << in_place
                                                << " seed " << seed << ": " << to_text(got.chosen);
                EXPECT_TRUE(b3m_lengths_only(got.chosen)) << to_text(got.chosen);
                EXPECT_NO_THROW((void)ps.rank(without_depths(got.chosen), in_place))
                    << to_text(got.chosen);
                EXPECT_TRUE(cost(q, features_of(shapes_of(got.plan), feature_params{})) == got.time)
                    << to_text(got.chosen);
                EXPECT_TRUE(got.untimed.empty());
            }
        }
    }
}

// Where B3m's lengths cut B2's, no drawn plan with B3m's lengths costs less than B3m's minimum, and
// B3m's tree takes its lengths and is one of the plans.
TEST(B3mDp, NoDrawnPlanWithItsLengthsCostsLess)
{
    space::plan_space ps;
    ref::SplitMix64 g(0x42334D4452415731ULL);
    std::size_t drawn = 0;
    std::size_t lengths = 0;
    for (const std::uint64_t n : padded_lengths()) {
        const bool in_place = lengths++ % 2 == 1;
        const fixed_theta q = to_fixed(random_theta(n + 3));
        theta_timer timer(q);
        const b3m_result got = b3m(n, false, in_place, timer);
        ASSERT_TRUE(got.planned) << n << ": " << got.none;
        EXPECT_TRUE(b3m_lengths_only(got.chosen)) << to_text(got.chosen);
        EXPECT_NO_THROW((void)ps.rank(without_depths(got.chosen), in_place)) << to_text(got.chosen);
        const std::optional<cost_t> least =
            least_drawn(ps, g, n, in_place, q, [](const shape_list &) { return true; }, drawn);
        if (least) {
            EXPECT_TRUE(*least >= got.time) << n;
        }
    }
    EXPECT_GT(lengths, 20u);
    EXPECT_GT(drawn, 500u);
}

// A piece with no time leaves out every candidate it is a piece of. With every op list that holds a
// CMUL refused, B3m's minimum is the least over the plans with no CMUL, at small lengths where
// every plan can be listed. Where they are too many, with every list that holds a DIF codelet
// refused, no drawn plan without one costs less. Each refused list is listed once.
TEST(B3mDp, APieceWithNoTimeLeavesOutItsCandidates)
{
    space::plan_space ps;
    std::size_t listed = 0;
    for (const std::uint64_t n : kSmall) {
        prereg::require_non_test(n);
        for (const bool in_place : {false, true}) {
            const fixed_theta q = to_fixed(random_theta(41 + n));
            std::optional<cost_t> least;
            const std::uint64_t count = ps.count(n, in_place).to_u64();
            for (std::uint64_t r = 0; r < count; ++r) {
                const tree t = ps.at(n, in_place, space::natural(r));
                shape_list s;
                try {
                    s = shapes_of(lower(t, false, in_place));
                } catch (const unlowerable &) {
                    continue;
                }
                if (has_cmul(s)) {
                    continue;
                }
                const cost_t v = cost(q, features_of(s, feature_params{}));
                least = least ? std::min(*least, v) : v;
            }
            theta_timer timer(q);
            timer.refuse = has_cmul;
            const b3m_result got = b3m(n, false, in_place, timer);
            EXPECT_EQ(got.untimed.size(), timer.refused) << n; // each once
            listed += got.untimed.size();
            if (!least) {
                EXPECT_FALSE(got.planned) << n << ": " << to_text(got.chosen);
                continue;
            }
            ASSERT_TRUE(got.planned) << n << ": " << got.none;
            EXPECT_TRUE(got.time == *least) << n << ": " << to_text(got.chosen);
            EXPECT_FALSE(has_cmul(shapes_of(got.plan))) << to_text(got.chosen);
        }
    }
    EXPECT_GT(listed, 10u);
    ref::SplitMix64 g(0x42334D4E4F54494DULL);
    std::size_t drawn = 0;
    for (const std::uint64_t n : padded_lengths()) {
        const fixed_theta q = to_fixed(random_theta(n + 5));
        theta_timer timer(q);
        timer.refuse = has_tw_out;
        const b3m_result got = b3m(n, false, false, timer);
        EXPECT_EQ(got.untimed.size(), timer.refused) << n;
        const std::optional<cost_t> least = least_drawn(
            ps, g, n, false, q, [](const shape_list &s) { return !has_tw_out(s); }, drawn);
        if (got.planned) {
            EXPECT_FALSE(has_tw_out(shapes_of(got.plan))) << to_text(got.chosen);
            if (least) {
                EXPECT_TRUE(*least >= got.time) << n;
            }
        } else {
            EXPECT_FALSE(least) << n << ": a drawn plan has no DIF codelet, and B3m found none";
        }
    }
    EXPECT_GT(drawn, 20u);
}

TEST(B3mDp, NoPlanWhenNothingHasATime)
{
    for (const std::uint64_t n : {std::uint64_t{12}, std::uint64_t{19}}) {
        prereg::require_non_test(n);
        theta_timer timer(to_fixed(random_theta(5)));
        timer.refuse = [](const shape_list &) { return true; };
        const b3m_result got = b3m(n, false, false, timer);
        EXPECT_FALSE(got.planned);
        EXPECT_TRUE(got.time == kNoCost);
        EXPECT_FALSE(got.none.empty());
        EXPECT_FALSE(got.untimed.empty());
    }
}

// Each distinct list of op shapes is asked of the timer once, and each root tree once; nothing that
// only B2 costs is asked.
TEST(B3mDp, TimesEachPieceOnce)
{
    for (const std::uint64_t n : train(2, 3000, 9)) {
        for (const bool in_place : {false, true}) {
            theta_timer timer(to_fixed(random_theta(n)));
            const b3m_result got = b3m(n, false, in_place, timer);
            ASSERT_TRUE(got.planned) << n << ": " << got.none;
            EXPECT_EQ(timer.piece_calls, got.pieces) << n;
            EXPECT_EQ(std::set<std::string>(timer.keys.begin(), timer.keys.end()).size(),
                      timer.keys.size())
                << n;
            EXPECT_EQ(timer.whole_calls, got.wholes) << n;
            EXPECT_EQ(std::set<std::string>(timer.trees.begin(), timer.trees.end()).size(),
                      timer.trees.size())
                << n;
            EXPECT_EQ(timer.kinds.count(piece_kind::other), 0u) << n;
        }
    }
}

// Asked once per list, B3m is the DP itself: the same tree and minimum as the DP run with B2's
// costs and B3m's rules.
TEST(B3mDp, IsTheDpWithItsRules)
{
    for (const std::uint64_t n : train(2, 20000, 7)) {
        const theta t = random_theta(n + 7);
        const fixed_theta q = to_fixed(t);
        theta_costs costs(q, feature_params{});
        const dp_tree want = dp_minimum(n, false, costs, b3m_rules(false));
        theta_timer timer(q);
        const b3m_result got = b3m(n, false, false, timer);
        EXPECT_TRUE(got.time == want.cost) << n;
        EXPECT_EQ(to_text(without_depths(got.chosen)), to_text(want.chosen)) << n;
    }
}

// B3m searches B2's candidates with fewer convolution lengths: never below B2's minimum, and equal
// to it where no convolution has more lengths than B3m takes.
TEST(B3mDp, IsB2WhereItsLengthsAreB2s)
{
    std::size_t equal = 0;
    std::size_t above = 0;
    for (const std::uint64_t n : train(2, 6000)) {
        const fixed_theta q = to_fixed(random_theta(n + 11));
        const dp_tree b2t = b2_tree(n, q, false);
        theta_timer timer(q);
        const b3m_result got = b3m(n, false, false, timer);
        ASSERT_TRUE(got.planned) << n;
        EXPECT_TRUE(got.time >= b2t.cost) << n;
        if (!offers_more_than_b3m(b2t.chosen)) {
            EXPECT_TRUE(got.time == b2t.cost)
                << n << ": B2 " << to_text(b2t.chosen) << ", B3m " << to_text(got.chosen);
            ++equal;
        } else {
            ++above;
        }
    }
    EXPECT_GT(equal, 50u); // 79 of the 86 train lengths up to 6000
    EXPECT_GT(above, 3u);
}

// ---- The root -------------------------------------------------------------------------------

// When every candidate costs the same, the root's choice is the one with the smallest plan bytes:
// none of the trees it times whole, nor B2's choice, has smaller bytes, in either direction.
TEST(B3mRoot, TiesGoToTheSmallerPlanBytes)
{
    std::size_t differs = 0;
    std::size_t checked = 0;
    for (const std::uint64_t n : train(2, 3000, 5)) {
        for (const bool inverse : {false, true}) {
            for (const bool in_place : {false, true}) {
                theta_timer timer(fixed_theta{});
                const b3m_result got = b3m(n, inverse, in_place, timer);
                ASSERT_TRUE(got.planned) << n;
                ASSERT_TRUE(got.time == 0) << n;
                const std::vector<std::uint8_t> mine = bytes_of(got.chosen, inverse, in_place);
                for (const std::string &text : timer.trees) {
                    const tree u = from_text(text);
                    try {
                        EXPECT_LE(mine, bytes_of(u, inverse, in_place)) << n << ": " << text;
                    } catch (const unlowerable &) {
                    }
                    ++checked;
                }
                const dp_tree b2t = b2_tree(n, fixed_theta{}, in_place);
                try {
                    const std::vector<std::uint8_t> theirs =
                        bytes_of(b2t.chosen, inverse, in_place);
                    EXPECT_LE(mine, theirs) << n;
                    differs += mine != theirs ? 1 : 0;
                } catch (const unlowerable &) {
                }
            }
        }
    }
    EXPECT_GT(checked, 50u);
    EXPECT_GT(differs, 10u);
}

TEST(B3mDp, RefusesLengthsOutsideItsDomain)
{
    theta_timer timer(fixed_theta{});
    EXPECT_THROW((void)b3m(0, false, false, timer), std::invalid_argument);
    EXPECT_THROW((void)b3m((std::uint64_t{1} << 20) + 1, false, false, timer),
                 std::invalid_argument);
}

// ---- B4 -------------------------------------------------------------------------------------

// A time a whole tree adds, the same for the same tree, K recorded or not, and spread over
// [0, 2^20).
cost_t scatter(const tree &t)
{
    return std::hash<std::string>{}(to_text(without_depths(t))) & 0xFFFFF;
}

// The non-test lengths up to 64 with at most 5,000 plans in a placement.
std::vector<std::pair<std::uint64_t, bool>> few_plans()
{
    space::plan_space ps;
    std::vector<std::pair<std::uint64_t, bool>> out;
    for (std::uint64_t n = 1; n <= 64; ++n) {
        if (prereg::is_test_length(n)) {
            continue;
        }
        for (const bool in_place : {false, true}) {
            if (ps.count(n, in_place) <= space::natural(kB4EveryPlan)) {
                out.emplace_back(n, in_place);
            }
        }
    }
    return out;
}

// With at most 5,000 plans, B4 times every plan whole, and its order is theirs by time and bytes.
TEST(B4, TimesEveryPlanWhereThereAreFew)
{
    space::plan_space ps;
    const auto few = few_plans();
    ASSERT_GE(few.size(), 10u);
    for (const auto &[n, in_place] : few) {
        prereg::require_non_test(n);
        theta_timer timer(to_fixed(random_theta(n + 17)));
        timer.extra = scatter;
        const b4_result got = b4(n, false, in_place, timer);
        EXPECT_TRUE(got.every_plan) << n;
        const std::uint64_t count = ps.count(n, in_place).to_u64();
        EXPECT_EQ(got.plans, std::to_string(count));
        EXPECT_EQ(got.ranked.size() + got.no_plan, count) << n;
        EXPECT_EQ(got.pieces, 0u) << n;
        EXPECT_EQ(got.wholes, got.ranked.size()) << n;
        EXPECT_EQ(timer.whole_calls, got.wholes) << n;
        ASSERT_FALSE(got.ranked.empty()) << n;
        std::optional<cost_t> least;
        for (std::uint64_t r = 0; r < count; ++r) {
            const tree t = ps.at(n, in_place, space::natural(r));
            try {
                const cost_t v =
                    cost(to_fixed(random_theta(n + 17)),
                         features_of(shapes_of(lower(t, false, in_place)), feature_params{})) +
                    scatter(t);
                least = least ? std::min(*least, v) : v;
            } catch (const unlowerable &) {
            }
        }
        EXPECT_TRUE(got.ranked.front().time == *least) << n;
        for (std::size_t i = 1; i < got.ranked.size(); ++i) {
            const b4_plan &a = got.ranked[i - 1];
            const b4_plan &b = got.ranked[i];
            EXPECT_TRUE(a.time < b.time ||
                        (a.time == b.time &&
                         bytes_of(a.chosen, false, in_place) < bytes_of(b.chosen, false, in_place)))
                << n << ": " << to_text(a.chosen) << " then " << to_text(b.chosen);
        }
    }
}

// The lengths up to 20 000 where B4 times top-level choices.
std::vector<std::uint64_t> many_plans(std::size_t every)
{
    space::plan_space ps;
    std::vector<std::uint64_t> out;
    for (const std::uint64_t n : train(2, 20000, every)) {
        if (ps.count(n, false) > space::natural(kB4EveryPlan)) {
            out.push_back(n);
        }
    }
    return out;
}

// Among plans of one time the smaller plan bytes come first, in either mode and direction, and each
// timed tree is ranked once. Here a time is one of 4, so runs of equal times are long.
TEST(B4, ATieGoesToTheSmallerPlanBytes)
{
    std::vector<std::pair<std::uint64_t, bool>> at = few_plans();
    for (const std::uint64_t n : many_plans(8)) {
        at.emplace_back(n, at.size() % 2 == 1);
    }
    std::size_t ties = 0;
    for (const auto &[n, in_place] : at) {
        for (const bool inverse : {false, true}) {
            theta_timer timer(fixed_theta{});
            timer.extra = [](const tree &t) { return scatter(t) % 4; };
            const b4_result got = b4(n, inverse, in_place, timer);
            ASSERT_FALSE(got.ranked.empty()) << n;
            std::vector<std::uint8_t> before;
            std::set<std::string> texts;
            for (std::size_t i = 0; i < got.ranked.size(); ++i) {
                const b4_plan &p = got.ranked[i];
                EXPECT_TRUE(texts.insert(to_text(p.chosen)).second) << to_text(p.chosen);
                EXPECT_TRUE(p.key == key_of(p.chosen)) << to_text(p.chosen);
                EXPECT_TRUE(p.time == scatter(p.chosen) % 4) << to_text(p.chosen);
                std::vector<std::uint8_t> bytes = bytes_of(p.chosen, inverse, in_place);
                if (i > 0 && got.ranked[i - 1].time == p.time) {
                    EXPECT_LT(before, bytes) << n << ": " << to_text(p.chosen);
                    ++ties;
                } else if (i > 0) {
                    EXPECT_TRUE(got.ranked[i - 1].time < p.time) << n;
                }
                before = std::move(bytes);
            }
        }
    }
    EXPECT_GT(ties, 1000u);
}

// Where a whole tree's time is the sum of its pieces', B4's best is B3m's: B3m's tree is the best
// of its own top-level choice, and every other choice costs no less.
TEST(B4, IsB3mWhereTimesAdd)
{
    std::size_t lengths = 0;
    for (const std::uint64_t n : many_plans(3)) {
        for (const bool in_place : {false, true}) {
            const fixed_theta q = to_fixed(random_theta(n + 23));
            theta_timer t3(q);
            const b3m_result want = b3m(n, false, in_place, t3);
            theta_timer t4(q);
            const b4_result got = b4(n, false, in_place, t4);
            EXPECT_FALSE(got.every_plan) << n;
            ASSERT_TRUE(want.planned) << n;
            ASSERT_FALSE(got.ranked.empty()) << n;
            EXPECT_TRUE(got.ranked.front().time == want.time) << n;
            EXPECT_TRUE(std::any_of(got.ranked.begin(), got.ranked.end(), [&](const b4_plan &p) {
                return p.key == key_of(want.chosen);
            })) << n;
            // B4 times B3m's pieces and no more, each once.
            EXPECT_EQ(got.pieces, want.pieces) << n;
            EXPECT_EQ(t4.piece_calls, got.pieces) << n;
            EXPECT_EQ(t4.whole_calls, got.wholes) << n;
            ++lengths;
        }
    }
    EXPECT_GT(lengths, 40u);
}

std::size_t ordered_set_partitions(std::size_t k)
{
    // Fubini numbers: a(k) = sum over j of C(k, j) a(k - j).
    std::vector<std::size_t> a(k + 1, 0);
    a[0] = 1;
    for (std::size_t m = 1; m <= k; ++m) {
        std::size_t c = 1; // C(m, j)
        for (std::size_t j = 1; j <= m; ++j) {
            c = c * (m - j + 1) / j;
            a[m] += c * a[m - j];
        }
    }
    return a[k];
}

std::size_t distinct_primes(std::uint64_t n)
{
    std::size_t k = 0;
    for (std::uint64_t p = 2; p * p <= n; ++p) {
        if (n % p == 0) {
            ++k;
            while (n % p == 0) {
                n /= p;
            }
        }
    }
    return k + (n > 1 ? 1 : 0);
}

// B4's top-level choices are one per key: a split per order and first radix, M1's trees with it; a
// Good-Thomas node per ordered list of coprime factors; a convolution per kind and M of B3m's.
TEST(B4, ChoicesAreOnePerKey)
{
    for (const std::uint64_t n : many_plans(2)) {
        theta_costs costs(to_fixed(random_theta(n + 29)), feature_params{});
        const std::vector<root_choice> got = dp_root_choices(n, false, costs, b3m_rules(false));
        std::set<root_key> keys;
        std::size_t splits = 0;
        std::size_t gts = 0;
        std::size_t convs = 0;
        for (const root_choice &c : got) {
            EXPECT_TRUE(keys.insert(c.key).second) << n;
            EXPECT_TRUE(key_of(c.chosen) == c.key) << n << ": " << to_text(c.chosen);
            EXPECT_NE(c.cost, kNoCost) << n;
            splits += c.key.kind == candidate::cooley_tukey ? 1 : 0;
            gts += c.key.kind == candidate::good_thomas ? 1 : 0;
            convs += c.key.kind == candidate::rader_unpadded ||
                             c.key.kind == candidate::rader_padded ||
                             c.key.kind == candidate::bluestein
                         ? 1
                         : 0;
        }
        EXPECT_LE(splits, 2 * (proper_divisors(n).size()));
        EXPECT_EQ(splits > 0, proper_divisors(n).size() > 0) << n; // none at a prime
        EXPECT_EQ(gts, ordered_set_partitions(distinct_primes(n)) - 1) << n;
        std::size_t lengths = 0;
        for (const candidate k :
             {candidate::rader_unpadded, candidate::rader_padded, candidate::bluestein}) {
            lengths += b3m_lengths(k, n).size();
        }
        EXPECT_LE(convs, lengths) << n;
    }
}

// No plan drawn from the plan space with B3m's lengths beats B4's choice of the same key, where
// times add; and every drawn plan's key is one of B4's.
TEST(B4, NoDrawnPlanBeatsItsChoice)
{
    space::plan_space ps;
    ref::SplitMix64 g(0x4234445241574E31ULL);
    std::size_t drawn = 0;
    std::size_t lengths = 0;
    for (const std::uint64_t n : many_plans(4)) {
        const bool in_place = lengths++ % 2 == 1;
        const fixed_theta q = to_fixed(random_theta(n + 31));
        theta_timer timer(q);
        const b4_result got = b4(n, false, in_place, timer);
        std::map<root_key, cost_t> best;
        for (const b4_plan &p : got.ranked) {
            best.emplace(p.key, p.time);
        }
        const space::natural c = ps.count(n, in_place);
        for (int j = 0; j < 40; ++j) {
            const tree u = ps.at(n, in_place, space::uniform_below(c, [&] { return g.next(); }));
            if (!b3m_lengths_only(u)) {
                continue;
            }
            cost_t v = 0;
            try {
                v = cost(q, features_of(shapes_of(lower(u, false, in_place)), feature_params{}));
            } catch (const unlowerable &) {
                continue;
            }
            const auto it = best.find(key_of(u));
            if (it == best.end()) {
                EXPECT_GT(got.no_plan, 0u) << n << ": no choice for " << to_text(u);
                continue;
            }
            EXPECT_TRUE(it->second <= v) << n << ": " << to_text(u);
            ++drawn;
        }
    }
    EXPECT_GT(lengths, 20u);
    EXPECT_GT(drawn, 300u);
}

// A choice's time is its tree's whole: where wholes are not sums, B4 ranks them by the whole.
TEST(B4, RanksChoicesByTheirWholeTimes)
{
    for (const std::uint64_t n : many_plans(6)) {
        const fixed_theta q = to_fixed(random_theta(n + 37));
        theta_timer timer(q);
        timer.extra = scatter;
        const b4_result got = b4(n, true, false, timer);
        ASSERT_FALSE(got.ranked.empty()) << n;
        for (std::size_t i = 0; i < got.ranked.size(); ++i) {
            const b4_plan &p = got.ranked[i];
            const shape_list s = shapes_of(lower(p.chosen, true, false));
            EXPECT_TRUE(p.time == cost(q, features_of(s, feature_params{})) + scatter(p.chosen))
                << n << ": " << to_text(p.chosen);
            if (i > 0) {
                EXPECT_TRUE(got.ranked[i - 1].time <= p.time) << n;
            }
        }
    }
}

// A whole plan or piece with no time is left out and listed once.
TEST(B4, APlanWithNoTimeIsLeftOut)
{
    for (const auto &[n, in_place] : few_plans()) {
        theta_timer timer(to_fixed(random_theta(n + 41)));
        timer.refuse = has_cmul;
        const b4_result got = b4(n, false, in_place, timer);
        EXPECT_EQ(got.untimed.size(), timer.refused) << n;
        for (const b4_plan &p : got.ranked) {
            EXPECT_FALSE(has_cmul(shapes_of(lower(p.chosen, false, in_place))))
                << to_text(p.chosen);
        }
    }
    for (const std::uint64_t n : many_plans(8)) {
        theta_timer timer(to_fixed(random_theta(n + 43)));
        timer.refuse = [](const shape_list &) { return true; };
        const b4_result got = b4(n, false, false, timer);
        EXPECT_TRUE(got.ranked.empty()) << n;
        EXPECT_FALSE(got.untimed.empty()) << n;
    }
    theta_timer timer(fixed_theta{});
    EXPECT_THROW((void)b4(0, false, false, timer), std::invalid_argument);
}

} // namespace
