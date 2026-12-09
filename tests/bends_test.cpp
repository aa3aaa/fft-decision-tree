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

// Whether the rise can judge the break after the a-th footprint of a complete run: kRiseSide cases
// on each side, all of one group.
bool judged(std::size_t a)
{
    const std::vector<int> g = copy_groups();
    if (a + 1 < kRiseSide || a + kRiseSide >= g.size()) {
        return false;
    }
    for (std::size_t i = a + 1 - kRiseSide; i <= a + kRiseSide; ++i) {
        if (g[i] != g[a + 1]) {
            return false;
        }
    }
    return true;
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
    // A step at a break of a window that the cases' rise can judge is found exactly where it is.
    // One at a break it cannot judge, or outside both windows, is not a level of the model: the
    // fit may put a break of a window at it, but a level is always in its window.
    const std::vector<std::uint64_t> F = copy_footprints();
    std::size_t exact = 0;
    for (std::size_t a = 0; a + 1 < F.size(); ++a) {
        const std::uint64_t v = isqrt(F[a] * F[a + 1]);
        const bool t1 = v >= kT1Least && v <= kT1Most;
        const bool t2 = v >= kT2Least && v <= kT2Most;
        const bend_result r = bends_of(cases_text(levels(F[a], 0.8, 0, 0)));
        if ((t1 || t2) && judged(a)) {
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
    // T1's from 117 KiB to 235 KiB, and T2's from 3.7 MiB to 29 MiB: 5 and 13.
    EXPECT_EQ(exact, 5u + 13u);
}

TEST(BendPoints, AGroupTimedApartIsNoLevel)
{
    // A whole timing group 10% or 20% slower or faster than the others: a step at the group's
    // edge, which no rise judges. No level is placed there; a real level is kept or falls back.
    const std::vector<int> g = copy_groups();
    const std::vector<std::uint64_t> F = copy_footprints();
    const auto group_of = [&](std::uint64_t f) {
        return g[static_cast<std::size_t>(std::lower_bound(F.begin(), F.end(), f) - F.begin())];
    };
    const int last = g.back(), middle = g[F.size() / 2];
    ASSERT_NE(last, middle);
    for (const int which : {middle, last}) {
        for (const double x : {0.8, 0.9, 1.1, 1.2}) {
            const auto apart = [&](const curve &c) {
                return [&, c](std::uint64_t n, std::uint64_t f) {
                    return c(n, f) * (group_of(f) == which ? x : 1.0);
                };
            };
            const bend_result flat = bends_of(cases_text(apart(levels(0, 0, 0, 0))));
            EXPECT_EQ(flat.params, b2()) << which << " x" << x;
            const bend_result r =
                bends_of(cases_text(apart(levels(128 * KiB, 0.15, 16 * MiB, 0.4))));
            EXPECT_TRUE(r.params.l2_bytes == value_at(128 * KiB) || r.params.l2_bytes == kB2T1)
                << which << " x" << x << " " << r.params.l2_bytes;
            EXPECT_TRUE(r.params.dram_bytes == value_at(16 * MiB) || r.params.dram_bytes == kB2T2)
                << which << " x" << x << " " << r.params.dram_bytes;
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
    // The cases from 150 KiB to 440 KiB missing: the third case above the L1 edge is beyond two
    // octaves of it, so the cases cannot judge it and T1 keeps 64 KiB.
    const bend_result far = bends_of(
        cases_text(c, copy_ids([](std::uint64_t f) { return f > 150 * KiB && f < 450 * KiB; })));
    EXPECT_TRUE(far.lower.present);
    EXPECT_EQ(far.lower.value, value_at(128 * KiB));
    EXPECT_EQ(far.lower.rise, 0.0);
    EXPECT_EQ(far.params.l2_bytes, kB2T1);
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
    EXPECT_EQ(outside, 14u + 4u); // below 24 KiB, and from 512 KiB to 1 MiB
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
    // The middle one: no case shows the L1 edge, so the fit's T1 beside the gap is not clear and
    // T1 keeps b2.md's value; T2 is exact.
    const bend_result middle = without(32 * 2435, 32 * 65536);
    EXPECT_TRUE(middle.lower.present);
    EXPECT_EQ(middle.lower.rise, 0.0);
    EXPECT_FALSE(middle.t1_from_rule);
    EXPECT_EQ(middle.params.l2_bytes, kB2T1);
    EXPECT_EQ(middle.params.dram_bytes, value_at(16 * MiB));
}

TEST(BendPoints, EachSideHoldsAtLeastFourCases)
{
    // With every case of the grid, each break of T1's window and of T2's makes a pair.
    const std::vector<std::uint64_t> F = copy_footprints();
    std::size_t in1 = 0, in2 = 0;
    for (std::size_t a = 0; a + 1 < F.size(); ++a) {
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
