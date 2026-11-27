// The tests' reading of the pre-registered lengths (tests/prereg_lengths.hpp). These cases look
// lengths up in the table and plan nothing.
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {

using namespace fcp::prereg;

std::string table_text()
{
    std::ifstream in(FCP_LENGTHS_TSV);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// The text with the first occurrence of `from` replaced by `to`; fails the test if there is none.
std::string replaced(std::string text, const std::string &from, const std::string &to)
{
    const std::size_t at = text.find(from);
    EXPECT_NE(at, std::string::npos) << from;
    if (at != std::string::npos) {
        text.replace(at, from.size(), to);
    }
    return text;
}

bool parses(const std::string &text)
{
    std::istringstream in(text);
    return parse_lengths(in).has_value();
}

// In [2, 4096]: 122 test lengths (82 testA, 40 testB), 81 train, 6 stress and 3886 unlisted, as
// counted from lengths.tsv by an independent script. A reader that skipped the split column
// would count every listed length as a test length (209), and the null controls below fail a
// reader that skips the header check or accepts an unknown split.
TEST(PreregLengths, CountsInTwoTo4096)
{
    EXPECT_EQ(lengths_in(2, 4096, split::test_a).size(), 82u);
    EXPECT_EQ(lengths_in(2, 4096, split::test_b).size(), 40u);
    EXPECT_EQ(lengths_in(2, 4096, split::train).size(), 81u);
    EXPECT_EQ(lengths_in(2, 4096, split::stress).size(), 6u);
    EXPECT_EQ(lengths_in(2, 4096, split::unlisted).size(), 3886u);
    std::size_t tests = 0;
    std::size_t mismatched = 0;
    for (std::uint64_t n = 2; n <= 4096; ++n) {
        const split s = split_of(n);
        tests += is_test_length(n) ? 1u : 0u;
        mismatched += is_test_length(n) == (s == split::test_a || s == split::test_b) ? 0u : 1u;
    }
    EXPECT_EQ(tests, 122u);
    EXPECT_EQ(mismatched, 0u);
    EXPECT_EQ(test_lengths().size(), 238u);
    EXPECT_EQ(lengths().size(), 406u);
    EXPECT_TRUE(lengths_in(5, 4, split::train).empty());

    // Null controls on copies of the table: the reader takes the file itself and refuses each
    // edit.
    const std::string text = table_text();
    const std::string header = "n\tclass\tsplit\toctave\n";
    EXPECT_TRUE(parses(text));
    EXPECT_FALSE(parses(replaced(text, header, "")));
    EXPECT_FALSE(parses(replaced(text, header, "n\tsplit\tclass\toctave\n")));
    EXPECT_FALSE(parses(replaced(text, "\ttrain\t", "\tTrain\t")));
    EXPECT_FALSE(parses(replaced(text, "\ttrain\t", "\ttestA\t")));
    EXPECT_FALSE(parses(replaced(text, "\ttestB\t", "\ttestA\t")));
    EXPECT_FALSE(parses(replaced(text, "\ttestA\t", "\tstress\t")));
    EXPECT_FALSE(parses(""));
}

// 97 is a test length (testB) and 98 is not listed; checked against lengths.tsv by script first.
TEST(PreregLengths, RequireNonTestThrows)
{
    EXPECT_EQ(split_of(97), split::test_b);
    EXPECT_TRUE(is_test_length(97));
    EXPECT_THROW(require_non_test(97), std::logic_error);
    EXPECT_EQ(split_of(98), split::unlisted);
    EXPECT_FALSE(is_test_length(98));
    EXPECT_NO_THROW(require_non_test(98));
    EXPECT_EQ(split_of(64), split::train);
    EXPECT_NO_THROW(require_non_test(64));
    EXPECT_EQ(split_of(4097), split::stress);
    EXPECT_NO_THROW(require_non_test(4097));
    EXPECT_EQ(split_of(9), split::test_a);
    EXPECT_THROW(require_non_test(9), std::logic_error);
}

} // namespace
