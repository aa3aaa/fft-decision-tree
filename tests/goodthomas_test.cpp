// M2 PR P4 replaces this file with the tests of the Good-Thomas lowerings. Until then its stub must
// refuse.
#include "fcp/planner/errors.hpp"
#include "fcp/planner/goodthomas.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <fstream>
#include <string>

namespace {

using namespace fcp::planner;

TEST(Scaffold, GoodThomasIsNotImplemented)
{
    fcp::prereg::require_non_test(3 * 11);  // a train length
    fcp::prereg::require_non_test(7 * 100); // an unlisted length
    EXPECT_THROW(good_thomas(3, 11, gt_variant::scratch, false, false), not_implemented);
    EXPECT_THROW(good_thomas_ct(7, 4, 25, false, false), not_implemented);
    // The ctest fixture planner_corpus_goodthomas wrote this family's corpus: no cases yet.
    std::ifstream index(std::string(FCP_CORPUS_GOODTHOMAS_DIR) + "/index.tsv");
    ASSERT_TRUE(index.good());
    EXPECT_EQ(index.peek(), std::ifstream::traits_type::eof());
}

} // namespace
