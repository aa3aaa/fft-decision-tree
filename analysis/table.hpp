// What the analyses of docs/prereg.md sections 5 and 6 share: the tab-separated tables they read,
// numbers printed so they read back exactly, the classes, and the class-stratified bootstrap of
// section 5. Frozen at model-v1 with the rest of analysis/.
#pragma once

#include "rng.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <istream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fcp::analysis {

inline constexpr std::uint64_t kBootstrapSeed = 0x4643504253545231ULL; // 'FCPBSTR1'
inline constexpr int kReplicates = 10000;

// The classes in the bootstrap's order (docs/prereg.md section 5).
inline constexpr std::array<std::string_view, 6> kClasses{
    "pow2", "smooth", "coprime", "prime_smooth", "prime_rough", "large_pf"};

// Throws std::invalid_argument("analysis: " + what).
[[noreturn]] void refuse(const std::string &what);

// The index of cls in kClasses; refuse() for any other.
std::size_t class_index(const std::string &cls);

// A table's rows: '#' lines and blank lines skipped, the first other line equal to `header`, each
// later line split at tabs into exactly as many fields, with its line number. refuse() otherwise.
std::vector<std::pair<std::size_t, std::vector<std::string>>>
table_rows(std::istream &in, const std::vector<std::string> &header);

// A decimal n (at most 19 digits), or a finite number; refuse() naming the line otherwise.
std::uint64_t parse_n(const std::string &s, std::size_t line);
double parse_real(const std::string &s, std::size_t line);

// %.17g (reads back to the same double) and %.6g.
std::string g17(double v);
std::string g6(double v);

// The replicate values the prereg names, sorted ascending: the 500th, the 9,501st, the 250th and
// the 9,751st (with 10,000 replicates; in general the (k/20)th, (19k/20 + 1)th, (k/40)th and
// (39k/40 + 1)th of k).
struct quantiles {
    double lower = 0;  // one-sided 95% lower bound
    double upper = 0;  // one-sided 95% upper bound
    double two_lo = 0; // two-sided 95% interval
    double two_hi = 0;
};

// The quantiles of v, which it sorts; refuse() unless v's size is a positive multiple of 40.
quantiles quantiles_of(std::vector<double> &v);

// Refuse a replicate count that is not a positive multiple of 40.
void check_replicates(int replicates);

// One class-stratified resample of section 5: for each class in kClasses' order, n_c draws of
// rng.below(n_c) into that class's members (which the caller sorts by n), appended to `out` in
// draw order.
template <class Row>
void resample(ref::SplitMix64 &rng,
              const std::array<std::vector<const Row *>, kClasses.size()> &by_class,
              std::vector<const Row *> &out)
{
    out.clear();
    for (const std::vector<const Row *> &members : by_class) {
        const std::uint64_t nc = members.size();
        for (std::uint64_t k = 0; k < nc; ++k) {
            out.push_back(members[static_cast<std::size_t>(rng.below(nc))]);
        }
    }
}

// "S1" for session 0 of set S, and so on.
std::string session_name(char set, std::size_t s);

// Test-B's results are also given without these lengths: "n8" is N = 8, whose times were seen
// before the prereg (its section 2), and "root18" the 18 whose root candidates E0 times (deviation
// 10). Throws std::invalid_argument for another name.
std::vector<std::uint64_t> left_out_of_b(std::string_view name);

} // namespace fcp::analysis
