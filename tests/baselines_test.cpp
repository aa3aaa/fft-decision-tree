// The baseline registry and the helper the exit test plans with
// (include/fcp/planner/baselines.hpp). The helper is checked on fake baselines that plan nothing;
// every length handed to it is a non-test length.
#include "fcp/planner/b0.hpp"
#include "fcp/planner/b1.hpp"
#include "fcp/planner/b1prime.hpp"
#include "fcp/planner/baselines.hpp"
#include "fcp/planner/errors.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace fcp::planner;

std::vector<std::uint64_t> checked(std::vector<std::uint64_t> ns)
{
    for (std::uint64_t n : ns) {
        fcp::prereg::require_non_test(n);
    }
    return ns;
}

planned_tree gives_a_plan(std::uint64_t, bool, bool)
{
    return {};
}
planned_tree not_written(std::uint64_t, bool, bool)
{
    throw not_implemented("fake");
}
planned_tree too_many_dims(std::uint64_t, bool, bool)
{
    throw unlowerable(v1_limit::dims, "fake");
}
planned_tree undocumented_limit(std::uint64_t, bool, bool)
{
    throw unlowerable(static_cast<v1_limit>(200), "fake");
}
planned_tree bad_request(std::uint64_t, bool, bool)
{
    throw std::invalid_argument("fake");
}
planned_tree broken_invariant(std::uint64_t, bool, bool)
{
    throw std::logic_error("fake");
}
planned_tree not_an_exception(std::uint64_t, bool, bool)
{
    throw 7;
}
// Plans n = 1 mod 3, finds n = 2 mod 3 unlowerable, and is not written for n = 0 mod 3.
planned_tree mixed(std::uint64_t n, bool, bool)
{
    if (n % 3 == 2) {
        throw unlowerable(v1_limit::ops, "fake");
    }
    if (n % 3 == 0) {
        throw not_implemented("fake");
    }
    return {};
}

baseline_tally tally(baseline_fn f, bool pending, const std::vector<std::uint64_t> &ns,
                     std::vector<std::uint64_t> *used = nullptr)
{
    const baseline b{"fake", f, pending};
    return plan_each(b, ns, false, false, [&](std::uint64_t n, const planned_tree &) {
        if (used != nullptr) {
            used->push_back(n);
        }
    });
}

TEST(Baselines, RegistryListsTheModelV1Planners)
{
    const auto all = baselines();
    ASSERT_EQ(all.size(), 3u);
    EXPECT_EQ(all[0].name, "B1prime");
    EXPECT_EQ(all[1].name, "B1");
    EXPECT_EQ(all[2].name, "B0");
    for (const baseline &b : all) {
        EXPECT_NE(b.plan, nullptr) << b.name;
        EXPECT_EQ(&find_baseline(b.name), &b);
    }
    EXPECT_THROW(find_baseline("B2"), std::out_of_range);
    EXPECT_THROW(find_baseline(""), std::out_of_range);
    // Each name calls its own baseline and carries the flag from that baseline's own header, so a
    // swapped entry cannot report one baseline's tally under another's name.
    EXPECT_EQ(find_baseline("B1prime").plan, &b1prime);
    EXPECT_EQ(find_baseline("B1").plan, &b1);
    EXPECT_EQ(find_baseline("B0").plan, &b0);
    EXPECT_EQ(find_baseline("B1prime").pending, kB1primePending);
    EXPECT_EQ(find_baseline("B1").pending, kB1Pending);
    EXPECT_EQ(find_baseline("B0").pending, kB0Pending);
    // Whatever has landed, each entry's flag matches what it does: plan_each fails a pending
    // baseline that plans and a landed one that throws not_implemented. A landed baseline must
    // also plan both lengths, 7-smooth train lengths that v1 can express: ok() alone would pass
    // one that finds every length unlowerable.
    const std::vector<std::uint64_t> ns = checked({10, 64});
    for (const baseline &b : all) {
        const baseline_tally t = plan_each(b, ns, false, false, [](std::uint64_t, const auto &) {});
        EXPECT_TRUE(t.ok()) << t.report();
        EXPECT_EQ(t.pending, b.pending ? ns.size() : 0u) << t.report();
        EXPECT_EQ(t.planned, b.pending ? 0u : ns.size()) << t.report();
    }
}

TEST(Baselines, PlanEachSortsEveryOutcome)
{
    const std::vector<std::uint64_t> ns = checked({1, 2, 3, 4, 5, 6, 7});
    std::vector<std::uint64_t> used;
    baseline_tally t = tally(gives_a_plan, false, ns, &used);
    EXPECT_TRUE(t.ok()) << t.report();
    EXPECT_EQ(t.name, "fake");
    EXPECT_EQ(t.tried, 7u);
    EXPECT_EQ(t.planned, 7u);
    EXPECT_EQ(used, ns);

    used.clear();
    t = tally(gives_a_plan, true, ns, &used); // marked pending, but it plans: a stale flag
    EXPECT_FALSE(t.ok());
    EXPECT_EQ(t.failed, 7u);
    EXPECT_EQ(t.planned, 0u);
    EXPECT_TRUE(used.empty());

    t = tally(not_written, true, ns);
    EXPECT_TRUE(t.ok()) << t.report();
    EXPECT_EQ(t.pending, 7u);
    t = tally(not_written, false, ns);
    EXPECT_FALSE(t.ok());
    EXPECT_EQ(t.failed, 7u);
    EXPECT_EQ(t.pending, 0u);

    // A documented unlowerable is not a failure, so ok() holds with nothing planned: a caller
    // that needs plans checks planned as well.
    for (bool pending : {false, true}) {
        t = tally(too_many_dims, pending, ns);
        EXPECT_TRUE(t.ok()) << t.report();
        EXPECT_EQ(t.unlowerable, 7u);
        EXPECT_EQ(t.planned, 0u);
    }
    for (baseline_fn f : {undocumented_limit, bad_request, broken_invariant, not_an_exception}) {
        for (bool pending : {false, true}) {
            t = tally(f, pending, ns);
            EXPECT_FALSE(t.ok());
            EXPECT_EQ(t.failed, 7u);
            EXPECT_EQ(t.failures.size(), 7u);
            EXPECT_EQ(t.planned + t.unlowerable + t.pending, 0u);
        }
    }

    used.clear();
    t = tally(mixed, false, ns, &used);
    EXPECT_EQ(t.planned, 3u);     // 1, 4, 7
    EXPECT_EQ(t.unlowerable, 2u); // 2, 5
    EXPECT_EQ(t.failed, 2u);      // 3, 6: not written, but not marked pending
    EXPECT_EQ(t.planned + t.unlowerable + t.pending + t.failed, t.tried);
    EXPECT_EQ(used, (std::vector<std::uint64_t>{1, 4, 7}));
    EXPECT_NE(t.report().find("fake: 7 tried, 3 planned, 2 unlowerable, 0 pending, 2 failed"),
              std::string::npos)
        << t.report();
}

TEST(Baselines, PlanEachKeepsTheFirstFailuresAndPassesOnTheCallersErrors)
{
    const std::vector<std::uint64_t> ns =
        checked({1, 2, 3, 4, 5, 6, 7, 10, 11, 12, 16, 19, 23, 24, 25, 26, 27, 31, 33, 35});
    const baseline_tally t = tally(bad_request, false, ns);
    EXPECT_EQ(t.failed, ns.size());
    EXPECT_EQ(t.failures.size(), kMaxFailuresKept);
    EXPECT_NE(t.report().find("and 4 more"), std::string::npos) << t.report();

    const baseline b{"fake", gives_a_plan, false};
    EXPECT_THROW(plan_each(b, ns, true, true,
                           [](std::uint64_t, const planned_tree &) {
                               throw std::runtime_error("the caller's own check");
                           }),
                 std::runtime_error);
}

} // namespace
