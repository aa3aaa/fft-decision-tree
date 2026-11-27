// M2 PR P3 replaces this file with the tests of the plan-tree IR. Until then its stub must refuse.
#include "fcp/planner/errors.hpp"
#include "fcp/planner/tree.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstdint>

namespace {

using namespace fcp::planner;

TEST(Scaffold, TreeIsNotImplemented)
{
    tree t; // a codelet of length 1, an unlisted length
    fcp::prereg::require_non_test(t.n);
    EXPECT_THROW(to_text(t), not_implemented);
    EXPECT_THROW(from_text("codelet 2"), not_implemented);
    EXPECT_THROW(accuracy_depth(t), not_implemented);
}

} // namespace
