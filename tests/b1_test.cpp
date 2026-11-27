// M2 PR P13 replaces this file with the tests of B1. Until then it is pending and its stub
// must refuse.
#include "fcp/planner/b1.hpp"
#include "fcp/planner/baselines.hpp"
#include "fcp/planner/errors.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstdint>

namespace {

using namespace fcp::planner;

TEST(Scaffold, B1IsNotImplemented)
{
    EXPECT_TRUE(kB1Pending);
    EXPECT_TRUE(find_baseline("B1").pending);
    constexpr std::uint64_t n = 64; // a train length
    fcp::prereg::require_non_test(n);
    EXPECT_THROW(b1(n, false, false), not_implemented);
    EXPECT_THROW(b1(n, true, true), not_implemented);
}

} // namespace
