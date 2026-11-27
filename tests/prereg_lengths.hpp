// The pre-registered lengths (results/prereg/lengths.tsv, docs/prereg.md section 1) as the tests
// see them, and the guard for single-length examples. A skeleton: the reader moves here from
// tests/accuracy_test.cpp in this PR's next commit.
#pragma once

#ifndef FCP_LENGTHS_TSV
#error "prereg_lengths.hpp needs FCP_LENGTHS_TSV, the path of results/prereg/lengths.tsv"
#endif

#include <cstdint>
#include <istream>
#include <map>
#include <optional>
#include <set>
#include <vector>

namespace fcp::prereg {

enum class split : std::uint8_t { train, test_a, test_b, stress, unlisted };

using length_table = std::map<std::uint64_t, split>;

inline std::optional<length_table> parse_lengths(std::istream &)
{
    return std::nullopt;
}

inline const length_table &lengths()
{
    static const length_table table;
    return table;
}

inline const std::set<std::uint64_t> &test_lengths()
{
    static const std::set<std::uint64_t> out;
    return out;
}

inline split split_of(std::uint64_t)
{
    return split::unlisted;
}

inline bool is_test_length(std::uint64_t)
{
    return false;
}

inline void require_non_test(std::uint64_t) {}

inline std::vector<std::uint64_t> lengths_in(std::uint64_t, std::uint64_t, split)
{
    return {};
}

} // namespace fcp::prereg
