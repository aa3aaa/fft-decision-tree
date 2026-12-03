// What the tests of the baselines (b1prime_test.cpp, b1_test.cpp, b0_test.cpp) share: how an
// aggregate case counts what went wrong without naming a length, and the case that plans every
// pre-registered length.
#pragma once

#include "check_plan.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/baselines.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/tree.hpp"
#include "plan_runner.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace fcp::test {

// 1 if f returns false or throws, else 0. It drops the message, which may name a test length.
inline std::size_t fails(const std::function<bool()> &f)
{
    try {
        return f() ? 0 : 1;
    } catch (const std::exception &) {
        return 1;
    }
}

// The same for a whole case that checks as it goes.
inline void quietly(const std::function<void()> &body)
{
    const std::size_t threw = fails([&] {
        body();
        return true;
    });
    EXPECT_EQ(threw, 0u) << "an exception";
}

// A tree's text without its recorded K.
inline std::string text_without_k(const planner::tree &t)
{
    const std::string text = planner::to_text(t);
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 3, " K=") == 0) {
            i = std::min(text.find_first_not_of("0123456789", i + 3), text.size());
        }
        if (i < text.size()) {
            out += text[i];
        }
    }
    return out;
}

// Whether every pre-registered length's tree has a plan, in and out of place: by arithmetic on the
// trees, no plan is built.
inline void
every_prereg_length_is_lowerable(const std::function<planner::tree(std::uint64_t)> &tree_of)
{
    std::size_t lengths = 0;
    std::size_t without_plan = 0;
    for (const auto &row : prereg::lengths()) {
        ++lengths;
        without_plan += fails([&] {
            const planner::tree t = tree_of(row.first);
            return planner::lowerable(t, false) && planner::lowerable(t, true);
        });
    }
    EXPECT_EQ(lengths, 406u);
    EXPECT_EQ(without_plan, 0u);
}

// One length that is not a test length, in the four modes: the baseline plans its own tree, and the
// plan loads with that length, direction and placement.
inline void plans_in_every_mode(std::string_view baseline, std::uint64_t n, const planner::tree &t)
{
    prereg::require_non_test(n);
    for (const bool inverse : {false, true}) {
        for (const bool in_place : {false, true}) {
            const planner::planned_tree p =
                planner::find_baseline(baseline).plan(n, inverse, in_place);
            EXPECT_EQ(p.chosen, t) << n;
            const loaded_plan plan(format::serialize(p.plan));
            EXPECT_EQ(load_error(plan, n, inverse, in_place), "") << n;
        }
    }
}

// Plans and loads every fourth of the 406 lengths, ascending, from the one at `part` (0 to 3):
// small and large ones alike, so that each part is a large aggregate of its own. Planning only.
inline void plans_prereg_lengths(std::string_view baseline, unsigned part, std::size_t lengths,
                                 std::size_t test_lengths)
{
    std::vector<std::uint64_t> ns;
    std::size_t tests = 0;
    std::size_t position = 0;
    for (const auto &row : prereg::lengths()) {
        if (position++ % 4 == part) {
            ns.push_back(row.first);
            tests += prereg::is_test_length(row.first) ? 1 : 0;
        }
    }
    ASSERT_EQ(ns.size(), lengths);
    ASSERT_EQ(tests, test_lengths);
    std::size_t not_loaded = 0;
    const bool inverse = (part & 1) != 0;
    const bool in_place = (part & 2) != 0;
    const auto load = [&](std::uint64_t n, const planner::planned_tree &p) {
        not_loaded += fails([&] {
            const loaded_plan plan(format::serialize(p.plan));
            return load_error(plan, n, inverse, in_place).empty();
        });
    };
    const planner::baseline_tally t =
        planner::plan_each(planner::find_baseline(baseline), ns, inverse, in_place, load);
    // Not t.report(), which names the lengths that failed.
    EXPECT_EQ(t.tried, lengths);
    EXPECT_EQ(t.planned, t.tried);
    EXPECT_EQ(t.unlowerable, 0u);
    EXPECT_EQ(t.pending, 0u);
    EXPECT_EQ(t.failed, 0u);
    EXPECT_EQ(not_loaded, 0u);
}

} // namespace fcp::test
