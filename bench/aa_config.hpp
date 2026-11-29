// fcp_aa's fixed values and the pure functions its start uses (bench/aa_main.cpp). They live in
// the bench library so that the tests can pin them without running fcp_aa.
#pragma once

#include "harness.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace fcp::bench::aa {

inline constexpr std::uint64_t kDefaultSeed = 0x4643504141545731ULL;   // 'FCPAATW1'
inline constexpr std::uint64_t kBootstrapSeed = 0x4643504141425331ULL; // 'FCPAABS1'
inline constexpr int kBootstrapReps = 10000;
inline constexpr std::uint64_t kSentinelN = 1024; // a train length
inline constexpr double kBound = 0.01;
inline constexpr int kRefBatches = 31;   // the preflight's sentinel batches (docs/prereg.md §3)
inline constexpr double kRefWarmS = 0.3; // the spin before them, in fcp_aa's main
// The reference-frequency guard: the preflight's median frequency must lie within
// kRefFrequencyTol of kRefFrequencyHz, the top P-core level measured in train sessions.
inline constexpr double kRefFrequencyHz = 4.415e9;
inline constexpr double kRefFrequencyTol = 0.01;

// What one run of fcp_aa sets from its command line and its lengths.
struct run_settings {
    std::uint64_t seed = kDefaultSeed;
    double max_load15 = 1.0;
    std::size_t lengths = 0;
    std::string lengths_sha256;
};

using key_values = std::vector<std::pair<std::string, std::string>>;

// Every value in force (docs/prereg.md §3: every start record prints them), in a fixed order:
// the thresholds and the session's pauses from cfg, the rules deviation 4 records, fcp_aa's own
// constants, and what run sets. The sentinel's m and the two reference values are measured, so
// fcp_aa prints them after the preflight instead.
key_values values_in_force(const session_config &cfg, const run_settings &run);

// stdout's line of the values in force: "values ", then each "key value", separated by "; ".
std::string values_line(const key_values &kv);

// Deviation 4's guard on the preflight's reference frequency: false when
// |frequency_hz / nominal_hz - 1| > tol, and when frequency_hz is not above 0 (NaN included), so
// a reference taken partly at the low clock never starts a session.
bool ref_frequency_ok(double frequency_hz, double nominal_hz = kRefFrequencyHz,
                      double tol = kRefFrequencyTol);

} // namespace fcp::bench::aa
