// M2 PR P3 replaces this file with the tests of the IR validator. Until then its stub must refuse.
#include "fcp/planner/errors.hpp"
#include "fcp/planner/validate.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstdint>

namespace {

using namespace fcp::planner;

TEST(Scaffold, ValidateIsNotImplemented)
{
    const tree t; // a codelet of length 1, an unlisted length
    fcp::prereg::require_non_test(t.n);
    EXPECT_THROW(validate_tree(t), not_implemented);
    EXPECT_THROW(validate(t, fcp::format::plan{}, false, false), not_implemented);
}

} // namespace
