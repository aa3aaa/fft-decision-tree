// M2 PR P7 replaces this file with the tests of the lowering of whole trees. Until then its stub
// must refuse.
#include "fcp/planner/compose.hpp"
#include "fcp/planner/errors.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstdint>

namespace {

using namespace fcp::planner;

TEST(Scaffold, ComposeIsNotImplemented)
{
    tree t;
    t.n = 2; // an unlisted length
    fcp::prereg::require_non_test(t.n);
    EXPECT_THROW(lower(t, false, false), not_implemented);
    EXPECT_THROW(lowerable(t), not_implemented);
}

} // namespace
