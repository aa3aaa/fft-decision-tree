// M2's exit criterion (docs/plan.md, the M2 row: every N from 2 to 4096 plus the stress set
// within the bound). M2 PR P12 fills this file. It is built twice, because ctest properties from
// gtest_discover_tests apply to a whole binary:
//   - fcp_exit_tests (FCP_EXIT_FULL 0, label exit-sample) runs in every test preset;
//   - fcp_exit_full_tests (FCP_EXIT_FULL 1, label exit-full) holds the rest. The routine test
//     presets in CMakePresets.json exclude its label, so neither CI's routine jobs nor a local
//     `ctest --preset dev` runs it; `ctest --preset dev-exit-full` (or ci-linux-exit-full) runs
//     the label exit-full and nothing else.
// Test lengths may appear only in one fixed aggregate case, which prints nothing per length
// (docs/prereg.md section 2).
//
// Until P12, each binary has one case: the baseline registry the exit test will plan with holds
// exactly the three model-v1 op-count planners, each entry's pending flag matches what it does,
// and a landed baseline plans two train lengths in every direction and placement, so a baseline
// joins when its own PR lands without an edit here. A tally's ok() says only that nothing failed
// (a documented unlowerable is not a failure); P12 checks planned against tried as well.
#include "exit_cases.hpp"
#include "fcp/planner/baselines.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

#ifndef FCP_EXIT_FULL
#error "exit_test.cpp needs FCP_EXIT_FULL (0: fcp_exit_tests, 1: fcp_exit_full_tests)"
#endif

#if FCP_EXIT_FULL
#define FCP_EXIT_SUITE ExitM2Full
#else
#define FCP_EXIT_SUITE ExitM2
#endif

namespace {

using namespace fcp;
using namespace fcp::planner;

// The cases of both binaries together run every N from 1 to 4096 and the eight stress lengths, each
// exactly once, and the test lengths only in the one case for them.
TEST(FCP_EXIT_SUITE, EveryNFrom2To4096IsCovered)
{
    std::map<std::uint64_t, std::size_t> times;
    std::size_t test_lengths_outside = 0;
    for (const exit_sweep::sweep_case &c : exit_sweep::non_test_cases()) {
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
}

TEST(FCP_EXIT_SUITE, RegistryHoldsTheThreeModelV1Baselines)
{
    const auto all = baselines();
    ASSERT_EQ(all.size(), 3u);
    EXPECT_EQ(all[0].name, "B1prime");
    EXPECT_EQ(all[1].name, "B1");
    EXPECT_EQ(all[2].name, "B0");
    const std::vector<std::uint64_t> ns = {10, 64}; // train lengths
    for (std::uint64_t n : ns) {
        prereg::require_non_test(n);
    }
    for (const baseline &b : all) {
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

} // namespace
