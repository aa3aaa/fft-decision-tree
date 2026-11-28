// M2 PR P1 replaces this file with the tests of the direct DFT plan. Until then its stub must
// refuse.
#include "fcp/planner/direct.hpp"
#include "fcp/planner/errors.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstdint>

namespace {

using namespace fcp::planner;

TEST(Scaffold, DirectIsNotImplemented)
{
    constexpr std::uint64_t n = 33; // a train length
    fcp::prereg::require_non_test(n);
    EXPECT_THROW(direct(n, false, false), not_implemented);
}

} // namespace
