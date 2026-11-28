// M2 PR P10 replaces this file with the tests of B1'. Until then it is pending and its stub
// must refuse.
#include "fcp/planner/b1prime.hpp"
#include "fcp/planner/baselines.hpp"
#include "fcp/planner/errors.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstdint>

namespace {

using namespace fcp::planner;

TEST(Scaffold, B1primeIsNotImplemented)
{
    EXPECT_TRUE(kB1primePending);
    EXPECT_TRUE(find_baseline("B1prime").pending);
    constexpr std::uint64_t n = 64; // a train length
    fcp::prereg::require_non_test(n);
    EXPECT_THROW(b1prime(n, false, false), not_implemented);
    EXPECT_THROW(b1prime(n, true, true), not_implemented);
}

} // namespace
