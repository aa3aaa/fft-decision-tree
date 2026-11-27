// The pre-registered lengths (results/prereg/lengths.tsv, docs/prereg.md section 1) as the tests
// see them, and the guard for single-length examples.
//
// docs/prereg.md section 2 (and deviation 1 in docs/prereg-deviations.md): no test case plans,
// runs or otherwise processes a single test length (split testA or testB). Test lengths appear
// only inside large fixed aggregate cases, which print nothing per length. Every other case that
// uses a length calls require_non_test on it.
//
// The table is read once and fails closed: if it cannot be read exactly, the binary aborts, so
// no test length can slip into a case of its own because the table looked empty.
#pragma once

#ifndef FCP_LENGTHS_TSV
#error "prereg_lengths.hpp needs FCP_LENGTHS_TSV, the path of results/prereg/lengths.tsv"
#endif

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <istream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fcp::prereg {

enum class split : std::uint8_t { train, test_a, test_b, stress, unlisted };

// Every listed n and its split.
using length_table = std::map<std::uint64_t, split>;

// The table in lengths.tsv's text, or nullopt unless the text is exactly what the table must be:
// comment lines (#) and blank lines aside, the header "n<TAB>class<TAB>split<TAB>octave", then
// rows whose n is a decimal number, each n once, and whose split is train, testA, testB or
// stress: 406 rows, 238 of them test lengths (as before M2), and per split 160 train, 158 testA,
// 80 testB and 8 stress.
inline std::optional<length_table> parse_lengths(std::istream &in)
{
    length_table out;
    std::string line;
    bool header = false;
    std::size_t rows = 0;
    std::size_t count[4] = {0, 0, 0, 0};
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') {
            continue;
        }
        if (!header) {
            header = line == "n\tclass\tsplit\toctave";
            if (!header) {
                return std::nullopt;
            }
            continue;
        }
        std::istringstream fields(line);
        std::string n, cls, name;
        if (!std::getline(fields, n, '\t') || !std::getline(fields, cls, '\t') ||
            !std::getline(fields, name, '\t') || n.empty() || n.size() > 19 ||
            n.find_first_not_of("0123456789") != std::string::npos) {
            return std::nullopt;
        }
        split s;
        if (name == "train") {
            s = split::train;
        } else if (name == "testA") {
            s = split::test_a;
        } else if (name == "testB") {
            s = split::test_b;
        } else if (name == "stress") {
            s = split::stress;
        } else {
            return std::nullopt;
        }
        if (!out.emplace(std::stoull(n), s).second) {
            return std::nullopt;
        }
        ++rows;
        ++count[static_cast<std::size_t>(s)];
    }
    const std::size_t tests = count[static_cast<std::size_t>(split::test_a)] +
                              count[static_cast<std::size_t>(split::test_b)];
    if (!header || rows != 406 || tests != 238 || count[0] != 160 || count[1] != 158 ||
        count[2] != 80 || count[3] != 8) {
        return std::nullopt;
    }
    return out;
}

// The table from FCP_LENGTHS_TSV. Aborts if it cannot be read.
inline const length_table &lengths()
{
    static const length_table table = [] {
        std::ifstream in(FCP_LENGTHS_TSV);
        std::optional<length_table> t = parse_lengths(in);
        if (!t) {
            std::fprintf(stderr, "prereg_lengths: cannot read the test lengths from %s\n",
                         FCP_LENGTHS_TSV);
            std::abort();
        }
        return std::move(*t);
    }();
    return table;
}

// The pre-registered test lengths (split testA or testB).
inline const std::set<std::uint64_t> &test_lengths()
{
    static const std::set<std::uint64_t> out = [] {
        std::set<std::uint64_t> s;
        for (const auto &[n, sp] : lengths()) {
            if (sp == split::test_a || sp == split::test_b) {
                s.insert(n);
            }
        }
        return s;
    }();
    return out;
}

inline split split_of(std::uint64_t n)
{
    const auto it = lengths().find(n);
    return it == lengths().end() ? split::unlisted : it->second;
}

inline bool is_test_length(std::uint64_t n)
{
    return test_lengths().count(n) != 0;
}

// For a case that uses n on its own: throws std::logic_error if n is a test length.
inline void require_non_test(std::uint64_t n)
{
    if (is_test_length(n)) {
        throw std::logic_error("prereg: " + std::to_string(n) +
                               " is a test length, which no case may use on its own "
                               "(docs/prereg.md section 2)");
    }
}

// The n in [lo, hi] with split s, ascending. For split::unlisted this walks the whole range.
inline std::vector<std::uint64_t> lengths_in(std::uint64_t lo, std::uint64_t hi, split s)
{
    std::vector<std::uint64_t> out;
    if (lo > hi) {
        return out;
    }
    if (s != split::unlisted) {
        for (auto it = lengths().lower_bound(lo); it != lengths().end() && it->first <= hi; ++it) {
            if (it->second == s) {
                out.push_back(it->first);
            }
        }
        return out;
    }
    for (std::uint64_t n = lo;; ++n) {
        if (lengths().count(n) == 0) {
            out.push_back(n);
        }
        if (n == hi) {
            break;
        }
    }
    return out;
}

} // namespace fcp::prereg
