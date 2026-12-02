// M2's exit criterion (docs/plan.md, the M2 row): every N from 2 to 4096 plus the stress set within
// the bound, relative 2-norm error at most 8*u*L, L the accuracy depth of the plan's tree. For
// every N the sweep runs a fixed list of plans of every family that applies and every landed
// op-count planner (exit_plans.hpp), forward and inverse, out of place and IN_PLACE, on the four
// pre-registered inputs, against the reference of docs/prereg.md section 4.
//
// The file is built twice, because ctest properties from gtest_discover_tests apply to a whole
// binary:
//   - fcp_exit_tests (FCP_EXIT_FULL 0, label exit-sample) runs in every routine test preset that
//     builds the GoogleTest suite, so not under MSan or -fbounds-safety: all test lengths, every N
//     to 512, one bucket of the larger N, and the stress lengths to 4097;
//   - fcp_exit_full_tests (FCP_EXIT_FULL 1, label exit-full) holds the other 255 buckets and 65537.
//     The routine test presets in CMakePresets.json exclude its label; `ctest --preset
//     dev-exit-full` (or ci-linux-exit-full) runs the label exit-full and nothing else.
//
// Test lengths (docs/prereg.md section 2) run in one fixed aggregate case,
// ExitM2.TestLengthsWithinTheErrorBound, the only accuracy case that runs plans of them. It is
// never split, and inside its loop nothing prints, reads a clock or records a value per length. If
// it fails, its report after the loop may name lengths: work on a non-test length of the same
// shape, and never run it, or any case, down to one test length.
//
// A baseline joins when its PR lands and clears its pending flag, without an edit here. Its plan
// must be the lowering of the tree it reports, byte for byte, because that tree's depth is its
// bound.
#include "check_plan.hpp"
#include "exit_cases.hpp"
#include "exit_plans.hpp"
#include "fcp/planner/baselines.hpp"
#include "fcp/planner/compose.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <map>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#ifndef FCP_EXIT_FULL
#error "exit_test.cpp needs FCP_EXIT_FULL (0: fcp_exit_tests, 1: fcp_exit_full_tests)"
#endif

#if FCP_EXIT_FULL
#define FCP_EXIT_SUITE ExitM2Full
#else
#define FCP_EXIT_SUITE ExitM2
#endif
#define FCP_EXIT_STRING_(x) #x
#define FCP_EXIT_STRING(x) FCP_EXIT_STRING_(x)
// INSTANTIATE_TEST_SUITE_P with its prefix expanded first.
#define FCP_EXIT_INSTANTIATE(prefix, suite, ...)                                                   \
    INSTANTIATE_TEST_SUITE_P(prefix, suite, __VA_ARGS__)

namespace {

using namespace fcp;
using namespace fcp::planner;
using exit_sweep::counts;
using exit_sweep::family;
using exit_sweep::kFamilies;
using exit_sweep::kFamilyNames;
using exit_sweep::request;
using exit_sweep::sweep_case;
using exit_sweep::tier;

// ---- Checking one plan --------------------------------------------------------------------------

// "" when a plan is what was asked for and within the bound, else why not. `fraction` is its error
// over the bound, NaN for an output with a NaN, and 0 until the plan has run.
std::string check_plan(const request &r, const test::reference_set &ref, double &fraction)
{
    fraction = 0;
    std::string why;
    const std::string threw = test::what_of([&] {
        if (ref.inputs.size() != ref::kAccuracyInputs ||
            ref.outputs.size() != ref::kAccuracyInputs) {
            why = "the reference does not hold the four pre-registered inputs";
            return;
        }
        const format::plan p = r.make();
        validate(r.t, p, r.inverse, r.in_place);
        const std::vector<std::uint8_t> blob = format::serialize(p);
        // A planner that reports another tree, or a wrong K, would set its own bound. lower()
        // throws for a wrong K.
        if (!r.baseline.empty() && blob != format::serialize(lower(r.t, r.inverse, r.in_place))) {
            why = "the plan is not the lowering of the tree reported with it";
            return;
        }
        const test::loaded_plan lp(blob);
        why = test::load_error(lp, r.t.n, r.inverse, r.in_place);
        if (!why.empty()) {
            return;
        }
        const double bound = ref::error_bound(accuracy_depth(r.t));
        const double err = test::max_error(lp, ref, r.inverse);
        fraction = bound > 0 ? err / bound : err; // N = 1 has the bound 0: exact, or above it
        if (!(err <= bound)) {                    // so that a NaN fails
            why = "error " + std::to_string(err / 0x1p-53) + " u, bound " +
                  std::to_string(bound / 0x1p-53) + " u";
        }
    });
    return threw.empty() ? why : threw;
}

std::string describe(const request &r)
{
    std::string text;
    const std::string threw = test::what_of([&] { text = to_text(r.t); });
    return std::string(kFamilyNames[r.f]) + (r.baseline.empty() ? "" : " " + r.baseline) + " " +
           (threw.empty() ? text : "(no text)") + (r.inverse ? " inv" : " fwd") +
           (r.in_place ? " in-place" : "") + r.note;
}

// ---- Running a list of lengths ------------------------------------------------------------------

// An alarm, not the exit criterion: the most a right plan of the routine cases has used of its
// bound is 0.084, by a direct DFT of N <= 64.
constexpr double kLooseness = 0.25;

class sweep {
  public:
    // Every plan of n. Nothing is reported before report().
    void run(std::uint64_t n, bool every_plan)
    {
        const test::reference_set ref = n <= exit_sweep::kNaiveUpTo
                                            ? test::reference_set(n)
                                            : test::reference_set(n, ref::kAccuracyInputs);
        const auto parts = [&](const auto &list) {
            for (const exit_sweep::part &p : list) {
                const std::string threw =
                    test::what_of([&] { p.run(n, [&](const request &r) { check(r, ref); }); });
                if (!threw.empty()) {
                    failures_.add("n " + std::to_string(n) + " " + kFamilyNames[p.f] +
                                  ", making its trees: " + threw);
                }
            }
        };
        parts(exit_sweep::kRepresentativeParts);
        if (every_plan) {
            parts(exit_sweep::kEveryPlanParts);
        }
        const std::vector<std::uint64_t> one{n};
        for (const planner::baseline &b : baselines()) {
            const std::string name(b.name);
            for (const bool inverse : {false, true}) {
                for (const bool in_place : {false, true}) {
                    add(baselines_[name].tally,
                        plan_each(b, one, inverse, in_place,
                                  [&](std::uint64_t, const planned_tree &got) {
                                      check({exit_sweep::baseline, got.chosen, inverse, in_place,
                                             [&] { return got.plan; }, "", name},
                                            ref);
                                  }));
                }
            }
        }
    }

    // One plan. The same one again is a failure: it would stand in the counts for a plan that did
    // not run.
    void check(const request &r, const test::reference_set &ref)
    {
        const std::string what = describe(r);
        if (!asked_.insert(what).second) {
            failures_.add(what + ": asked for twice");
            return;
        }
        double fraction = 0;
        const std::string why = check_plan(r, ref, fraction);
        if (!why.empty()) {
            failures_.add(what + ": " + why);
            return;
        }
        lengths_.insert(r.t.n);
        ++passed_[r.f];
        worst_[r.f] = std::max(worst_[r.f], fraction);
        if (r.f == exit_sweep::split) {
            ++split_orders_.at(static_cast<std::size_t>(r.t.order));
        } else if (r.f == exit_sweep::gt_variants) {
            ++gt_forms_.at(static_cast<std::size_t>(r.t.variant));
        } else if (r.f == exit_sweep::baseline) {
            baseline_run &b = baselines_[r.baseline];
            ++b.passed;
            b.worst = std::max(b.worst, fraction);
        }
    }

    // The plans that passed, per family.
    const counts &passed() const
    {
        return passed_;
    }
    const test::failure_list &failures() const
    {
        return failures_;
    }

    // Once, after the last of the lengths ns: what failed, which lengths ran, what the baselines
    // did, and the largest fraction of the bound per family and baseline on one line (shown by
    // ctest -V).
    void report(const std::string &name, const std::vector<std::uint64_t> &ns) const
    {
        EXPECT_EQ(failures_.count(), 0u) << failures_.text();
        EXPECT_EQ(lengths_, std::set<std::uint64_t>(ns.begin(), ns.end()))
            << "lengths with a plan that passed, and all there are";
        // Two families hold two forms each, which their counts cannot tell apart.
        const std::size_t splits = passed_[exit_sweep::split] / 2;
        EXPECT_EQ(split_orders_, (std::array<std::size_t, 2>{splits, splits})) << "dit, dif";
        const std::size_t flat = passed_[exit_sweep::gt_variants] / 6;
        EXPECT_EQ(gt_forms_, (std::array<std::size_t, 3>{0, 2 * flat, 4 * flat}))
            << "scratch, direct, rotated";
        ASSERT_EQ(baselines_.size(), baselines().size());
        for (const planner::baseline &b : baselines()) {
            const baseline_run &run = baselines_.at(std::string(b.name));
            const baseline_tally &t = run.tally;
            EXPECT_EQ(t.tried, 4 * ns.size()) << t.report();
            EXPECT_EQ(t.planned, b.pending ? 0u : t.tried) << t.report();
            EXPECT_EQ(t.pending, b.pending ? t.tried : 0u) << t.report();
            EXPECT_EQ(t.unlowerable, 0u) << t.report();
            EXPECT_EQ(t.failed, 0u) << t.report();
            EXPECT_EQ(run.passed, t.planned) << "plans by " << b.name << " that passed";
        }
        std::string line = "exit sweep " + name + ", worst fraction of the bound:";
        const auto add_worst = [&](const std::string &of, double fraction) {
            std::array<char, 16> text{};
            std::snprintf(text.data(), text.size(), " %.3f", fraction);
            line += " " + of + text.data();
        };
        for (std::size_t f = 0; f < kFamilies; ++f) {
            if (f == exit_sweep::baseline) {
                for (const planner::baseline &b : baselines()) {
                    const baseline_run &run = baselines_.at(std::string(b.name));
                    if (run.passed != 0) {
                        add_worst(std::string(b.name), run.worst);
                    }
                }
            } else if (passed_[f] != 0) {
                add_worst(kFamilyNames[f], worst_[f]);
            }
        }
        std::printf("%s\n", line.c_str());
        EXPECT_LE(*std::max_element(worst_.begin(), worst_.end()), kLooseness)
            << "every plan is within 8uL, the exit criterion, if nothing else failed; this one "
               "line is a regression alarm: the error grew far beyond what the sweep has seen";
    }

  private:
    struct baseline_run {
        baseline_tally tally;
        std::size_t passed = 0;
        double worst = 0;
    };

    static void add(baseline_tally &sum, const baseline_tally &t)
    {
        sum.name = t.name;
        sum.tried += t.tried;
        sum.planned += t.planned;
        sum.unlowerable += t.unlowerable;
        sum.pending += t.pending;
        sum.failed += t.failed;
        for (const std::string &f : t.failures) {
            if (sum.failures.size() < kMaxFailuresKept) {
                sum.failures.push_back(f);
            }
        }
    }

    std::set<std::string> asked_; // every request, described
    std::set<std::uint64_t> lengths_;
    counts passed_{};
    std::array<double, kFamilies> worst_{};
    std::array<std::size_t, 2> split_orders_{}; // of `split`, by split_order
    std::array<std::size_t, 3> gt_forms_{};     // of `gt_variants`, by gt_variant
    std::map<std::string, baseline_run> baselines_;
    test::failure_list failures_;
};

std::string text_of(const counts &c)
{
    std::string out;
    for (std::size_t f = 0; f < kFamilies; ++f) {
        if (c[f] != 0) {
            out += (out.empty() ? "" : ", ") + std::string(kFamilyNames[f]) + " " +
                   std::to_string(c[f]);
        }
    }
    return out;
}

// What `ns` must run: the representatives, worked out from the factors of each N, and one plan per
// mode of each landed baseline.
counts expected_plans(std::span<const std::uint64_t> ns)
{
    counts out = exit_sweep::expect::representatives(ns);
    for (const planner::baseline &b : baselines()) {
        out[exit_sweep::baseline] += b.pending ? 0 : 4 * ns.size();
    }
    return out;
}

// every_stockham, every_gt, every_rader, every_bluestein and every_composed.
using every_counts = std::array<std::size_t, 5>;

void add_every(counts &c, const every_counts &every)
{
    for (std::size_t i = 0; i < every.size(); ++i) {
        c[exit_sweep::every_stockham + i] += every[i];
    }
}

// ---- The cases ----------------------------------------------------------------------------------

class Sweep : public ::testing::TestWithParam<std::string> {};

TEST_P(Sweep, WithinTheErrorBound)
{
    const sweep_case &c = exit_sweep::find_case(GetParam());
    for (const std::uint64_t n : c.ns) {
        prereg::require_non_test(n);
    }
    sweep s;
    for (const std::uint64_t n : c.ns) {
        s.run(n, c.every_plan);
    }
    counts want = expected_plans(c.ns);
    if (c.every_plan) {
        // The 37 non-test N in 2 to 64. The first four are factorisation counts, worked out apart
        // from this code; the last is the composer's enumeration (4406) less what has a name.
        add_every(want, {2656, 460, 376, 1540, 3054});
    }
    EXPECT_EQ(text_of(s.passed()), text_of(want)) << "plans that passed, and all there are";
    s.report(c.name, c.ns);
}

FCP_EXIT_INSTANTIATE(FCP_EXIT_SUITE, Sweep,
                     ::testing::ValuesIn(exit_sweep::case_names(FCP_EXIT_FULL ? tier::full
                                                                              : tier::routine)),
                     [](const ::testing::TestParamInfo<std::string> &info) { return info.param; });

#if !FCP_EXIT_FULL
// The one case that runs test lengths: all 122 to 4096, in one loop.
TEST(ExitM2, TestLengthsWithinTheErrorBound)
{
    const std::vector<std::uint64_t> ns = exit_sweep::test_lengths();
    sweep s;
    for (const std::uint64_t n : ns) {
        s.run(n, exit_sweep::kEveryPlanOfTestLengthsTo64 && n <= 64);
    }
    counts want = expected_plans(ns);
    if (exit_sweep::kEveryPlanOfTestLengthsTo64) {
        add_every(want, {1600, 380, 436, 1076, 2324}); // the 26 test lengths to 64
    }
    EXPECT_EQ(text_of(s.passed()), text_of(want)) << "plans that passed, and all there are";
    s.report("test lengths", ns);
}
#endif

// ---- That the cases cover everything ------------------------------------------------------------

// The cases of both binaries together run every N from 1 to 4096 and the eight stress lengths, each
// exactly once, and the test lengths only in the one case for them. Arithmetic only: no plan.
TEST(FCP_EXIT_SUITE, EveryNFrom2To4096IsCovered)
{
    const std::vector<sweep_case> cases = exit_sweep::non_test_cases();
    std::map<std::uint64_t, std::size_t> times;
    std::size_t test_lengths_outside = 0;
    for (const sweep_case &c : cases) {
        for (const std::uint64_t n : c.ns) {
            ++times[n];
            test_lengths_outside += prereg::is_test_length(n) ? 1 : 0;
        }
    }
    EXPECT_EQ(test_lengths_outside, 0u);
    std::map<prereg::split, std::size_t> in_the_one_case;
    for (const std::uint64_t n : exit_sweep::test_lengths()) {
        ++times[n];
        ++in_the_one_case[prereg::split_of(n)];
    }
    EXPECT_EQ(in_the_one_case, (std::map<prereg::split, std::size_t>{{prereg::split::test_a, 82},
                                                                     {prereg::split::test_b, 40}}));

    std::vector<std::uint64_t> want;
    for (std::uint64_t n = 1; n <= 4096; ++n) {
        want.push_back(n);
    }
    want.insert(want.end(), {4097, 65537});
    std::size_t covered = 0;
    for (const std::uint64_t n : want) {
        const auto it = times.find(n);
        covered += it != times.end() && it->second == 1 ? 1 : 0;
    }
    EXPECT_EQ(covered, want.size()) << "lengths that exactly one case runs";
    EXPECT_EQ(times.size(), want.size()) << "lengths that some case runs";
    EXPECT_EQ(exit_sweep::stress_lengths(),
              (std::vector<std::uint64_t>{509, 1019, 1031, 2039, 4079, 4095, 4097, 65537}));
    // M1's pins: of the 248 7-smooth N, 54 are test lengths.
    std::size_t smooth = 0;
    std::size_t smooth_test = 0;
    for (std::uint64_t n = 1; n <= 4096; ++n) {
        if (exit_sweep::expect::largest_prime(n) <= 7) {
            ++smooth;
            smooth_test += prereg::is_test_length(n) ? 1 : 0;
        }
    }
    EXPECT_EQ(smooth, 248u);
    EXPECT_EQ(smooth_test, 54u);

    // The routine tier, written out: a case that moves to exit-full leaves every push unseen.
    EXPECT_EQ(exit_sweep::case_names(tier::routine),
              (std::vector<std::string>{"to64", "to512_0", "to512_1", "b180", "n509", "n1019",
                                        "n1031", "n2039", "n4079", "n4095", "n4097"}));
    EXPECT_EQ(exit_sweep::case_names(tier::full).size(), 255u + 1u);
    EXPECT_EQ(exit_sweep::find_case("b180").ns,
              (std::vector<std::uint64_t>{3913, 3760, 3398, 3245, 2880, 2729, 2366, 2213, 1847,
                                          1695, 1328, 1174, 802, 648}));

    // The agreement of the two references (no plan runs): the 260 N <= 16384 of lengths.tsv.
    std::set<std::uint64_t> agree;
    for (const sweep_case &c : exit_sweep::reference_cases()) {
        for (const std::uint64_t n : c.ns) {
            EXPECT_FALSE(prereg::is_test_length(n));
            EXPECT_TRUE(agree.insert(n).second) << n;
        }
    }
    EXPECT_EQ(agree.size(), 106u);
    const std::vector<std::uint64_t> agree_test = exit_sweep::reference_test_lengths();
    EXPECT_EQ(agree_test.size(), 154u);
    agree.insert(agree_test.begin(), agree_test.end());
    EXPECT_EQ(agree.size(), 260u);
}

// The representatives each group of cases must run, as constants from a separate program that knows
// only the factors of each N. The cases compare what they ran with the same
// expect::representatives, so a family that goes from both the generator and the expectation still
// fails here.
TEST(FCP_EXIT_SUITE, PlansPerFamilyAreTheOnesPinned)
{
    using group = std::array<std::size_t, exit_sweep::kRepresentatives>;
    const auto planned = [](const std::vector<std::uint64_t> &ns) {
        const counts c = exit_sweep::expect::representatives(ns);
        group out{};
        std::copy_n(c.begin(), out.size(), out.begin());
        return out;
    };
    std::map<std::string, std::vector<std::uint64_t>> ns;
    ns["test"] = exit_sweep::test_lengths();
    for (const sweep_case &c : exit_sweep::non_test_cases()) {
        const bool bucket = c.name.front() == 'b';
        const bool stress = c.name.front() == 'n' && c.ns.front() < 65537;
        std::vector<std::uint64_t> &to = ns[bucket ? "buckets" : stress ? "stress" : c.name];
        to.insert(to.end(), c.ns.begin(), c.ns.end());
    }
    ns["b180"] = exit_sweep::find_case("b180").ns;

    struct pin {
        std::string name;
        std::size_t lengths;
        group plans; // stockham direct split gt gt_variants gt_powers rader bluestein composed
    };
    const std::vector<pin> pins = {
        {"test", 122, {1568, 104, 176, 272, 288, 120, 1020, 956, 0}},
        {"to64", 38, {496, 152, 72, 84, 126, 4, 124, 292, 0}},
        {"to512_0", 198, {584, 0, 1208, 668, 720, 204, 620, 1560, 0}},
        {"to512_1", 198, {804, 0, 1112, 652, 690, 220, 704, 1564, 0}},
        {"buckets", 3534, {3676, 0, 23728, 12284, 4104, 6132, 11096, 27980, 0}},
        {"b180", 14, {80, 0, 72, 44, 12, 24, 80, 112, 0}},
        {"stress", 7, {0, 0, 16, 8, 0, 4, 124, 36, 10}},
        {"n65537", 1, {0, 0, 0, 0, 0, 0, 16, 8, 0}},
    };
    EXPECT_EQ(ns.size(), pins.size());
    for (const pin &p : pins) {
        EXPECT_EQ(ns[p.name].size(), p.lengths) << p.name;
        EXPECT_EQ(planned(ns[p.name]), p.plans) << p.name;
    }
}

// The tests of this binary are the table's cases of its tier and these others, so a case that is
// never instantiated, or one case per length that comes back, fails.
TEST(FCP_EXIT_SUITE, RegisteredCasesAreTheTables)
{
    const std::string suite = FCP_EXIT_STRING(FCP_EXIT_SUITE);
    std::set<std::string> want = {
        suite + ".EveryNFrom2To4096IsCovered",  suite + ".PlansPerFamilyAreTheOnesPinned",
        suite + ".RegisteredCasesAreTheTables", suite + ".RegistryHoldsTheThreeModelV1Baselines",
        suite + ".ChecksFailWhatTheyShould",
    };
    if (FCP_EXIT_FULL) { // exit_reference_test.cpp
        want.insert(suite + ".ReferenceAgreesOnTheTestLengths");
        for (const sweep_case &c : exit_sweep::reference_cases()) {
            want.insert(suite + "/Reference.DdFftAgreesWithNaive/" + c.name);
        }
    } else {
        want.insert(suite + ".TestLengthsWithinTheErrorBound");
    }
    for (const std::string &name :
         exit_sweep::case_names(FCP_EXIT_FULL ? tier::full : tier::routine)) {
        want.insert(suite + "/Sweep.WithinTheErrorBound/" + name);
    }
    std::set<std::string> have;
    const ::testing::UnitTest &all = *::testing::UnitTest::GetInstance();
    for (int i = 0; i < all.total_test_suite_count(); ++i) {
        const ::testing::TestSuite &s = *all.GetTestSuite(i);
        for (int j = 0; j < s.total_test_count(); ++j) {
            have.insert(std::string(s.name()) + "." + s.GetTestInfo(j)->name());
        }
    }
    EXPECT_EQ(have, want);
}

TEST(FCP_EXIT_SUITE, RegistryHoldsTheThreeModelV1Baselines)
{
    const auto all = baselines();
    ASSERT_EQ(all.size(), 3u);
    EXPECT_EQ(all[0].name, "B1prime");
    EXPECT_EQ(all[1].name, "B1");
    EXPECT_EQ(all[2].name, "B0");
    EXPECT_FALSE(find_baseline("B1prime").pending); // landed: the sweep runs it
    const std::vector<std::uint64_t> ns = {10, 64}; // train lengths
    for (std::uint64_t n : ns) {
        prereg::require_non_test(n);
    }
    for (const planner::baseline &b : all) {
        for (bool inverse : {false, true}) {
            for (bool in_place : {false, true}) {
                const baseline_tally t =
                    plan_each(b, ns, inverse, in_place, [](std::uint64_t, const planned_tree &) {});
                EXPECT_TRUE(t.ok()) << t.report();
                EXPECT_EQ(t.pending, b.pending ? ns.size() : 0u) << t.report();
                EXPECT_EQ(t.planned, b.pending ? 0u : ns.size()) << t.report();
            }
        }
    }
}

// The controls of check_plan and of the sweep's own check, on a train length: a right plan passes,
// and each way a plan can be wrong fails.
TEST(FCP_EXIT_SUITE, ChecksFailWhatTheyShould)
{
    const std::uint64_t n = 100;
    prereg::require_non_test(n);
    EXPECT_EQ(ref::error_bound(12), 96 * 0x1p-53);
    const std::vector<unsigned> order = {5, 5, 4};
    const request right{exit_sweep::stockham, stockham_tree(n, order, split_order::dit, false),
                        false, false, [&] { return stockham(n, order, stockham_options{}); }};
    const test::reference_set ref(n);
    double fraction = 0;
    EXPECT_EQ(check_plan(right, ref, fraction), "");
    EXPECT_GT(fraction, 0.0);
    EXPECT_LT(fraction, kLooseness);

    const auto fails = [&](const request &r, const test::reference_set &reference,
                           const std::string &with) {
        const std::string why = check_plan(r, reference, fraction);
        EXPECT_NE(why.find(with), std::string::npos) << "\"" << why << "\" for " << with;
    };
    request wrong = right;
    wrong.make = [&]() -> format::plan { throw std::runtime_error("no plan"); };
    fails(wrong, ref, "no plan");
    wrong = right;
    wrong.inverse = true; // a forward plan
    fails(wrong, ref, "threw");
    wrong = right;
    wrong.t = codelet_node(5);
    fails(wrong, ref, "threw");
    // One table value off by 2^-30, far above 8uL and far below what a verifier could see.
    wrong = right;
    wrong.make = [&] {
        format::plan p = right.make();
        const auto t = std::find_if(p.tables.begin(), p.tables.end(),
                                    [](const format::table &x) { return !x.re.empty(); });
        EXPECT_NE(t, p.tables.end());
        t->re.back() += 0x1p-30;
        return p;
    };
    fails(wrong, ref, "bound 56.0");
    EXPECT_GT(fraction, 1.0);
    // A NaN in an output: no comparison with the bound is true. Each input shows it, so all four
    // run, and a set of fewer is refused.
    for (std::size_t i = 0; i < ref.inputs.size(); ++i) {
        test::reference_set with_nan = ref;
        with_nan.inputs[i].re[3] = std::numeric_limits<double>::quiet_NaN();
        fails(right, with_nan, "error nan");
        EXPECT_NE(fraction, fraction) << i;
    }
    test::reference_set fewer = ref;
    fewer.inputs.pop_back();
    fails(right, fewer, "four pre-registered inputs");
    fewer = ref;
    fewer.outputs.pop_back();
    fails(right, fewer, "four pre-registered inputs");
    // An output that no op writes is the fill, a NaN, and not a 0 that can be the right answer.
    const test::loaded_plan lp(format::serialize(right.make()));
    EXPECT_TRUE(std::isnan(test::max_error(
        [&](const ref::vec &x, double fill) {
            ref::vec y = lp.run(x, fill);
            y.re[7] = fill;
            return y;
        },
        ref, false)));
    // A plan that fcp_load refuses: without its first pass, the second one reads what nothing
    // wrote.
    wrong = right;
    wrong.make = [&] {
        format::plan p = right.make();
        p.ops.erase(p.ops.begin());
        return p;
    };
    fails(wrong, ref, "FCP_E_I1_UNINIT");

    // A baseline's plan must be the lowering of the tree it reports: the bound of a deeper tree, or
    // of a larger K, would pass the same plan.
    const auto only_for_a_baseline = [&](request r, const std::string &with) {
        EXPECT_EQ(check_plan(r, ref, fraction), "");
        r.baseline = "control";
        fails(r, ref, with);
    };
    request by = right;
    by.baseline = "control";
    EXPECT_EQ(check_plan(by, ref, fraction), "");
    by = right;
    by.t = with_kernel_depths(bluestein_tree(n, {}));
    EXPECT_GT(accuracy_depth(by.t), accuracy_depth(right.t));
    only_for_a_baseline(by, "not the lowering of the tree");
    by.make = [&] { return bluestein(n, {}); };
    by.t.kernel_depth = by.t.kernel_depth.value() + 1;
    only_for_a_baseline(by, "the planner's kernel FFT has K");

    // The same request twice: the second one is a failure and does not count.
    sweep s;
    s.check(right, ref);
    EXPECT_EQ(s.failures().count(), 0u) << s.failures().text();
    s.check(right, ref);
    EXPECT_EQ(s.failures().count(), 1u);
    EXPECT_NE(s.failures().text().find("asked for twice"), std::string::npos);
    EXPECT_EQ(s.passed()[exit_sweep::stockham], 1u);
}

} // namespace
