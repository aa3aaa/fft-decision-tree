// The bend-point rule (bench/bends.hpp, docs/fit.md section 2) on made-up cases.tsv files: rows
// written with fcp_micro's own case_row::format(), the bw.copy times from a made-up curve of the
// cost per element against the footprint. Nothing is timed; the plans are Stage A's, whose
// lengths are train or unlisted lengths.
#include "bends.hpp"

#include "features.hpp"
#include "micro.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::bench::bends {
namespace {

namespace pm = planner::model;

constexpr std::uint64_t KiB = 1024;
constexpr std::uint64_t MiB = 1024 * KiB;

const length_table &table()
{
    return length_table::builtin();
}

std::uint64_t footprint(const micro::case_spec &c)
{
    return pm::footprint_of(pm::shapes_of(micro::plan_of(c)).at(0));
}

// The bw.copy cases' footprints, ascending.
std::vector<std::uint64_t> copy_footprints()
{
    std::vector<std::uint64_t> F;
    for (const micro::case_spec &c : micro::grid(table())) {
        if (c.suite == "bw.copy") {
            F.push_back(footprint(c));
        }
    }
    std::sort(F.begin(), F.end());
    return F;
}

std::uint64_t isqrt(std::uint64_t x)
{
    auto r = static_cast<std::uint64_t>(std::sqrt(static_cast<double>(x)));
    while (r * r > x) {
        --r;
    }
    while ((r + 1) * (r + 1) <= x) {
        ++r;
    }
    return r;
}

// docs/planners/b2.md's constants, which the rule falls back to whatever feature_params' defaults
// are.
pm::feature_params b2()
{
    pm::feature_params p;
    p.l2_bytes = kB2T1;
    p.dram_bytes = kB2T2;
    return p;
}

// The value the rule gives a step between the footprints at or below x and those above it.
std::uint64_t value_at(std::uint64_t x)
{
    const std::vector<std::uint64_t> F = copy_footprints();
    const auto above = std::upper_bound(F.begin(), F.end(), x);
    return isqrt(*(above - 1) * *above);
}

// The time of a bw.copy case of n elements and footprint F, in ns per call.
using curve = std::function<double(std::uint64_t n, std::uint64_t F)>;

// A three-level machine: 40 ns a call, then a cost per element that rises at each level.
curve levels(std::uint64_t t1, double rise1, std::uint64_t t2, double rise2)
{
    return [=](std::uint64_t n, std::uint64_t F) {
        double per = 0.05;
        per *= F > t1 ? 1 + rise1 : 1;
        per *= F > t2 ? 1 + rise2 : 1;
        return 40 + per * static_cast<double>(n);
    };
}

// A cases.tsv text for the grid: each bw.copy case timed with T from c, every other case 100 ns,
// except those in `missing` (missing).
// The bw.copy cases' timing groups, in the order of copy_footprints.
std::vector<int> copy_groups()
{
    std::vector<std::pair<std::uint64_t, int>> fg;
    for (const micro::case_spec &c : micro::grid(table())) {
        if (c.suite == "bw.copy") {
            fg.emplace_back(footprint(c), c.group);
        }
    }
    std::sort(fg.begin(), fg.end());
    std::vector<int> g;
    for (const auto &[f, group] : fg) {
        g.push_back(group);
    }
    return g;
}

// Whether the break after the a-th footprint of a complete run lies between two timing groups,
// where the groups' scales take up any step.
bool between_groups(std::size_t a)
{
    const std::vector<int> g = copy_groups();
    return g[a] != g[a + 1];
}

std::string cases_text(const curve &c, const std::set<std::string> &missing = {})
{
    std::string s = micro::case_row::header() + "\n";
    for (const micro::case_spec &k : micro::grid(table())) {
        micro::case_row r;
        r.spec = k;
        r.timed = true;
        r.m = 1;
        r.missing = missing.count(k.id) != 0;
        if (!r.missing) {
            r.T = k.suite == "bw.copy" ? c(k.n, footprint(k)) : 100;
            r.T_unit = r.T / static_cast<double>(k.units);
        }
        s += r.format() + "\n";
    }
    return s;
}

bend_result bends_of(const std::string &text)
{
    std::istringstream in(text);
    return bend_points(table(), prior::parse_cases(in));
}

// The ids of the bw.copy cases whose footprint satisfies keep.
std::set<std::string> copy_ids(const std::function<bool(std::uint64_t)> &keep)
{
    std::set<std::string> ids;
    for (const micro::case_spec &c : micro::grid(table())) {
        if (c.suite == "bw.copy" && keep(footprint(c))) {
            ids.insert(c.id);
        }
    }
    return ids;
}

TEST(BendPoints, FootprintsAreTheFeaturesBytes)
{
    // The memory features compare these with T1 and T2: IN and OUT of a COPY, OUT of a ZERO, and
    // the table of a CMUL too. ADDB's AUX is IN's element 0 at stride 0.
    std::map<std::string, std::uint64_t> per = {
        {"bw.copy", 32}, {"bw.zero", 16}, {"bw.cmul", 48}, {"bw.addb", 32}};
    std::size_t seen = 0;
    for (const micro::case_spec &c : micro::grid(table())) {
        if (per.count(c.suite) == 0) {
            continue;
        }
        ++seen;
        const std::vector<pm::op_shape> shapes = pm::shapes_of(micro::plan_of(c));
        ASSERT_EQ(shapes.size(), 1u) << c.id;
        const std::uint64_t F = pm::footprint_of(shapes[0]);
        const std::uint64_t extra = c.suite == "bw.addb" ? 16 : 0;
        EXPECT_EQ(F, per[c.suite] * c.n + extra) << c.id;
        // and the features agree: bytes.l2 is charged exactly above the footprint.
        std::size_t l2 = 0;
        while (pm::features()[l2].name != "bytes.l2") {
            ++l2;
        }
        EXPECT_GT(pm::features_of(shapes, pm::feature_params{F - 1})[l2], 0u);
        EXPECT_EQ(pm::features_of(shapes, pm::feature_params{F})[l2], 0u);
    }
    EXPECT_EQ(seen, 154u);
    EXPECT_EQ(copy_footprints().size(), 61u);
}

TEST(BendPoints, FindsBothLevelsOfAThreeLevelCurve)
{
    const bend_result r = bends_of(cases_text(levels(128 * KiB, 0.8, 16 * MiB, 1.5)));
    EXPECT_EQ(r.cases, 61u);
    EXPECT_EQ(r.used, 61u);
    ASSERT_TRUE(r.fitted);
    EXPECT_EQ(r.bytes_per_element, 32u);
    EXPECT_TRUE(r.t1_from_rule);
    EXPECT_TRUE(r.t2_from_rule);
    EXPECT_EQ(r.params.l2_bytes, value_at(128 * KiB));
    EXPECT_EQ(r.params.dram_bytes, value_at(16 * MiB));
    EXPECT_LT(r.rms_relative, 1e-9);
    EXPECT_NEAR(r.lower.step, 0.8, 1e-6);
    EXPECT_NEAR(r.upper.step, 1.5, 1e-6);
    EXPECT_NEAR(r.theta_op, 40, 1e-6);
    EXPECT_NEAR(r.theta_move, 0.05, 1e-9);
    // H, S_conf and S_page are not the rule's.
    const pm::feature_params b2{};
    EXPECT_EQ(r.params.far_elems, b2.far_elems);
    EXPECT_EQ(r.params.conflict_stride, b2.conflict_stride);
    EXPECT_EQ(r.params.page_stride, b2.page_stride);
}

TEST(BendPoints, AFlatCurveKeepsB2sValues)
{
    const bend_result r = bends_of(cases_text(levels(0, 0, 0, 0)));
    ASSERT_TRUE(r.fitted);
    EXPECT_FALSE(r.lower.clear);
    EXPECT_FALSE(r.upper.clear);
    EXPECT_FALSE(r.t1_from_rule);
    EXPECT_FALSE(r.t2_from_rule);
    EXPECT_EQ(r.params, b2());
}

TEST(BendPoints, StepsBelowTenPercentAreNotBends)
{
    const bend_result r = bends_of(cases_text(levels(128 * KiB, 0.08, 16 * MiB, 0.08)));
    EXPECT_FALSE(r.lower.clear);
    EXPECT_FALSE(r.upper.clear);
    EXPECT_EQ(r.params, b2());
    const bend_result s = bends_of(cases_text(levels(128 * KiB, 0.12, 16 * MiB, 0.12)));
    EXPECT_EQ(s.params.l2_bytes, value_at(128 * KiB));
    EXPECT_EQ(s.params.dram_bytes, value_at(16 * MiB));
}

TEST(BendPoints, EachLevelIsFoundOnlyInItsWindow)
{
    // A lone step at an L1 edge is T1, and T2 keeps 8 MiB.
    const bend_result low = bends_of(cases_text(levels(128 * KiB, 0.8, 0, 0)));
    EXPECT_TRUE(low.t1_from_rule);
    EXPECT_FALSE(low.t2_from_rule);
    EXPECT_EQ(low.params.l2_bytes, value_at(128 * KiB));
    EXPECT_EQ(low.params.dram_bytes, kB2T2);
    // A lone step at an L2 edge is T2, and T1 keeps 64 KiB.
    const bend_result high = bends_of(cases_text(levels(16 * MiB, 1.5, 0, 0)));
    EXPECT_FALSE(high.t1_from_rule);
    EXPECT_TRUE(high.t2_from_rule);
    EXPECT_EQ(high.params.l2_bytes, kB2T1);
    EXPECT_EQ(high.params.dram_bytes, value_at(16 * MiB));
    // A step at a break of a window is found exactly where it is, but at a break between two
    // timing groups, where the groups' scales take it up. One outside both windows is not a level
    // of the model: the fit may put a break of a window at it, but a level is always in its
    // window.
    const std::vector<std::uint64_t> F = copy_footprints();
    std::size_t exact = 0;
    for (std::size_t a = 0; a + 1 < F.size(); ++a) {
        const std::uint64_t v = isqrt(F[a] * F[a + 1]);
        const bool t1 = v >= kT1Least && v <= kT1Most;
        const bool t2 = v >= kT2Least && v <= kT2Most;
        const bend_result r = bends_of(cases_text(levels(F[a], 0.8, 0, 0)));
        if ((t1 || t2) && !between_groups(a)) {
            ++exact;
            EXPECT_EQ(t1 ? r.params.l2_bytes : r.params.dram_bytes, v) << F[a];
            EXPECT_EQ(t1 ? r.params.dram_bytes : r.params.l2_bytes, t1 ? kB2T2 : kB2T1) << F[a];
        }
        EXPECT_TRUE(r.params.l2_bytes == kB2T1 ||
                    (r.params.l2_bytes >= kT1Least && r.params.l2_bytes <= kT1Most))
            << F[a];
        EXPECT_TRUE(r.params.dram_bytes == kB2T2 ||
                    (r.params.dram_bytes >= kT2Least && r.params.dram_bytes <= kT2Most))
            << F[a];
    }
    // 6 breaks in T1's window, and 16 in T2's, one of them between groups.
    EXPECT_EQ(exact, 6u + 15u);
}

TEST(BendPoints, AGroupTimedApartIsPutBackOnScale)
{
    // Each timing group in turn 20% or 10% slower or faster than the others: its scale takes it
    // up, so a flat curve has no level and real levels are found exactly, with ±3% of noise too.
    const std::vector<int> g = copy_groups();
    const std::vector<std::uint64_t> F = copy_footprints();
    const auto group_of = [&](std::uint64_t f) {
        return g[static_cast<std::size_t>(std::lower_bound(F.begin(), F.end(), f) - F.begin())];
    };
    std::vector<int> groups = g;
    groups.erase(std::unique(groups.begin(), groups.end()), groups.end());
    ASSERT_EQ(groups.size(), 3u);
    for (const int which : groups) {
        for (const double x : {0.8, 0.9, 1.1, 1.2}) {
            std::uint64_t state = 0x4643504E4F495345; // 'FCPNOISE'
            const auto noise = [&] {
                std::uint64_t z = (state += 0x9E3779B97F4A7C15);
                z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9;
                z = (z ^ (z >> 27)) * 0x94D049BB133111EB;
                z ^= z >> 31;
                return 0.97 + 0.06 * static_cast<double>(z >> 11) / 9007199254740992.0;
            };
            const auto apart = [&](const curve &c, bool noisy) {
                return [&, c, noisy](std::uint64_t n, std::uint64_t f) {
                    return c(n, f) * (group_of(f) == which ? x : 1.0) * (noisy ? noise() : 1.0);
                };
            };
            for (const bool noisy : {false, true}) {
                const bend_result flat = bends_of(cases_text(apart(levels(0, 0, 0, 0), noisy)));
                EXPECT_EQ(flat.params, b2()) << which << " x" << x << " " << noisy;
                const bend_result r =
                    bends_of(cases_text(apart(levels(128 * KiB, 0.15, 16 * MiB, 0.4), noisy)));
                EXPECT_EQ(r.params.l2_bytes, value_at(128 * KiB)) << which << " x" << x << noisy;
                EXPECT_EQ(r.params.dram_bytes, value_at(16 * MiB)) << which << " x" << x << noisy;
            }
        }
    }
}

TEST(BendPoints, AGroupsScaleStaysWithinItsBounds)
{
    // The middle group 25% slower or 20% faster: its scale, 0.8 or 1.25, puts it back and both
    // levels are exact. 40% either way: the scale stops at its bound, the report says so, and
    // each level is exact or keeps b2.md's value.
    const std::vector<std::uint64_t> F = copy_footprints();
    const std::vector<int> g = copy_groups();
    const curve c = levels(128 * KiB, 0.8, 16 * MiB, 1.5);
    for (const double x : {0.8, 1.25, 1 / 1.4, 1.4}) {
        const bend_result r = bends_of(cases_text([&](std::uint64_t n, std::uint64_t f) {
            const auto i = std::lower_bound(F.begin(), F.end(), f) - F.begin();
            return c(n, f) * (g[static_cast<std::size_t>(i)] == g[30] ? x : 1.0);
        }));
        ASSERT_EQ(r.group_scale.size(), 3u);
        EXPECT_EQ(r.group_scale[0], 1.0);
        const bool within = x == 0.8 || x == 1.25;
        EXPECT_EQ(r.scale_at_bound, !within) << x;
        EXPECT_EQ(report(r).find("\tat a bound\n") != std::string::npos, !within) << x;
        if (within) {
            EXPECT_NEAR(r.group_scale[1], 1 / x, 1e-6) << x;
            EXPECT_NEAR(r.group_scale[2], 1.0, 1e-6) << x;
            EXPECT_EQ(r.params.l2_bytes, value_at(128 * KiB)) << x;
            EXPECT_EQ(r.params.dram_bytes, value_at(16 * MiB)) << x;
        } else {
            // The rest of the offset is shared out, the last group's scale within its bounds too.
            EXPECT_EQ(r.group_scale[1], x > 1 ? 1 / kScaleMost : kScaleMost) << x;
            EXPECT_GE(r.group_scale[2] * kScaleMost, 1.0) << x;
            EXPECT_LE(r.group_scale[2], kScaleMost) << x;
            EXPECT_TRUE(r.params.l2_bytes == value_at(128 * KiB) || r.params.l2_bytes == kB2T1);
            EXPECT_TRUE(r.params.dram_bytes == value_at(16 * MiB) || r.params.dram_bytes == kB2T2);
        }
    }
}

TEST(BendPoints, AMissingCaseBesideAnEdgeKeepsIt)
{
    // Any one of the 4 cases on either side of the L1 or the L2 edge missing: the level is found
    // with every case left on its side.
    const std::vector<std::uint64_t> F = copy_footprints();
    for (const std::uint64_t edge : {128 * KiB, 16 * MiB}) {
        const auto at =
            static_cast<std::size_t>(std::upper_bound(F.begin(), F.end(), edge) - F.begin());
        for (std::size_t k = at - 4; k < at + 4; ++k) {
            for (const double up : {0.15, 0.8}) {
                const bend_result r =
                    bends_of(cases_text(levels(128 * KiB, up, 16 * MiB, 0.4),
                                        copy_ids([&](std::uint64_t f) { return f == F[k]; })));
                const std::uint64_t level =
                    edge == 128 * KiB ? r.params.l2_bytes : r.params.dram_bytes;
                const std::uint64_t below = F[k == at - 1 ? at - 2 : at - 1];
                const std::uint64_t above = F[k == at ? at + 1 : at];
                EXPECT_GE(level, below) << edge << " " << F[k] << " +" << up;
                EXPECT_LT(level, above) << edge << " " << F[k] << " +" << up;
            }
        }
    }
}

TEST(BendPoints, TheRiseIsAMedianOfNearCases)
{
    const curve c = levels(128 * KiB, 0.15, 16 * MiB, 0.4);
    // The third case above the L1 edge 10% faster: the median of the 3 above is still the planted
    // rise, 15%, where their mean would be 11%.
    const bend_result one = bends_of(cases_text(
        [&](std::uint64_t n, std::uint64_t F) { return c(n, F) * (F == 185376 ? 0.9 : 1.0); }));
    EXPECT_EQ(one.params.l2_bytes, value_at(128 * KiB));
    EXPECT_NEAR(one.lower.rise, 0.15, 0.005);
    // The second case below it 10% slower: the median of the 3 below is still the others', where
    // a mean of the nearest 2 would leave a rise of 9.5%, under 10%.
    const bend_result two = bends_of(cases_text(
        [&](std::uint64_t n, std::uint64_t F) { return c(n, F) * (F == 92672 ? 1.1 : 1.0); }));
    EXPECT_EQ(two.params.l2_bytes, value_at(128 * KiB));
    EXPECT_NEAR(two.lower.rise, 0.15, 0.01);
    // The cases from 150 KiB to 440 KiB missing: the third case above the L1 edge is beyond two
    // octaves of it, so the cases cannot judge it and T1 keeps 64 KiB.
    const bend_result far = bends_of(
        cases_text(c, copy_ids([](std::uint64_t f) { return f > 150 * KiB && f < 450 * KiB; })));
    EXPECT_TRUE(far.lower.present);
    EXPECT_EQ(far.lower.value, value_at(128 * KiB));
    EXPECT_EQ(far.lower.rise, 0.0);
    EXPECT_EQ(far.params.l2_bytes, kB2T1);
}

TEST(BendPoints, TheRiseIsJudgedOnRescaledTimes)
{
    // The middle group 20% slower, and a +15% L2 edge at the first break of the last group
    // (2.6 MiB): 2 of the 3 cases below it are of the middle group. On times put back on one
    // scale they show the 15% rise, and T2 is exact; as timed, they would show a fall of 4%.
    const std::vector<std::uint64_t> F = copy_footprints();
    const std::vector<int> g = copy_groups();
    const std::uint64_t first = F[static_cast<std::size_t>(std::find(g.begin(), g.end(), g.back()) -
                                                           g.begin())]; // the last group's smallest
    const curve c = levels(128 * KiB, 0.15, first, 0.15);
    const bend_result r = bends_of(cases_text([&](std::uint64_t n, std::uint64_t f) {
        const auto i = std::lower_bound(F.begin(), F.end(), f) - F.begin();
        return c(n, f) * (g[static_cast<std::size_t>(i)] == g[30] ? 1.2 : 1.0);
    }));
    EXPECT_EQ(r.params.l2_bytes, value_at(128 * KiB));
    EXPECT_EQ(r.params.dram_bytes, value_at(first));
    EXPECT_NEAR(r.upper.rise, 0.15, 0.005);
}

TEST(BendPoints, AStepBetweenGroupsIsNoLevel)
{
    // A lone step between two timing groups, of +15% to +200%, or the last group alone 50% or
    // 100% slower: the scales take it up, and where a scale stops at its bound the rest is never
    // read as a rise across the two groups. No level.
    const std::vector<std::uint64_t> F = copy_footprints();
    const std::vector<int> g = copy_groups();
    for (std::size_t a = 0; a + 1 < F.size(); ++a) {
        if (g[a] == g[a + 1]) {
            continue;
        }
        for (const double up : {0.15, 0.5, 1.0, 2.0}) {
            EXPECT_EQ(bends_of(cases_text(levels(F[a], up, 0, 0))).params, b2())
                << F[a] << " +" << up;
        }
    }
    for (const double x : {1.5, 2.0}) {
        const bend_result r = bends_of(cases_text([&](std::uint64_t n, std::uint64_t f) {
            const auto i = std::lower_bound(F.begin(), F.end(), f) - F.begin();
            return levels(0, 0, 0, 0)(n, f) *
                   (g[static_cast<std::size_t>(i)] == g.back() ? x : 1.0);
        }));
        EXPECT_TRUE(r.scale_at_bound) << x;
        EXPECT_EQ(r.params, b2()) << x;
    }
}

TEST(BendPoints, AScaleDoesNotTakeUpABigStepOutsideTheWindows)
{
    // +150% at 512 KiB, an octave above T1's window, with ±3% noise for 10 SplitMix64 streams:
    // no level. Unbounded, the groups' scales would take most of the step up and leave op's θ
    // wrong, and a rise at T1's top.
    for (std::uint64_t seed = 1; seed <= 10; ++seed) {
        std::uint64_t state = seed;
        const auto noise = [&] {
            std::uint64_t z = (state += 0x9E3779B97F4A7C15);
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EB;
            z ^= z >> 31;
            return 0.97 + 0.06 * static_cast<double>(z >> 11) / 9007199254740992.0;
        };
        const bend_result r = bends_of(cases_text([&](std::uint64_t n, std::uint64_t F) {
            return levels(512 * KiB, 1.5, 0, 0)(n, F) * noise();
        }));
        EXPECT_EQ(r.params, b2()) << seed;
    }
}

TEST(BendPoints, AStepAnOctaveOutsideBothWindowsIsNoLevel)
{
    // The fit can share one step between the windows out between T1's top and T2's bottom; the
    // cases' own rise at each break is 0 there, so neither is a level.
    const std::vector<std::uint64_t> F = copy_footprints();
    std::size_t outside = 0;
    for (std::size_t a = 0; a + 1 < F.size(); ++a) {
        const std::uint64_t v = isqrt(F[a] * F[a + 1]);
        if (!(v < kT1Least / 2 || (v > 2 * kT1Most && v < kT2Least / 2))) {
            continue;
        }
        ++outside;
        for (const double up : {0.5, 1.5}) {
            const bend_result r = bends_of(cases_text(levels(F[a], up, 0, 0)));
            EXPECT_EQ(r.params, b2()) << F[a] << " +" << up;
        }
    }
    EXPECT_EQ(outside, 18u + 4u); // below 48 KiB, and from 512 KiB to 1 MiB
}

TEST(BendPoints, AThirdLevelDoesNotMoveT1)
{
    // An L1 edge, an L2 edge and a third level above it: T1 stays at the L1 edge.
    const curve three = [](std::uint64_t n, std::uint64_t F) {
        return levels(128 * KiB, 0.25, 16 * MiB, 0.4)(n, F) * (F > 32 * MiB ? 1.4 : 1);
    };
    const bend_result r = bends_of(cases_text(three));
    EXPECT_EQ(r.params.l2_bytes, value_at(128 * KiB));
    EXPECT_EQ(r.params.dram_bytes, value_at(16 * MiB));
    // and a third level just above 10% does not move it either.
    const curve small = [](std::uint64_t n, std::uint64_t F) {
        return levels(128 * KiB, 0.05, 16 * MiB, 0.4)(n, F) * (F > 32 * MiB ? 1.11 : 1);
    };
    const bend_result s = bends_of(cases_text(small));
    EXPECT_EQ(s.params.l2_bytes, kB2T1);
    EXPECT_EQ(s.params.dram_bytes, value_at(16 * MiB));
}

TEST(BendPoints, AStepDownIsNotABend)
{
    const bend_result r = bends_of(cases_text([](std::uint64_t n, std::uint64_t F) {
        return 40 + (F > 1 * MiB ? 0.035 : 0.05) * static_cast<double>(n);
    }));
    EXPECT_FALSE(r.t1_from_rule);
    EXPECT_FALSE(r.t2_from_rule);
    EXPECT_EQ(r.params, b2());
}

TEST(BendPoints, NoiseAndAnOutlierDoNotMoveTheLevels)
{
    // ±3% of noise from a fixed SplitMix64 stream, and two neighbouring cases at 1.6 times their
    // time in the middle level (n = 32 769, just above 1 MiB, and the next).
    const curve clean = levels(128 * KiB, 0.8, 16 * MiB, 1.5);
    std::uint64_t state = 0x4643504E4F495345; // 'FCPNOISE'
    const auto noise = [&] {
        std::uint64_t z = (state += 0x9E3779B97F4A7C15);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EB;
        z ^= z >> 31;
        return 0.97 + 0.06 * static_cast<double>(z >> 11) / 9007199254740992.0;
    };
    std::size_t outliers = 0;
    const bend_result r = bends_of(cases_text([&](std::uint64_t n, std::uint64_t F) {
        const bool outlier = F > 1 * MiB && F <= 1 * MiB + 300 * KiB;
        outliers += outlier ? 1 : 0;
        return clean(n, F) * noise() * (outlier ? 1.6 : 1);
    }));
    EXPECT_EQ(outliers, 2u);
    EXPECT_GT(r.rms_relative, 0.01);
    EXPECT_EQ(r.params.l2_bytes, value_at(128 * KiB));
    EXPECT_EQ(r.params.dram_bytes, value_at(16 * MiB));
}

TEST(BendPoints, NoiseAndUnevenSmallCopiesAreNoLevel)
{
    // A flat curve with ±3% of noise, for 10 SplitMix64 streams: no level.
    for (std::uint64_t seed = 1; seed <= 10; ++seed) {
        std::uint64_t state = seed;
        const auto noise = [&] {
            std::uint64_t z = (state += 0x9E3779B97F4A7C15);
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EB;
            z ^= z >> 31;
            return 0.97 + 0.06 * static_cast<double>(z >> 11) / 9007199254740992.0;
        };
        const bend_result r = bends_of(cases_text(
            [&](std::uint64_t n, std::uint64_t F) { return levels(0, 0, 0, 0)(n, F) * noise(); }));
        EXPECT_EQ(r.params, b2()) << seed;
    }
    // A cost of 0.5 ns per element left over from a multiple of 8: no level.
    const bend_result r = bends_of(cases_text([](std::uint64_t n, std::uint64_t F) {
        return levels(0, 0, 0, 0)(n, F) + 0.5 * static_cast<double>(n % 8);
    }));
    EXPECT_EQ(r.params, b2());
}

TEST(BendPoints, ASmoothRampGivesTwoLevelsInOrder)
{
    // The cost per element doubles each octave of footprint from 64 KiB to 64 MiB: no step.
    const bend_result r = bends_of(cases_text([](std::uint64_t n, std::uint64_t F) {
        const double x = std::clamp(std::log2(static_cast<double>(F) / (64 * KiB)), 0.0, 10.0);
        return 40 + 0.05 * std::pow(1.3, x) * static_cast<double>(n);
    }));
    EXPECT_TRUE(r.t1_from_rule);
    EXPECT_TRUE(r.t2_from_rule);
    EXPECT_GE(r.params.l2_bytes, kT1Least);
    EXPECT_LE(r.params.l2_bytes, kT1Most);
    EXPECT_GE(r.params.dram_bytes, kT2Least);
    EXPECT_LE(r.params.dram_bytes, kT2Most);
}

TEST(BendPoints, MissingCasesAreSkipped)
{
    // The two cases just above 128 KiB are missing: the value is taken over the gap.
    const std::vector<std::uint64_t> F = copy_footprints();
    const auto above = std::upper_bound(F.begin(), F.end(), 128 * KiB);
    const std::uint64_t lo = *(above - 1);
    const std::uint64_t hi = *(above + 2);
    const std::set<std::string> gone = copy_ids([&](std::uint64_t f) { return f > lo && f < hi; });
    ASSERT_EQ(gone.size(), 2u);
    const bend_result r = bends_of(cases_text(levels(128 * KiB, 0.8, 16 * MiB, 1.5), gone));
    EXPECT_EQ(r.used, 59u);
    EXPECT_EQ(r.lower.below, lo);
    EXPECT_EQ(r.lower.above, hi);
    EXPECT_EQ(r.params.l2_bytes, isqrt(lo * hi));
    EXPECT_EQ(r.params.dram_bytes, value_at(16 * MiB));
}

TEST(BendPoints, TooFewCasesKeepB2sValues)
{
    const std::vector<std::uint64_t> F = copy_footprints();
    const curve c = levels(128 * KiB, 0.8, 16 * MiB, 1.5);
    // The 11 smallest cases left: no break in either window, so the one fit has none.
    const bend_result r =
        bends_of(cases_text(c, copy_ids([&](std::uint64_t f) { return f > F[10]; })));
    EXPECT_EQ(r.used, 11u);
    EXPECT_EQ(r.fits, 1u);
    EXPECT_FALSE(r.lower.present);
    EXPECT_FALSE(r.upper.present);
    EXPECT_EQ(r.params, b2());
    // 3 cases left: nothing to fit.
    const bend_result s =
        bends_of(cases_text(c, copy_ids([&](std::uint64_t f) { return f > F[2]; })));
    EXPECT_EQ(s.used, 3u);
    EXPECT_EQ(s.fits, 0u);
    EXPECT_FALSE(s.fitted);
    EXPECT_EQ(s.params, b2());
}

TEST(BendPoints, AMissingGroupLeavesTheOtherLevel)
{
    // bw.copy's three groups: n up to 2049, then up to 65 536, then the rest. A group missing is a
    // complete run still (19 or 21 cases of 759), and fcp_prior uses it.
    const curve c = levels(128 * KiB, 0.8, 16 * MiB, 1.5);
    const auto without = [&](std::uint64_t lo, std::uint64_t hi) {
        return bends_of(
            cases_text(c, copy_ids([&](std::uint64_t f) { return f >= lo && f <= hi; })));
    };
    // The last group: T2's window has no case, and T1 is still found exactly.
    const bend_result last = without(32 * 77936, 64 * MiB);
    EXPECT_FALSE(last.upper.present);
    EXPECT_EQ(last.params.l2_bytes, value_at(128 * KiB));
    EXPECT_EQ(last.params.dram_bytes, kB2T2);
    // The first: T2 is found exactly, and T1 too, within the one case below its first break.
    const bend_result first = without(0, 32 * 2049);
    EXPECT_EQ(first.params.dram_bytes, value_at(16 * MiB));
    EXPECT_TRUE(first.t1_from_rule);
    EXPECT_GE(first.params.l2_bytes, value_at(128 * KiB));
    EXPECT_LT(first.params.l2_bytes, 160 * KiB);
    // The middle one: T1's window holds no break, as its cases are all of that group, and the
    // L1 edge, between the other two groups, is taken up by their scales; T1 keeps b2.md's value
    // and T2 is exact.
    const bend_result middle = without(32 * 2435, 32 * 65536);
    EXPECT_FALSE(middle.lower.present);
    EXPECT_FALSE(middle.t1_from_rule);
    EXPECT_EQ(middle.params.l2_bytes, kB2T1);
    EXPECT_EQ(middle.params.dram_bytes, value_at(16 * MiB));
}

TEST(BendPoints, EachSideHoldsAtLeastFourCases)
{
    // With every case of the grid, each break of T1's window and of T2's, but those between two
    // groups, makes a pair.
    const std::vector<std::uint64_t> F = copy_footprints();
    std::size_t in1 = 0, in2 = 0;
    for (std::size_t a = 0; a + 1 < F.size(); ++a) {
        if (between_groups(a)) {
            continue;
        }
        const std::uint64_t v = isqrt(F[a] * F[a + 1]);
        in1 += v >= kT1Least && v <= kT1Most ? 1 : 0;
        in2 += v >= kT2Least && v <= kT2Most ? 1 : 0;
    }
    const curve c = levels(128 * KiB, 0.8, 16 * MiB, 1.5);
    EXPECT_EQ(bends_of(cases_text(c)).fits, (in1 + 1) * (in2 + 1)); // each break or none
    // With 4 cases above the L2 step, T2 is found there; with 3, it cannot be.
    const auto above = std::upper_bound(F.begin(), F.end(), 16 * MiB) - F.begin();
    for (const std::size_t left : {4u, 3u}) {
        const std::uint64_t last = F[static_cast<std::size_t>(above) + left - 1];
        const bend_result r =
            bends_of(cases_text(c, copy_ids([&](std::uint64_t f) { return f > last; })));
        EXPECT_EQ(r.used, static_cast<std::size_t>(above) + left);
        EXPECT_EQ(r.params.dram_bytes == value_at(16 * MiB), left == 4) << left;
    }
}

TEST(BendPoints, ReportNamesWhereEachConstantComesFrom)
{
    const std::string both = report(bends_of(cases_text(levels(128 * KiB, 0.8, 16 * MiB, 1.5))));
    EXPECT_NE(both.find("T1_bytes\t" + std::to_string(value_at(128 * KiB)) + "\tbend point\n"),
              std::string::npos);
    EXPECT_NE(both.find("T2_bytes\t" + std::to_string(value_at(16 * MiB)) + "\tbend point\n"),
              std::string::npos);
    EXPECT_NE(both.find("bend.lower\t"), std::string::npos);
    const std::string none = report(bends_of(cases_text(levels(0, 0, 0, 0))));
    EXPECT_NE(none.find("T1_bytes\t65536\tb2.md\n"), std::string::npos);
    EXPECT_NE(none.find("T2_bytes\t8388608\tb2.md\n"), std::string::npos);
}

TEST(BendPoints, RowsAreCheckedAsThePriorChecksThem)
{
    std::string text = cases_text(levels(128 * KiB, 0.8, 16 * MiB, 1.5));
    const std::string line = text.substr(text.find('\n') + 1);
    const std::string first = line.substr(0, line.find('\n') + 1);
    EXPECT_THROW(bends_of(text + first), std::invalid_argument); // a case twice
    std::istringstream in(text);
    std::vector<prior::case_line> rows = prior::parse_cases(in);
    for (prior::case_line &r : rows) {
        if (r.id.rfind("bw.copy", 0) == 0) {
            r.t_ns = "-1";
            break;
        }
    }
    EXPECT_THROW(bend_points(table(), rows), std::invalid_argument);
}

} // namespace
} // namespace fcp::bench::bends
