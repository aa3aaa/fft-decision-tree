// M2 PR P14 replaces this file with the tests of B0. Until then it is pending and its stub
// must refuse.
#include "fcp/planner/b0.hpp"
#include "fcp/planner/baselines.hpp"
#include "fcp/planner/errors.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstdint>

namespace {

using namespace fcp::planner;

TEST(Scaffold, B0IsNotImplemented)
{
    EXPECT_TRUE(kB0Pending);
    EXPECT_TRUE(find_baseline("B0").pending);
    constexpr std::uint64_t n = 64; // a train length
    fcp::prereg::require_non_test(n);
    EXPECT_THROW(b0(n, false, false), not_implemented);
    EXPECT_THROW(b0(n, true, true), not_implemented);
}

} // namespace
