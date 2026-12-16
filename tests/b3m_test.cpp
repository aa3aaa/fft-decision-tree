// B3m's DP (docs/planners/b3m.md): B2's DP with its costs measured, here by a stand-in timer whose
// "times" are B2's predictions under a θ. Under that timer B3m's minimum is an exact oracle: the
// least prediction over every plan of the plan space whose convolutions take B3m's lengths. Nothing
// is timed.
//
// docs/prereg.md section 2: no planner of M4 runs on a test length before step 1. Every length
// here is a train length or unlisted, and each passes require_non_test before anything plans it.
#include "b2.hpp"
#include "b3m.hpp"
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
        return cost(q_, features_of(s, feature_params{}));
    }

    std::function<bool(const shape_list &)> refuse;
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

} // namespace
