// M2 PR P6 replaces this file with the tests of the Bluestein lowering. Until then its stub must
// refuse.
#include "fcp/planner/bluestein.hpp"
#include "fcp/planner/errors.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <fstream>
#include <string>

namespace {

using namespace fcp::planner;

TEST(Scaffold, BluesteinIsNotImplemented)
{
    constexpr std::uint64_t n = 127; // a train length
    fcp::prereg::require_non_test(n);
    EXPECT_THROW(bluestein(n, 0, false, false), not_implemented);
    // The ctest fixture planner_corpus_bluestein wrote this family's corpus: no cases yet.
    std::ifstream index(std::string(FCP_CORPUS_BLUESTEIN_DIR) + "/index.tsv");
    ASSERT_TRUE(index.good());
    EXPECT_EQ(index.peek(), std::ifstream::traits_type::eof());
}

} // namespace
