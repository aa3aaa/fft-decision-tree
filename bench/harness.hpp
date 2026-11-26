// The timing engine of docs/prereg.md §3: batches, the per-batch and per-round flags, re-runs,
// shuffled rounds and the median T. It times opaque instances, so it knows nothing of plans; the
// caller builds each instance (load the blob, allocate buffers at offsets drawn from the session
// RNG) and frees it after its batch.
#pragma once

#include "rng.hpp"
#include "sysprobe.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace fcp::bench {

// Monotonic ticks (mach_absolute_time) and their length in nanoseconds.
std::uint64_t now_ticks();
double ticks_to_ns(std::uint64_t ticks);

// One prepared candidate. run(ctx) performs one transform. release() frees everything that
// make() allocated.
struct instance {
    void (*run)(void *ctx) = nullptr;
    void *ctx = nullptr;
    std::function<void()> release;
};

// Builds an instance, drawing its buffer offsets from rng.
using factory = std::function<instance(ref::SplitMix64 &rng)>;

struct candidate {
    std::string id;
    factory make;
    std::uint64_t m = 0; // calls per batch, from probe_m; 0 until probed
};

// Prereg flag k is bit k-1.
enum : unsigned {
    kFlagOffPCore = 1u << 0,  // 1: ri_pcycles != ri_cycles
    kFlagFrequency = 1u << 1, // 2: frequency off the preflight sentinel median
    kFlagContext = 1u << 2,   // 3: context switches above c
    kFlagHostLoad = 1u << 3,  // 4: host load above h (a round flag)
    kFlagPageout = 1u << 4,   // 5: host pageouts
    kFlagSentinel = 1u << 5,  // 6: opening sentinel off the preflight median (a round flag)
    kBatchFlags = kFlagOffPCore | kFlagFrequency | kFlagContext | kFlagPageout,
    kRoundFlags = kFlagHostLoad | kFlagSentinel,
};

// Thresholds. Prereg §3: c and h are set at model-v1 from train sessions only, and 2% and 3% may
// be replaced then. These are the M1 values.
struct thresholds {
    double frequency_tol = 0.02;
    double sentinel_tol = 0.03;
    std::uint64_t max_csw = 0;  // c
    double max_host_load = 0.5; // h, in cores
};

struct batch {
    std::uint64_t m = 0;
    std::uint64_t ticks = 0; // the timed calls only
    std::uint64_t cycles = 0, pcycles = 0, instructions = 0, csw = 0, pageouts = 0;
    double frequency_hz = 0; // cycles per second over the counter bracket
    unsigned flags = 0;
    double ns_per_call() const;
};

// Runs inst m times, timed, with the counters bracketing the timed calls: the cheap rusage read
// sits tightly around them and the event counts outside it. No untimed call.
batch time_batch(const instance &inst, std::uint64_t m);

// Smallest power of two m for which one probe batch of inst takes at least min_ns.
std::uint64_t probe_m(const instance &inst, double min_ns = 100e3);

// Spins the calling thread for the given time, so the scheduler moves it to a P-core and the core
// reaches its top frequency before anything is measured (seen: 300 ms is enough on the M4).
void warm_up(double seconds);

// Host load over a window, in cores (prereg §3, flag 4): the busy time summed over all cores,
// less the bench thread's own CPU time, as a fraction of one core's time over the window.
double host_load(const cpu_ticks &begin, const cpu_ticks &end);

// The preflight's reference values: the median over its sentinel batches.
struct reference {
    double frequency_hz = 0;
    double sentinel_ns = 0;
    std::uint64_t sentinel_m = 0;
};

// The flags 1, 2, 3 and 5 of a finished batch.
unsigned batch_flags(const batch &b, const reference &ref, const thresholds &th);

double median(std::vector<double> v);

// One line per batch, in the order run. The harness writes these as the ledger.
struct ledger_row {
    std::uint64_t n = 0;
    int round = 0;     // 0-based
    int round_try = 0; // 0 = first run of the round, 1..3 = re-runs
    std::string id;    // candidate id, or "sentinel"
    int batch_try = 0; // 0 = first run of the batch, 1..3 = re-runs
    batch b;
    bool accepted = false;
};

struct session_config {
    int rounds = 31;
    int max_reruns = 3;
    thresholds th;
    double round_pause_s = 1.0; // before a round re-run; spent spinning, never sleeping
    double load_window_s = 1.0;
};

struct cell {
    std::string id;
    std::uint64_t m = 0;
    std::vector<double> ns; // accepted ns per call, one per round
    bool missing = false;
    double T = 0; // median of ns, when not missing
};

struct length_result {
    std::uint64_t n = 0;
    std::vector<cell> cells; // in the order of the candidates given
    bool all_missing = false;
    int batch_reruns = 0;
    int round_reruns = 0;
    int flagged_after_reruns = 0;
    int batches = 0;
};

// Probes the sentinel's m, then runs `count` sentinel batches (each up to max_reruns re-runs for
// flags 1, 3 and 5) and returns their median frequency and time. ok is false if any batch stays
// flagged, so the preflight fails.
struct sentinel_preflight {
    bool ok = false;
    reference ref;
    std::vector<batch> batches;
};
sentinel_preflight run_sentinel_preflight(candidate &sentinel, ref::SplitMix64 &rng,
                                          const session_config &cfg, int count = 31);

// Times every candidate of one length over cfg.rounds shuffled rounds (prereg §3). Each batch
// builds its candidate, runs one untimed call and the timed batch, and frees it. Candidates whose
// m is 0 are probed first.
length_result run_length(std::uint64_t n, std::vector<candidate> &cands, candidate &sentinel,
                         const reference &ref, const session_config &cfg, ref::SplitMix64 &rng,
                         const std::function<void(const ledger_row &)> &ledger);

// The A/A summary over lengths (bench/aa_main.cpp): a holds a_N = ln T(twin) - ln T(plan) for
// every length with both cells present. The interval is a percentile bootstrap of the mean over
// the lengths: `reps` resamples drawn with SplitMix64(seed).below, the k-th and (reps-k+1)-th
// sorted values with k = reps/40 (2.5% each side). pass is lo >= -bound and hi <= bound.
struct aa_summary {
    std::size_t lengths = 0;
    double mean = 0, mean_abs = 0, max_abs = 0, lo = 0, hi = 0;
    bool pass = false;
};
aa_summary summarise_aa(const std::vector<double> &a, std::uint64_t seed, double bound,
                        int reps = 10000);

// Fisher-Yates with rng.below, the shuffle every seeded order uses.
template <class T> void shuffle(std::vector<T> &v, ref::SplitMix64 &rng)
{
    for (std::size_t i = v.size(); i > 1; --i) {
        std::size_t j = static_cast<std::size_t>(rng.below(i));
        std::swap(v[i - 1], v[j]);
    }
}

} // namespace fcp::bench
