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
// Ticks the Mac has slept since it started: now_ticks() stops in sleep, mach_continuous_time()
// does not.
std::uint64_t asleep_ticks();

// One prepared candidate. run(ctx) performs one transform. release() frees everything that
// make() allocated. layout describes where make() put the instance's memory (plan_instance.hpp
// gives the format); empty when the factory records none.
struct instance {
    void (*run)(void *ctx) = nullptr;
    void *ctx = nullptr;
    std::function<void()> release;
    std::string layout{}; // {}: brace initialisers may leave it out (-Wmissing-field-initializers)
};

// Builds an instance, drawing its buffer offsets from rng.
using factory = std::function<instance(ref::SplitMix64 &rng)>;

struct candidate {
    std::string id;
    factory make;
    std::uint64_t m = 0; // calls per batch, from probe_after_pause; 0 until probed
};

// Prereg flag k is bit k-1.
enum : unsigned {
    kFlagOffPCore = 1u << 0,  // 1: ri_pcycles != ri_cycles, or the counters could not be read
    kFlagFrequency = 1u << 1, // 2: frequency off the preflight sentinel median
    kFlagContext = 1u << 2,   // 3: context switches above c
    kFlagHostLoad = 1u << 3,  // 4: host load above h (a round flag)
    kFlagPageout = 1u << 4,   // 5: host pageouts
    kFlagSentinel = 1u << 5,  // 6: opening sentinel off the preflight median (a round flag)
    kBatchFlags = kFlagOffPCore | kFlagFrequency | kFlagContext | kFlagPageout,
    kRoundFlags = kFlagHostLoad | kFlagSentinel,
};

// Thresholds. Prereg §3: c and h are set at model-v1 from train sessions only, and 2% and 3% may
// be replaced then. Both replaced under docs/prereg.md §3 line 257, from train sessions only: flag
// 6's 3% became 6% with deviation 4 (after A/A runs 3-5 and clock-diag-1), and on 16 Dec both
// became 10% after Stage B's run 1 (docs/stage-b.md section 8), where the plans with the most
// memory traffic ran at the P-core's lower clock level, 0.916 to 0.921 of the reference, in every
// round. Fixed at model-v1. Both comparisons are strict (>).
struct thresholds {
    double frequency_tol = 0.10;
    double sentinel_tol = 0.10;
    std::uint64_t max_csw = 0;  // c
    double max_host_load = 0.5; // h, in cores
};

struct batch {
    std::uint64_t m = 0;
    std::uint64_t ticks = 0; // the timed calls only
    std::uint64_t cycles = 0, pcycles = 0, instructions = 0, csw = 0, pageouts = 0;
    double frequency_hz = 0; // cycles per second over the counter bracket
    bool counters_ok = true; // false if a counter read failed or no cycle was counted: flag 1
    unsigned flags = 0;
    // For the ledger, set by build_and_time outside the timed calls: the spin before them as the
    // clock measured it, in us (0 when none ran; deviation 4), and the instance's layout.
    double pause_us = 0;
    std::string layout;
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

// Flag 6's rule for a batch-clean opening sentinel: |ns - ref_ns| > tol * ref_ns, strictly. It
// mirrors clockdiag::sentinel_off; the harness does not depend on clockdiag.
bool sentinel_off(double ns, double ref_ns, double tol);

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
    // Deviation 4: a spin between the untimed call and each timed batch, and one per probe before
    // its first doubling. 0 turns either off (the tests, and fcp_clockdiag's std reference);
    // fcp_aa never does.
    double batch_pause_s = 0.1;
    double probe_pause_s = 0.1;
    double probe_min_ns = 100e3; // §3: the smallest batch a probe accepts
    // Deviation 12, set by fcp_slot only: a candidate whose cell is already missing (a kept round
    // left it flagged after its re-runs) is not timed again at this length. Off, every candidate
    // runs in every round, as §3 says.
    bool stop_missing = false;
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
    int flagged_after_reruns = 0; // candidate batches only
    int batches = 0;
    // Void rule (b) as deviation 4 defines it: one logical batch per round try and candidate, the
    // sentinel included, in every round try, kept or re-run; a logical batch is still flagged
    // when its last try carries flag 1, 2, 3 or 5. The probes are not counted.
    int logical_batches = 0;
    int sentinel_flagged_after_reruns = 0; // opening sentinels; flagged_after_reruns has the rest
    // With session_config::stop_missing, the candidates' logical batches that did not run: one per
    // round try and stopped candidate, and one per candidate of each round left once all have
    // stopped. They are in none of the counts above.
    int batches_not_run = 0;
};

// What the harness's runners call for timing, spinning, the clock and the CPU counters, so that
// the tests can drive them with fakes and time nothing. ticks_to_ns is not injected. It mirrors
// clockdiag::env; the harness does not depend on clockdiag.
struct bench_env {
    std::function<batch(const instance &, std::uint64_t)> time = time_batch;
    std::function<void(double)> spin = warm_up;
    std::function<std::uint64_t()> now = now_ticks;
    std::function<cpu_ticks()> cpu = read_cpu_ticks;
};

// One batch, as §3 (Memory) and deviation 4 lay it out: make, the untimed call of the same
// candidate, a spin of cfg.batch_pause_s when it is above 0, c.m timed calls, release. Every
// batch the harness times as data is built here: the preflight's, the opening sentinels', the
// candidates' and every batch re-run. The in-context timer of B3m and B4 (M4) is to build its 3
// batches here too.
batch build_and_time(const candidate &c, ref::SplitMix64 &rng, const session_config &cfg,
                     const bench_env &e);

// The probe of §3 (Unit), which is not data: make, the untimed call, one spin of
// cfg.probe_pause_s when it is above 0, then timed batches of m = 1, 2, 4, ... back to back until
// one takes at least cfg.probe_min_ns, then release. Returns that m (0 if none does).
//
// §3 also says the probe "is recorded in the ledger". sink, when set, gets every doubling's batch,
// with the doubling's index from 0 (so m = 2^doubling), the spin before the first doubling in its
// pause_us, and the instance's layout. A ledger writes these as rows with round kProbeRound,
// round_try 0, batch_try the doubling and accepted false, and prints the round as "probe".
inline constexpr int kProbeRound = -1;
using probe_sink = std::function<void(int doubling, const batch &b)>;
std::uint64_t probe_after_pause(const candidate &c, ref::SplitMix64 &rng, const session_config &cfg,
                                const bench_env &e = bench_env{}, const probe_sink &sink = {});

// The ledger row of a probe's doubling, as above.
ledger_row probe_row(std::uint64_t n, const std::string &id, int doubling, const batch &b);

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
sentinel_preflight run_sentinel_preflight(candidate &sentinel, ref::SplitMix64 &rng,
                                          const session_config &cfg, const bench_env &e,
                                          int count = 31);

// Times every candidate of one length over cfg.rounds shuffled rounds (prereg §3). Each batch is
// built by build_and_time. Candidates whose m is 0 are probed first, and their probes' batches go
// to the ledger as probe_row gives them. With cfg.stop_missing a candidate whose cell is missing
// leaves the rounds that follow, and the length ends once every candidate has.
length_result run_length(std::uint64_t n, std::vector<candidate> &cands, candidate &sentinel,
                         const reference &ref, const session_config &cfg, ref::SplitMix64 &rng,
                         const std::function<void(const ledger_row &)> &ledger);
length_result run_length(std::uint64_t n, std::vector<candidate> &cands, candidate &sentinel,
                         const reference &ref, const session_config &cfg, ref::SplitMix64 &rng,
                         const std::function<void(const ledger_row &)> &ledger, const bench_env &e);

// The A/A summary over lengths (bench/aa_main.cpp): a holds a_N = ln T(twin) - ln T(plan) for
// every length with both cells present. Both intervals are percentile bootstraps over the
// lengths from the same `reps` resamples, drawn with SplitMix64(seed).below: the k-th and
// (reps-k+1)-th sorted values with k = reps/40 (2.5% each side). [lo, hi] is the interval of the
// mean of a_N (bias), [abs_lo, abs_hi] that of the mean of |a_N| (the A/A floor M_s of
// docs/prereg.md section 5). The plan and its twin are exchangeable, so the signed mean is near
// zero however noisy the harness is; the precision the gate relies on is mean |a_N|. pass is
// lo >= -bound, hi <= bound and abs_hi <= bound.
struct aa_summary {
    std::size_t lengths = 0;
    double mean = 0, mean_abs = 0, max_abs = 0, lo = 0, hi = 0, abs_lo = 0, abs_hi = 0;
    bool pass = false;
};
aa_summary summarise_aa(const std::vector<double> &a, std::uint64_t seed, double bound,
                        int reps = 10000);

// Whether enough of the requested lengths are present for the A/A check to mean anything: at
// least 20 present, at most 10% missing overall and at most 25% missing in any size band
// ([8, 2^8), [2^8, 2^12), [2^12, 2^16), [2^16, 2^20]; shorter lengths count in the first band,
// longer ones in the last), the thresholds of docs/prereg.md section 3's void rule (c). why says
// which rule failed.
struct aa_coverage_result {
    bool ok = false;
    std::string why;
};
aa_coverage_result aa_coverage(const std::vector<std::uint64_t> &requested,
                               const std::vector<std::uint64_t> &present);

// Fisher-Yates with rng.below, the shuffle every seeded order uses.
template <class T> void shuffle(std::vector<T> &v, ref::SplitMix64 &rng)
{
    for (std::size_t i = v.size(); i > 1; --i) {
        std::size_t j = static_cast<std::size_t>(rng.below(i));
        std::swap(v[i - 1], v[j]);
    }
}

} // namespace fcp::bench
