// M2 PR P8 replaces this file with the tests of the exact op counts. Until then its stub must
// refuse.
#include "fcp/planner/counts.hpp"
#include "fcp/planner/errors.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstdint>

namespace {

using namespace fcp::planner;

TEST(Scaffold, CountsIsNotImplemented)
{
    EXPECT_THROW(op_counts(fcp::format::plan{}), not_implemented);
}

} // namespace
