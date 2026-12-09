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
    EXPECT_EQ(r.params, pm::feature_params{});
}

TEST(BendPoints, StepsBelowTenPercentAreNotBends)
{
    const bend_result r = bends_of(cases_text(levels(128 * KiB, 0.08, 16 * MiB, 0.08)));
    EXPECT_FALSE(r.lower.clear);
    EXPECT_FALSE(r.upper.clear);
    EXPECT_EQ(r.params, pm::feature_params{});
    const bend_result s = bends_of(cases_text(levels(128 * KiB, 0.12, 16 * MiB, 0.12)));
    EXPECT_EQ(s.params.l2_bytes, value_at(128 * KiB));
    EXPECT_EQ(s.params.dram_bytes, value_at(16 * MiB));
}

TEST(BendPoints, ALoneStepIsT1OrT2ByWhereItIs)
{
    // Below 2^19.5 bytes it is T1, and T2 keeps 8 MiB.
    const bend_result low = bends_of(cases_text(levels(128 * KiB, 0.8, 0, 0)));
    EXPECT_TRUE(low.t1_from_rule);
    EXPECT_FALSE(low.t2_from_rule);
    EXPECT_EQ(low.params.l2_bytes, value_at(128 * KiB));
    EXPECT_EQ(low.params.dram_bytes, 8 * MiB);
    // Above it, it is T2, and T1 keeps 64 KiB.
    const bend_result high = bends_of(cases_text(levels(16 * MiB, 1.5, 0, 0)));
    EXPECT_FALSE(high.t1_from_rule);
    EXPECT_TRUE(high.t2_from_rule);
    EXPECT_EQ(high.params.l2_bytes, 64 * KiB);
    EXPECT_EQ(high.params.dram_bytes, value_at(16 * MiB));
    // The same holds for a lone step on either side of 2^19.5 bytes, wherever the fit put the
    // other break: T1 < T2 always.
    for (const std::uint64_t at : {16 * KiB, 512 * KiB, 1 * MiB, 32 * MiB}) {
        const bend_result r = bends_of(cases_text(levels(at, 0.5, 0, 0)));
        EXPECT_EQ(r.t1_from_rule ? r.params.l2_bytes : r.params.dram_bytes, value_at(at)) << at;
        EXPECT_NE(r.t1_from_rule, r.t2_from_rule) << at;
        EXPECT_EQ(r.t1_from_rule, value_at(at) * value_at(at) < (std::uint64_t{1} << 39)) << at;
        EXPECT_LT(r.params.l2_bytes, r.params.dram_bytes) << at;
    }
}

TEST(BendPoints, AStepDownIsNotABend)
{
    const bend_result r = bends_of(cases_text([](std::uint64_t n, std::uint64_t F) {
        return 40 + (F > 1 * MiB ? 0.035 : 0.05) * static_cast<double>(n);
    }));
    EXPECT_FALSE(r.t1_from_rule);
    EXPECT_FALSE(r.t2_from_rule);
    EXPECT_EQ(r.params, pm::feature_params{});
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

TEST(BendPoints, ASmoothRampGivesTwoLevelsInOrder)
{
    // The cost per element doubles each octave of footprint from 64 KiB to 64 MiB: no step.
    const bend_result r = bends_of(cases_text([](std::uint64_t n, std::uint64_t F) {
        const double x = std::clamp(std::log2(static_cast<double>(F) / (64 * KiB)), 0.0, 10.0);
        return 40 + 0.05 * std::pow(1.3, x) * static_cast<double>(n);
    }));
    EXPECT_TRUE(r.t1_from_rule);
    EXPECT_TRUE(r.t2_from_rule);
    EXPECT_LT(r.params.l2_bytes, r.params.dram_bytes);
    EXPECT_GT(r.params.l2_bytes, 64 * KiB);
    EXPECT_LT(r.params.dram_bytes, 64 * MiB);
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
    // 11 cases left: no pair has 4 on each side.
    const std::vector<std::uint64_t> F = copy_footprints();
    const bend_result r =
        bends_of(cases_text(levels(128 * KiB, 0.8, 16 * MiB, 1.5),
                            copy_ids([&](std::uint64_t f) { return f > F[10]; })));
    EXPECT_EQ(r.used, 11u);
    EXPECT_EQ(r.pairs, 0u);
    EXPECT_FALSE(r.fitted);
    EXPECT_EQ(r.params, pm::feature_params{});
    // 12 cases: one pair, 4 on each side.
    const bend_result s =
        bends_of(cases_text(levels(128 * KiB, 0.8, 16 * MiB, 1.5),
                            copy_ids([&](std::uint64_t f) { return f > F[11]; })));
    EXPECT_EQ(s.used, 12u);
    EXPECT_EQ(s.pairs, 1u);
    EXPECT_EQ(s.lower.below, F[3]);
    EXPECT_EQ(s.upper.below, F[7]);
}

TEST(BendPoints, EachSideHoldsAtLeastFourCases)
{
    const std::vector<std::uint64_t> F = copy_footprints();
    // A step after the 4th case is found where it is.
    const bend_result r = bends_of(cases_text(levels(F[3], 0.8, 16 * MiB, 1.5)));
    EXPECT_EQ(r.lower.below, F[3]);
    EXPECT_EQ(r.params.l2_bytes, isqrt(F[3] * F[4]));
    // One after the 3rd cannot be: the fit puts it elsewhere.
    const bend_result s = bends_of(cases_text(levels(F[2], 0.8, 16 * MiB, 1.5)));
    EXPECT_NE(s.lower.below, F[2]);
    EXPECT_GE(s.lower.below, F[3]);
    // The pairs fitted: every (a, b) with 4 cases on each side.
    EXPECT_EQ(r.pairs, (61u - 11u) * (61u - 11u + 1u) / 2u);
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
