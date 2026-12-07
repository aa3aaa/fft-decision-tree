// The M4 gate (docs/prereg.md section 5; docs/gate.md): from the times of S1, S2 and S3, the gate
// set, the log ratios r and the A/A null a, the class-stratified bootstrap of Δ = D - M, and the
// verdict. Frozen at model-v1 with the rest of analysis/. analysis/bootstrap.py is a separate
// implementation of the bootstrap in stdlib Python, which CI holds this one to (fixture 3).
//
// Plain arithmetic in a fixed order: every mean is a sum in the order the rows (or the draws) come,
// divided by their number, so the Python implementation gets the same doubles.
#pragma once

#include <array>
#include <cstdint>
#include <istream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace fcp::analysis {

inline constexpr std::uint64_t kBootstrapSeed = 0x4643504253545231ULL; // 'FCPBSTR1'
inline constexpr int kReplicates = 10000;
inline constexpr int kFits = 3;
inline constexpr int kSessions = 3;

// The classes in the bootstrap's order (docs/prereg.md section 5).
inline constexpr std::array<std::string_view, 6> kClasses{
    "pow2", "smooth", "coprime", "prime_smooth", "prime_rough", "large_pf"};
inline constexpr std::array<std::string_view, kSessions> kSessionNames{"S1", "S2", "S3"};

// The seven candidates the gate reads, in the times table's column order.
enum candidate : std::uint8_t { b1fit_1, b1fit_2, b1fit_3, b2_1, b2_2, b2_3, twin, kCandidates };
inline constexpr std::array<std::string_view, kCandidates> kCandidateNames{
    "b1fit_1", "b1fit_2", "b1fit_3", "b2_1", "b2_2", "b2_3", "twin"};

// One length of the gate set: its log ratios r[s][f] = ln T_s(B1′-fit_f) - ln T_s(B2_f) and its
// null a[s] = ln T_s(twin) - ln T_s(B2_1), s and f from 0.
struct gate_row {
    std::uint64_t n = 0;
    std::string cls;
    std::array<double, kSessions> a{};
    std::array<std::array<double, kFits>, kSessions> r{};
};

// The replicate values the prereg names, sorted ascending: the 500th, the 9,501st, the 250th and
// the 9,751st (with 10,000 replicates; in general the (k/20)th, (19k/20 + 1)th, (k/40)th and
// (39k/40 + 1)th of k).
struct quantiles {
    double lower = 0;  // one-sided 95% lower bound
    double upper = 0;  // one-sided 95% upper bound
    double two_lo = 0; // two-sided 95% interval
    double two_hi = 0;
};

struct gate_stats {
    std::size_t lengths = 0;
    std::map<std::string, std::size_t> per_class; // the gate set's lengths by class
    std::array<std::array<double, kFits>, kSessions> D{};
    std::array<double, kSessions> M{};
    std::array<std::array<double, kFits>, kSessions> delta{};
    std::array<std::array<quantiles, kFits>, kSessions> delta_q{};
    // Every lower bound above 0 (strictly), and a non-empty gate set.
    bool pass = false;
};

// The statistics of the rows and their bootstrap: SplitMix64(kBootstrapSeed), `replicates`
// replicates (a multiple of 40), each drawing, for each class in kClasses' order, n_c indices
// with below(n_c) into that class's n_c rows sorted by n ascending; Δ of each fit and session on
// that one resample. Throws std::invalid_argument for a class outside kClasses, a repeated n or a
// replicate count that is not a positive multiple of 40.
gate_stats gate(const std::vector<gate_row> &rows, int replicates = kReplicates);

// The times table (docs/gate.md): per (n, session) the seven candidates' T in ns, NA when the cell
// is missing.
struct time_row {
    std::uint64_t n = 0;
    std::string cls;
    int session = 0;                     // 0 to 2
    std::array<double, kCandidates> T{}; // NaN when missing
};

// Why a length is not in the gate set.
struct dropped {
    std::uint64_t n = 0;
    std::string cls;
    std::string reason; // "accuracy" or another reason given, or "missing in S2" and the like
    // ln T_s(B1′-fit_1) - ln T_s(B2_1) in each session where both are present (prereg section 5),
    // NaN where not.
    std::array<double, kSessions> r1{};
};

struct gate_set {
    std::vector<gate_row> rows; // ascending n
    std::vector<dropped> out;   // ascending n
};

// The gate set: the lengths whose seven cells are present in all three sessions and that are not
// in `excluded` (n -> reason: an accuracy failure of B1′-fit_1..3 or B2_1..3, from
// accuracy-model-v1.tsv, or a planner with no plan). Throws std::invalid_argument for a length
// given twice in a session, a length whose class differs between rows, or a T that is neither
// missing nor a finite number above 0.
gate_set gate_set_of(const std::vector<time_row> &times,
                     const std::map<std::uint64_t, std::string> &excluded = {});

// The tables as text. Each starts with '#' comment lines or none, then the header, then rows.
// times: n, class, session (S1 to S3), then kCandidateNames, T in ns or NA.
// ra:    n, class, a_S1..a_S3, then r_S<s>_<f> for s = 1..3 and f = 1..3, session-major.
// excluded: n, reason.
// Throws std::invalid_argument naming the line for anything else.
std::vector<time_row> parse_times(std::istream &in);
std::vector<gate_row> parse_ra(std::istream &in);
std::map<std::uint64_t, std::string> parse_excluded(std::istream &in);

// The report: the gate set's size by class, the lengths left out by reason with their r1, the
// point values, every Δ's quantiles, and the verdict on the last line ("gate pass" or
// "gate fail").
std::string report(const gate_set &set, const gate_stats &st);

// One line per session and fit: "S<s> <f> lower upper two_lo two_hi", each with 17 significant
// digits, the form analysis/bootstrap.py compares.
std::string quantile_lines(const gate_stats &st);

} // namespace fcp::analysis
