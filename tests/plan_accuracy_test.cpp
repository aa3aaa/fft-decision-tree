// The accuracy check of one plan (tests/plan_accuracy.hpp, docs/accuracy.md), on train and
// unlisted lengths only: every length passes require_non_test before anything uses it.
#include "plan_accuracy.hpp"

#include "audit.hpp"
#include "plan_space.hpp"
#include "prereg_lengths.hpp"
#include "rng.hpp"

#include "fcp/planner/b1prime.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::test {
namespace {

TEST(PlanAccuracy, PlansOfTheSpacePassAndAreHashed)
{
    planner::space::plan_space s;
    int checked = 0;
    for (const std::uint64_t n : {12ULL, 16ULL, 179ULL}) {
        prereg::require_non_test(n);
        const std::unique_ptr<reference_set> r = reference_of(n);
        for (const bool ip : {false, true}) {
            ref::SplitMix64 g(planner::audit::kAuditSeed);
            for (const planner::audit::audit_plan &p :
                 planner::audit::audit_sample(s, n, ip, [&g] { return g.next(); })) {
                if (!planner::lowerable(p.t, ip) || checked > 200) {
                    continue;
                }
                for (const bool inv : {false, true}) {
                    const accuracy_row row = check_tree(n, "x", p.t, inv, ip, *r);
                    EXPECT_EQ(row.verdict, "pass") << n << ' ' << planner::to_text(p.t);
                    EXPECT_LE(row.error, row.bound);
                    EXPECT_GT(row.L, 0u);
                    EXPECT_EQ(row.sha256,
                              sha256_hex(format::serialize(planner::lower(p.t, inv, ip))));
                    ++checked;
                }
            }
        }
    }
    EXPECT_GT(checked, 100);
}

TEST(PlanAccuracy, ATreeWithoutAPlanIsReportedAsSuch)
{
    // 179's audit sample holds trees over a cap of format v1 (docs/planners/audit.md).
    const std::uint64_t n = 179;
    prereg::require_non_test(n);
    planner::space::plan_space s;
    ref::SplitMix64 g(planner::audit::kAuditSeed);
    const std::unique_ptr<reference_set> r = reference_of(n);
    int found = 0;
    for (const planner::audit::audit_plan &p :
         planner::audit::audit_sample(s, n, false, [&g] { return g.next(); })) {
        if (planner::lowerable(p.t, false)) {
            continue;
        }
        const accuracy_row row = check_tree(n, "audit", p.t, false, false, *r);
        EXPECT_EQ(row.verdict.rfind("no plan: ", 0), 0u) << row.verdict;
        EXPECT_EQ(row.sha256, "-");
        EXPECT_EQ(row.L, 0u);
        EXPECT_TRUE(std::isnan(row.error));
        ++found;
    }
    EXPECT_GT(found, 0);
}

TEST(PlanAccuracy, B1PrimesPlanAndRefusals)
{
    // A length above the naive reference's range, so the double-double FFT is the reference.
    const std::vector<std::uint64_t> big =
        prereg::lengths_in(kNaiveReferenceMax + 1, 40000, prereg::split::train);
    ASSERT_FALSE(big.empty());
    const std::uint64_t n = big[0];
    prereg::require_non_test(n);
    const planner::tree t = planner::b1prime(n, false, false).chosen;
    const std::unique_ptr<reference_set> r = reference_of(n);
    EXPECT_EQ(r->inputs.size(), 4u);
    const accuracy_row row = check_tree(n, "b1prime", t, false, false, *r);
    EXPECT_EQ(row.verdict, "pass");
    EXPECT_EQ(row.L, planner::accuracy_depth(planner::with_kernel_depths(t)));

    EXPECT_THROW(check_tree(n + 1, "b1prime", t, false, false, *r), std::invalid_argument);
    EXPECT_EQ(verdict_of(1e-16, 1e-15), "pass");
    EXPECT_EQ(verdict_of(1e-15, 1e-15), "pass");
    EXPECT_EQ(verdict_of(2e-15, 1e-15), "fail");
    EXPECT_EQ(verdict_of(std::numeric_limits<double>::quiet_NaN(), 1e-15), "fail");
}

} // namespace
} // namespace fcp::test
