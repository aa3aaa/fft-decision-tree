// M2 PR P5 replaces this file with the tests of the Rader lowering. Until then its stub must
// refuse.
#include "fcp/planner/errors.hpp"
#include "fcp/planner/rader.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <fstream>
#include <string>

namespace {

using namespace fcp::planner;

TEST(Scaffold, RaderIsNotImplemented)
{
    constexpr std::uint64_t p = 127; // a train length
    fcp::prereg::require_non_test(p);
    EXPECT_THROW(rader(p, rader_options{}), not_implemented);
    // The ctest fixture planner_corpus_rader wrote this family's corpus: no cases yet.
    std::ifstream index(std::string(FCP_CORPUS_RADER_DIR) + "/index.tsv");
    ASSERT_TRUE(index.good());
    EXPECT_EQ(index.peek(), std::ifstream::traits_type::eof());
}

} // namespace
