// fcp_clockdiag's logic (bench/clockdiag_main.cpp): one unscored diagnostic session on train
// lengths that measures how the P-core clock behaves around a pause, so that a later deviation
// entry can choose a pause before every batch and new flag-2 and flag-6 values (docs/prereg.md
// section 3: "may replace 2% and 3%, using train sessions only"). It is not an A/A, not a slot
// and has no pass/fail.
//
// Everything here is pure logic or a runner behind an injected env (a batch timer, spin, sleep,
// clock, tick conversion, CPU sampler and energy reader), so the unit tests drive it with fakes
// and time nothing. The system readers are in clockdiag_sys.hpp, linked into the executable only.
//
// Every length the tool times is compiled in (kLengths) and must be split train in the
// pre-registered table: startup_check refuses anything else before any hook runs, and factories
// exist only in a registry built from the approved list.
#pragma once

#include "harness.hpp"
#include "lengths.hpp"
#include "rng.hpp"
#include "sysprobe.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace fcp::bench::clockdiag {

inline constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
inline constexpr double kInf = std::numeric_limits<double>::infinity();

// ---- Constants --------------------------------------------------------------------------------

inline constexpr std::uint64_t kDefaultSeed = 0x464350434C4B4431ULL;   // 'FCPCLKD1'
inline constexpr std::uint64_t kScheduleSalt = 0x5343484544554C45ULL;  // 'SCHEDULE'
inline constexpr std::uint64_t kUnitSalt = 0x554E4954524E4731ULL;      // 'UNITRNG1'
inline constexpr std::uint64_t kUnitMul = 0x9E3779B97F4A7C15ULL;       // per unit id
inline constexpr std::uint64_t kBootstrapSeed = 0x464350434C4B4253ULL; // 'FCPCLKBS'
inline constexpr std::uint64_t kSentinelN = 1024;
inline constexpr std::uint64_t kAaBatches = 6417; // 69 lengths x 31 rounds x 3 batches
inline constexpr double kLowLevelRatio = 0.9157;  // the low clock level over the high one
inline constexpr double kLowCut = 0.95;           // below this share of f_ref: the low state
inline constexpr double kWilsonZ = 1.959964;

// Time-since-pause bins [e_i, e_{i+1}) in ms.
inline constexpr std::array<double, 11> kBinEdgesMs{0, 0.25, 0.5, 1, 2, 4, 8, 16, 32, 64, kInf};
inline constexpr std::array<double, 8> kFlag2Grid{0.01, 0.015, 0.02, 0.03, 0.04, 0.05, 0.06, 0.08};
inline constexpr std::array<double, 5> kFlag6Grid{0.02, 0.03, 0.04, 0.05, 0.06};
inline constexpr std::array<double, 5> kQuantiles{0.50, 0.75, 0.90, 0.95, 0.99};

// The compiled-in lengths: m in A/A runs 3/4/5 and run 5's ledger median ns per call (used only
// by the time estimate and the mismatch warning).
struct length_info {
    std::uint64_t n;
    const char *cls;
    std::uint64_t m_r3, m_r4, m_r5;
    double call_ns;
};
inline constexpr std::array<length_info, 9> kLengths{{
    {64, "pow2", 2048, 2048, 2048, 90.7},
    {168, "coprime", 512, 512, 512, 237},
    {256, "pow2", 512, 512, 512, 371},
    {1024, "pow2", 64, 64, 64, 1747},
    {2016, "coprime", 32, 32, 32, 4640},
    {16384, "pow2", 4, 2, 2, 53100},
    {54880, "coprime", 1, 1, 1, 184000},
    {663552, "smooth", 1, 1, 1, 3950000},
    {1048576, "pow2", 1, 1, 1, 12640000},
}};
// nullptr if n is not compiled in.
const length_info *find_length(std::uint64_t n);

// ---- Enums and specs --------------------------------------------------------------------------

enum class pause_kind { none, spin, sleep, spin_sliced };
enum class placement { none, before_make, before_timed };
enum class step { pause, make, untimed, timed, release };
enum class run_mode { full, smoke };
enum class pre_state { low, mid, high, offp };

const char *name(pause_kind k);
const char *name(placement p);
const char *name(pre_state s);

// A pause of `ms` of kind `kind`, placed `where` in a batch build. Kind none, or placement none
// in a procedure batch, means no pause call.
struct pause_spec {
    pause_kind kind = pause_kind::none;
    double ms = 0;
    placement where = placement::none;
};

// A Q4 condition: control (no pause, judged against std_open) or a pause before every batch.
struct cond_spec {
    std::string id;
    placement where = placement::none;
    pause_kind kind = pause_kind::none;
    double ms = 0;
    std::vector<std::uint64_t> lengths;
};

// reps trace trials of workload n after a pause of `ms` (kind none when ms is 0).
struct trace_cell {
    pause_kind kind = pause_kind::none;
    double ms = 0;
    std::uint64_t n = 0;
    int reps = 0;
};

// ---- Configuration ----------------------------------------------------------------------------

struct config {
    run_mode mode = run_mode::full;
    std::uint64_t seed = kDefaultSeed;
    // Equal to session_config{} in the default configuration. Its batch_pause_s and probe_pause_s
    // are read by no condition: run_steps, run_proc_reference and run_proc_subunit take their
    // pauses from pause_spec, and the std reference runs with both at 0 (std_ref_session).
    session_config session;
    std::vector<trace_cell> spin_traces;   // phase 1 (kind none at 0 ms, spin otherwise)
    std::vector<trace_cell> sliced_traces; // phase 1
    std::vector<trace_cell> sleep_traces;  // phase 2
    std::vector<trace_cell> anchor_traces; // phase 2 (kind none at 0 ms, spin otherwise)
    std::vector<cond_spec> conds;          // Q4, control first
    std::vector<int> subunit_rounds{11, 10, 10};
    int ref_batches = 31;
    double cond_min_ms = 48, cond_step_ms = 10, cond_max_ms = 150;
    int tail_check = 2;
    double horizon_work_ms = 64;
    double segment_switch_ms = 16;
    std::uint64_t segment_mult = 16;
    double slice_fine_ms = 1, slice_switch_ms = 20, slice_coarse_ms = 10;
    int nulls = 2; // null brackets before conditioning and again after the trace
    double ref_warm_s = 0.3, probe_warm_s = 0.3;
    double reset_warm_s = 0.3, reset_step_s = 0.1, reset_max_s = 2.0;
    double probe_min_ns = 100e3;
    double context_every_s = 10;
    double subunit_cap_mult = 3, subunit_cap_extra_s = 30;
    double guard_s = 40 * 60; // stop scheduling units this long after process start
    double block_s = 20;      // cluster blocks of trace trials
    int bootstrap_reps = 2000;
    std::uint64_t pick_workload = kSentinelN;
    double pick_min_share = 0.95, pick_min_lo = 0.80;
    double f_hi_emp_min_ms = 500; // f_hi_emp: pre-low 1024 trials after spins this long or more
    double setup_s = 2.5;         // estimate only: the preflight's 2 s pageout window and blobs
};

config default_config();
config smoke_config();

// The session the std reference runs with: cfg.session with batch_pause_s and probe_pause_s at 0,
// so that it stays as clock-diag-1 took it, with no spin per batch or per probe (deviation 4). Its
// one spin is the hook's warm_up(warm_s).
session_config std_ref_session(const config &cfg);

// Every length the configuration times: the sentinel, every trace workload and every condition
// length, sorted and unique.
std::vector<std::uint64_t> timed_lengths(const config &cfg);

// ---- Length policy, registry ------------------------------------------------------------------

struct train_check {
    bool ok = false;
    std::string why;
    std::vector<std::uint64_t> lengths; // the approved list when ok
};
// ok only if the table parsed, ns is non-empty and every n is split train; why names the first
// refused n and its split, or says "table did not parse" or "no lengths".
train_check check_train_only(const length_table &table, const std::vector<std::uint64_t> &ns);
train_check startup_check(const length_table &table, const config &cfg);

// The only source of instances: one factory per approved length.
class registry {
  public:
    // Throws std::logic_error if tc is not ok.
    registry(const train_check &tc, const std::function<factory(std::uint64_t)> &make_factory);
    // Throws std::logic_error for any n outside the approved list.
    const factory &get(std::uint64_t n) const;
    const std::vector<std::uint64_t> &approved() const
    {
        return ns_;
    }

  private:
    std::vector<std::uint64_t> ns_;
    std::vector<factory> f_;
};

// ---- The injected environment -----------------------------------------------------------------

struct energy_sample {
    double nj = kNaN, pnj = kNaN;
    bool ok = false;
};

// One host_processor_info read: the aggregate as read_cpu_ticks computes it, and per CPU.
struct cpu_sample {
    cpu_ticks agg;
    std::vector<std::uint64_t> busy, total;
};

// Cluster busy between two samples, in cores: the P cluster less the bench thread's own CPU
// time, and the E cluster. NaN if either sample or the map is unusable.
std::pair<double, double> cluster_busy(const cpu_sample &a, const cpu_sample &b,
                                       const std::string &map);

struct env {
    std::function<batch(const instance &, std::uint64_t)> time; // bench::time_batch
    std::function<void(double)> spin;                           // bench::warm_up(seconds)
    std::function<void(double)> sleep;                          // sleep_for(seconds)
    std::function<std::uint64_t()> now;                         // ticks
    std::function<double(std::uint64_t)> to_ns;                 // ticks to ns
    std::function<cpu_sample()> cpu;
    std::function<energy_sample()> energy;
    std::string cluster_map; // 'E' or 'P' per logical CPU; empty if unknown
};

// ---- Batch builds -----------------------------------------------------------------------------

std::vector<step> batch_steps(placement p);

// One procedure batch with its stamps (ticks; 0 when not taken) and derived times in us.
struct batch_record {
    batch b;
    pause_spec pause;
    std::uint64_t t0 = 0, t_ps = 0, t_pe = 0, t_mk = 0, t_end = 0;
    double pause_actual_us = kNaN, make_us = kNaN, untimed_us = kNaN, gap_est_us = kNaN;
    double build_wall_us = kNaN;
    energy_sample e0, e1; // before the build and after the release
};

// Executes batch_steps(p.where) with c.m calls in the timed batch: the pause is spin(p.ms) when
// p.kind is spin, sleep when sleep. Between the untimed call (or B's pause) and the timed batch
// there is at most one now().
batch_record run_steps(const env &e, candidate &c, ref::SplitMix64 &rng, const pause_spec &p);

// probe_m's doubling rule with its batches kept.
struct probe_result {
    std::uint64_t m = 0;
    std::vector<batch> batches;
};
probe_result probe_m_recorded(const env &e, const instance &inst, double min_ns = 100e3);

// run_sentinel_preflight's re-run and median rule with every batch built by run_steps(p):
// spin(warm_s), then `count` batches, each re-run up to max_reruns times on flags 1, 3 and 5
// (flag 2 undecided, as there is no reference yet). ok is false if any batch stays flagged.
struct ref_batch {
    batch_record rec;
    int idx = 0, t = 0;
    unsigned flags = 0;
    bool accepted = false;
};
struct ref_result {
    bool ok = false;
    reference ref;
    double cycles_per_call = kNaN;
    std::vector<ref_batch> batches;
    int accepted = 0;
    int tries = 0;
};
ref_result run_proc_reference(const env &e, candidate &sentinel, ref::SplitMix64 &rng,
                              const pause_spec &p, const session_config &cfg, int count,
                              double warm_s);

// ---- Procedure sub-units (run_length's loop) --------------------------------------------------

struct load_sample {
    std::uint64_t t = 0;
    cpu_ticks c;
};
// run_length's window rule: the index of the latest sample at or before t_round_start that lies
// at least need_ns before t_end; -1 if none.
std::ptrdiff_t window_start(const std::vector<load_sample> &history, std::uint64_t t_end,
                            std::uint64_t t_round_start, double need_ns,
                            const std::function<double(std::uint64_t)> &to_ns);

struct proc_row {
    std::uint64_t unit = 0;
    std::string cond;
    placement where = placement::none;
    double pause_ms = 0;
    std::uint64_t n = 0;
    int band = 0;
    int part = 0;
    int round = 0, round_try = 0;
    std::string id; // sentinel, plan or twin
    int batch_try = 0;
    int logical = 0; // logical batch index within the unit (one per round try and id)
    batch_record rec;
    double ns_per_call = kNaN;
    double t0_us = kNaN, since_prev_batch_us = kNaN;
    double f_ratio_ref = kNaN, f_ratio_std = kNaN, ns_ratio_ref = kNaN, ns_ratio_std = kNaN;
    unsigned flags_ref = 0, flags_std = 0;
    bool accepted = false;
    std::string f6_cause = "NA"; // sentinel rows: time, extra or none
    bool round_ok = false;       // not written: whether this row's round try was kept
    static std::string header();
    std::string format() const;
};

struct round_row {
    std::uint64_t unit = 0;
    std::string cond;
    std::uint64_t n = 0;
    int part = 0;
    int round = 0, round_try = 0;
    double t_start_us = kNaN, wall_us = kNaN, host_load = kNaN;
    bool flag4 = false, flag6 = false;
    std::string f6_cause = "none";
    bool round_ok = false;
    double p_other_busy = kNaN, e_busy = kNaN;
    static std::string header();
    std::string format() const;
};

struct subunit_spec {
    std::uint64_t unit = 0;
    std::string cond;
    std::uint64_t n = 0;
    int part = 0;
    int rounds = 0;
    double cap_s = kInf;
    pause_spec pause;
};

struct subunit_result {
    int rounds_done = 0;
    bool censored = false, abandoned = false;
    int logical_batches = 0, batches = 0, batch_reruns = 0, round_reruns = 0;
    int flagged_after_reruns = 0; // plan and twin batches still flagged, as run_length counts
    int sentinel_flagged = 0;     // round tries whose sentinel stayed flagged after its re-runs
    double wall_s = 0;
    double energy_nj = kNaN;
    std::vector<double> plan_ns, twin_ns; // accepted, from kept rounds
};

// run_length's round logic for one sub-unit: history and a spin of load_window_s, then `rounds`
// rounds, each opening with a cap check; round re-runs after a spin of round_pause_s on flags 4
// and 6; the sentinel's flag 6 only when it is batch-clean (strict > sentinel_tol against
// judge_ref), and "extra" when no try was clean. A round that fails every try is abandoned and
// ends the sub-unit. Rows are appended; times are us since t_origin.
subunit_result run_proc_subunit(const env &e, std::vector<candidate> &cands, candidate &sentinel,
                                const reference &judge_ref, const reference &std_ref,
                                const session_config &cfg, ref::SplitMix64 &rng,
                                const subunit_spec &spec, std::uint64_t t_origin,
                                std::vector<proc_row> &proc_rows,
                                std::vector<round_row> &round_rows);

// ---- Trace trials -----------------------------------------------------------------------------

enum class trace_part { null_pre, tail, pause, slice, trace, null_post };
const char *name(trace_part p);

struct trace_row {
    std::uint64_t unit = 0;
    trace_part part = trace_part::trace;
    int seg = 0;
    double t_start_us = kNaN, since_pause_us = kNaN, work_since_pause_us = kNaN, wall_us = kNaN;
    double ns_per_call = kNaN;
    batch b;
    double energy_nj = kNaN; // slice rows only
    static std::string header();
    std::string format() const;
};

struct trial_spec {
    std::uint64_t unit = 0;
    int phase = 1;
    pause_kind kind = pause_kind::none;
    double ms = 0;
    std::uint64_t n = 0;
    int rep = 0;
    std::uint64_t m_probe = 1;
};

struct trial_row {
    std::uint64_t unit = 0;
    int phase = 1;
    pause_kind kind = pause_kind::none;
    double pause_ms = 0;
    std::uint64_t n = 0;
    int rep = 0;
    long block = -1;
    double t_start_us = kNaN, reset_s = kNaN;
    int reset_ok = -1; // -1: no reset (phase 1)
    std::uint64_t m_probe = 0;
    double make_us = kNaN, untimed_us = kNaN;
    double null_cycles_pre = kNaN, null_cycles_post = kNaN, null_span_ns = kNaN;
    double cond_ms = kNaN;
    bool cond_capped = false;
    int tail_rows = 0;
    double tail_ratio1 = kNaN, tail_ratio2 = kNaN;
    bool tail_offp = false;
    pre_state pre = pre_state::mid;
    double pause_actual_us = kNaN, pause_cycles = kNaN, pause_frequency_hz = kNaN;
    double pause_csw = kNaN;
    bool pause_offp = false;
    int segments = 0;
    double trace_wall_us = kNaN, trace_work_us = kNaN;
    std::uint64_t first_m = 0;
    double first_ratio = kNaN, first_cycles_per_call = kNaN, first_cycles_per_call_corr = kNaN;
    double first_ns_per_call = kNaN;
    bool first_offp = false;
    double onset_us = kNaN, onset_work_us = kNaN;
    bool censored = false;
    double call0_ratio = kNaN, call1_ratio = kNaN, call0_high_ms_est = kNaN;
    double energy_tail_nj = kNaN, energy_trace_0_4_nj = kNaN, energy_trace_4_16_nj = kNaN;
    double energy_trace_16_end_nj = kNaN;
    double p_other_busy = kNaN, e_busy = kNaN;
    int context = -1;
    static std::string header();
    std::string format() const;
};

// One trace trial: make and one untimed call; null brackets; conditioning of at least
// cond_min_ms, then tail checks every cond_step_ms until both tail batches read below kLowCut
// f_ref on the P-cores or conditioning reaches cond_max_ms; the pause (wrapped in one timed batch,
// or slices of it); back-to-back segments to horizon_work_ms of timed work; null brackets;
// release. Rows are appended to rows (reserved before the pause).
trial_row run_trace_trial(const env &e, const factory &make, ref::SplitMix64 &rng,
                          const trial_spec &spec, double f_ref, const config &cfg,
                          std::uint64_t t_origin, std::vector<trace_row> &rows);

// Phase 2's reset: spin(warm_s), then on a separate sentinel instance probe batches of m_s calls
// until one runs on the P-cores within tol of f_ref, with spins of step_s between them, for at
// most max_s.
struct reset_params {
    double warm_s = 0.3, step_s = 0.1, max_s = 2.0, tol = 0.02;
};
struct reset_result {
    double s = 0;
    bool ok = false;
    int probes = 0;
};
reset_result adaptive_reset(const env &e, const factory &sentinel, ref::SplitMix64 &rng,
                            std::uint64_t m_s, double f_ref, const reset_params &p);

// ---- Schedule and estimate --------------------------------------------------------------------

enum class unit_type { proc_ref, trace, subunit };

struct unit {
    std::uint64_t id = 0;
    unit_type type = unit_type::trace;
    int phase = 1; // 1, 2 for units; 0 for R1 references, 3 for R2's
    std::uint64_t rng_seed = 0;
    pause_kind kind = pause_kind::none;
    double ms = 0;
    placement where = placement::none;
    std::uint64_t n = 0;
    int rep = 0;
    int cond = -1; // index into config::conds
    int part = 0;
    int rounds = 0;
};

struct schedule {
    std::uint64_t std_open_id = 0, std_close_id = 0;
    std::vector<unit> refs_open, phase1, refs_close, phase2;
};

std::uint64_t unit_seed(std::uint64_t seed, std::uint64_t id);
// Canonical lists with ids in canonical order, each shuffled by one SplitMix64(seed ^
// kScheduleSalt) stream: refs_open, phase 1, refs_close, phase 2.
schedule build_schedule(const config &cfg);

struct estimate {
    double total_s = 0;
    std::vector<std::pair<std::string, double>> breakdown;
    // The same schedule with every band-3 plan and twin batch re-run max_reruns times in every
    // condition (each re-run repeating its pause): the case Q2 tests, if ms-long calls drop to
    // the low clock.
    double worst_s = 0;
};
double unit_estimate_s(const config &cfg, const unit &u);
estimate estimate_seconds(const config &cfg, const schedule &s);

// ---- Rows written by the session driver -------------------------------------------------------

struct probe_row {
    std::uint64_t n = 0;
    int t = 0;
    std::uint64_t m = 0;
    std::uint64_t ticks = 0;
    double frequency_hz = kNaN;
    bool offp = false;
    double ratio_fref = kNaN;
    std::string expected_m = "NA";
    bool match = false;
};

struct ref_row {
    std::string ref; // std or a condition id
    std::string phase = "open";
    placement where = placement::none;
    pause_kind kind = pause_kind::none;
    double pause_ms = 0;
    int idx = 0, t = 0;
    batch_record rec;
    double ns_per_call = kNaN;
    bool stamps = false; // std refs come from run_sentinel_preflight: no stamps
    double t0_us = kNaN;
    unsigned flags = 0;
    bool accepted = false;
    static std::string header();
    std::string format() const;
};

struct ref_summary {
    std::string id, phase;
    bool ok = false;
    double frequency_hz = kNaN, sentinel_ns = kNaN;
    std::uint64_t m = 0;
    double cycles_per_call = kNaN;
    int accepted = 0, tries = 0;
};

struct subunit_row {
    std::uint64_t unit = 0;
    int sub = 0;
    std::string cond;
    placement where = placement::none;
    double pause_ms = 0;
    std::uint64_t n = 0;
    int band = 0;
    int rounds_planned = 0;
    subunit_result r;
    int ctx_before = -1, ctx_after = -1;
    std::uint64_t rng_seed = 0;
    static std::string header();
    std::string format() const;
};

struct context_row {
    int sample = 0;
    double t_s = kNaN;
    std::string phase = "NA", before_unit = "NA", after_unit = "NA";
    double instant_amperage_ma = kNaN, amperage_ma = kNaN, voltage_mv = kNaN;
    double battery_temp_c = kNaN, external_connected = kNaN, is_charging = kNaN;
    double adapter_watts_ips = kNaN, adapter_watts_battery = kNaN;
    double system_load = kNaN, system_power_in = kNaN, battery_power = kNaN;
    double acc_system_load = kNaN, acc_count = kNaN, acc_system_energy = kNaN;
    double acc_system_power_in = kNaN, acc_battery_power = kNaN, acc_adapter_eff_loss = kNaN;
    double avg_system_load_interval = kNaN, thermal_level = kNaN;
    double load1 = kNaN, load5 = kNaN, load15 = kNaN, host_load = kNaN;
    double p_other_busy = kNaN, e_busy = kNaN, pageouts_delta = kNaN, bench_cpu_s = kNaN;
    static std::string header();
    std::string format() const;
};

struct session_data {
    std::vector<probe_row> probes;
    std::vector<ref_row> refs;
    std::vector<ref_summary> ref_summaries;
    std::vector<trial_row> trials;
    std::vector<trace_row> trace;
    std::vector<subunit_row> subunits;
    std::vector<round_row> rounds;
    std::vector<proc_row> proc;
    std::vector<context_row> context;
    reference std_open;
    double cycles_ref = kNaN;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> m; // n -> m, from R0
    std::vector<reference> cond_refs;                       // per config::conds (control: std)
    std::vector<double> cond_cycles;
    bool stopped_early = false;
    int censored_subunits = 0;
    int failed_resets = 0;
    std::uint64_t phase1_units_done = 0, phase2_units_done = 0;
};

// ---- Session and startup drivers --------------------------------------------------------------

struct session_hooks {
    // std_open and std_close: warm_up(warm_s), then run_sentinel_preflight(sentinel, rng,
    // std_ref_session(cfg), count), fcp_aa's preflight as clock-diag-1 took it: no spin per batch
    // or per probe, which fcp_aa has from deviation 4.
    std::function<sentinel_preflight(candidate &, ref::SplitMix64 &, int, double)> std_ref;
    // Fills the measurement fields of a context sample (the driver sets the ids and t_s).
    std::function<void(context_row &)> context;
    std::function<void(const session_data &)> flush; // after every unit: write the new rows
    std::function<void(const std::string &)> say;    // one stdout line
};

struct session_result {
    int exit = 0;
    bool stopped_early = false;
};

// Order: context sample 0, R0 (std_open, probes), R1 (each reference retried once), phase 1, R2
// (std_close and the five closing references, never fatal), phase 2, the final context sample.
// The guard is checked between units only; once it fires the remaining units of both phases are
// skipped, and R2 and the final sample still run. exit 1 only if R0 or R1 fails.
session_result run_session(const env &e, const config &cfg, const schedule &s, const registry &reg,
                           const session_hooks &h, std::uint64_t t_process_start,
                           session_data &out);

struct startup_hooks {
    std::function<std::vector<check>()> preflight;
    std::function<bool()> qos;
    std::function<bool(std::string &why)> files_absent;
    std::function<void(const std::string &)> say;
    // The output directory with symbolic links and '..' resolved (realpath); empty if it cannot
    // be resolved. Optional.
    std::function<std::string(const std::string &)> resolve;
};

struct startup_result {
    int exit = 0;
    train_check tc;
    std::vector<check> checks;
};

// Order: startup_check (exit 2 before any hook is called), out_dir_ok on the path as given and,
// when resolve gives one, on the resolved path (2), files_absent (1), preflight and gate_ok (1),
// qos (1).
startup_result startup(const length_table &table, const config &cfg, const std::string &out,
                       const std::string &home, const startup_hooks &h);

// Full mode needs every check; smoke needs bench_lock and no_fuzz_processes.
bool gate_ok(run_mode mode, const std::vector<check> &checks);
// Refuses an empty path or any '..' component; full mode refuses results/raw and results/prereg,
// smoke any component named results. Names are compared without regard to case, as the Mac's
// APFS volume resolves them.
bool out_dir_ok(run_mode mode, const std::string &path, std::string *why = nullptr);
// Every occurrence of home, as a whole path prefix, replaced by '~'.
std::string redact_home(const std::string &text, const std::string &home);

// ---- Statistics -------------------------------------------------------------------------------

// m until switch_ms of work, then m * mult (saturating); always 1 when m is 1.
std::uint64_t segment_m(std::uint64_t m, double work_ms, double switch_ms = 16,
                        std::uint64_t mult = 16);
// The next slice of a sliced spin: fine_ms until switch_ms has elapsed, then coarse_ms, never
// more than what remains.
double slice_ms(double elapsed_ms, double remaining_ms, double fine_ms = 1, double switch_ms = 20,
                double coarse_ms = 10);
// The size band of aa_coverage: [.., 2^8), [2^8, 2^12), [2^12, 2^16), [2^16, ..).
int band(std::uint64_t n);
// The kBinEdgesMs bin of ms; -1 for a negative or NaN value.
int time_bin(double ms);
// Flag 2's rule: !(|x - r| > tol r).
bool within(double x, double r, double tol);
// Flag 6's rule: |x - r| > tol r, strictly.
bool sentinel_off(double x, double r, double tol);

struct interval {
    double lo = kNaN, hi = kNaN;
};
// Wilson score interval at kWilsonZ; NaN for n <= 0. k and n may be fractional (effective n).
interval wilson(double k, double n);

struct share_stat {
    double p = kNaN;
    double k = 0, n = 0;
    interval naive;   // Wilson at n
    interval cluster; // percentile bootstrap over clusters
    double deff = kNaN;
    int clusters = 0;
    double n_eff = kNaN;
    interval eff; // Wilson at n_eff = min(n / max(deff, 1), clusters)
    bool deff_pooled = false;
};
// A share of 0/1 values with cluster ids. deff is the cluster variance of the ratio estimator
// over the binomial one; when p is 0 or 1 (or deff is undefined) fallback_deff is used, never
// below 1.
share_stat cluster_share(const std::vector<int> &values, const std::vector<std::uint64_t> &clusters,
                         int reps, std::uint64_t seed, double fallback_deff = 1.0);

// From the last two tail batches: offp if either ran off the P-cores, low if both read below
// low_cut, high if both within tol, mid otherwise.
pre_state classify_pre(const std::vector<double> &ratios, const std::vector<bool> &offp,
                       double low_cut = kLowCut, double tol = 0.02);
// The first of two consecutive true values; -1 if none (censored).
std::ptrdiff_t onset2(const std::vector<bool> &outside);
// The high-clock time of a call of T_ms at mean frequency fbar under one switch between f_hi
// and f_lo, clamped to [0, T].
double high_ms_two_level(double T_ms, double fbar, double f_hi, double f_lo);
// ln median(twin) - ln median(plan); NaN if either is empty.
double log_ratio_of_medians(const std::vector<double> &twin, const std::vector<double> &plan);
// Nearest rank; NaN if empty.
double quantile_nr(std::vector<double> v, double q);
// The seconds a pause of ms before each of `batches` batches adds.
double added_seconds(double ms, std::uint64_t batches = kAaBatches);

struct lag1_result {
    double after_flag = kNaN, after_clean = kNaN;
    int n_after_flag = 0, n_after_clean = 0;
};
lag1_result lag1_shares(const std::vector<bool> &flags);

struct pick_cell {
    double ms = 0;
    double p = kNaN;
    double lo = kNaN;
    double n = 0;
    double n_eff = kNaN; // the effective n behind lo
    double deff = kNaN;
};
// The shortest ms whose cell, and every longer one, has p >= min_share and lo >= min_lo; NaN if
// none. Cells need not be sorted.
double shortest_reliable(std::vector<pick_cell> cells, double min_share, double min_lo);
// The best lower bound a cell can reach whatever its data: the Wilson lower bound of a share of
// 1 at its n_eff (at its n when n_eff is NaN).
double best_lo(const pick_cell &c);
// The shortest ms from which every cell, at that ms and every longer one, can reach min_lo
// (best_lo >= min_lo); NaN if the longest cannot. shortest_reliable can never return less.
double pick_floor(std::vector<pick_cell> cells, double min_lo);
// The pick's first-batch cells, one per pause ms: phase-1 trials of workload n of kind none (at
// 0 ms) or spin, pre-low only when pre_low_only. p is the share whose first segment is within
// tol of f_ref (first_ratio), lo its effective-n Wilson lower bound with blocks as clusters.
std::vector<pick_cell> pick_cells(const std::vector<trial_row> &trials, std::uint64_t n,
                                  bool pre_low_only, double tol, int reps, std::uint64_t seed);

// One logical batch: its tries in order, with f/f_ref and the flags as run.
struct try_outcome {
    double f_ratio = kNaN;
    unsigned flags = 0;
};
struct logical_batch {
    std::vector<try_outcome> tries;
    bool accepted = false;
};
// The share of logical batches still flagged after their re-runs.
double void_b(const std::vector<logical_batch> &lbs);
// Whether the logical batch would still be flagged if flag 2 had used tol: 1 flagged, 0
// accepted, -1 (NA) when tol is tighter than as_run_tol.
int replay_after_reruns(const logical_batch &lb, double tol, double as_run_tol = 0.02);

// ---- Summaries --------------------------------------------------------------------------------

struct summary_key {
    std::string q, table, phase = "NA", cond = "NA", kind = "NA";
    double pause_ms = kNaN;
    std::string where = "NA";
    std::uint64_t n = 0; // 0: NA
    int band = -1;       // -1: NA
    std::string id = "NA", pre = "NA", normaliser = "NA";
    double threshold = kNaN;
    std::string bin_basis = "NA";
    double bin_lo_ms = kNaN, bin_hi_ms = kNaN;
};

struct summary_row {
    summary_key key;
    std::string stat;
    double value = kNaN;
    double k = kNaN, count = kNaN;
    share_stat s;
    bool is_share = false;
    static std::string header();
    std::string format() const;
};

// The five summary groups; each appends to rows.
void summarise_traces(const config &cfg, const session_data &d, std::vector<summary_row> &rows);
void summarise_proc(const config &cfg, const session_data &d, std::vector<summary_row> &rows);
void summarise_refs(const config &cfg, const session_data &d, std::vector<summary_row> &rows);
void summarise_context(const config &cfg, const session_data &d, std::vector<summary_row> &rows);
void summarise_cost(const config &cfg, const session_data &d, std::vector<summary_row> &rows);
std::vector<summary_row> summarise(const config &cfg, const session_data &d);
// f_hi_emp: the median first-segment frequency of pre-low workload-1024 trials after spins of
// f_hi_emp_min_ms or more; NaN if none.
double f_hi_emp(const config &cfg, const session_data &d);

// The stdout digest.
std::vector<std::string> digest(const config &cfg, const session_data &d,
                                const std::vector<summary_row> &rows);

// config.tsv's key/value lines that come from the configuration and schedule.
std::vector<std::pair<std::string, std::string>> config_lines(const config &cfg, const schedule &s,
                                                              const estimate &est);

// stdout's first line: mode, seed, the timed lengths with their splits, the lengths table's
// SHA-256 and the estimate, never cut short.
std::string start_line(const config &cfg, const std::vector<std::uint64_t> &lengths,
                       const std::string &lengths_sha256, const estimate &est);

// ---- Output files -----------------------------------------------------------------------------

// One output file that the caller opened: lines are appended, and every write, flush and the
// close are checked. After the first failure ok() is false, error() holds its errno, and later
// writes are skipped. It opens nothing itself.
class tsv_file {
  public:
    tsv_file() = default;
    // f may be nullptr (an fopen that failed): every write then fails with EBADF.
    tsv_file(std::FILE *f, std::string name);
    // Moves hand the FILE over (the target must hold none open); a tsv_file is never copied, so
    // its file is closed once.
    tsv_file(tsv_file &&o) noexcept;
    tsv_file &operator=(tsv_file &&o) noexcept;
    tsv_file(const tsv_file &) = delete;
    tsv_file &operator=(const tsv_file &) = delete;
    ~tsv_file() = default;
    // s and a newline.
    bool line(const std::string &s);
    // The rows of v not yet written, then a flush.
    template <class Row> bool rows(const std::vector<Row> &v)
    {
        for (; written_ < v.size(); ++written_) {
            if (!line(v[written_].format())) {
                return false;
            }
        }
        return flush();
    }
    bool flush();
    // fclose; false if it or any earlier write failed. Idempotent.
    bool close();
    bool ok() const
    {
        return ok_;
    }
    int error() const
    {
        return err_;
    }
    const std::string &name() const
    {
        return name_;
    }

  private:
    bool fail();
    std::FILE *f_ = nullptr;
    std::string name_;
    std::size_t written_ = 0;
    bool ok_ = true;
    int err_ = 0;
};

// The process's exit code: the session's when it is not 0, else 3 if an output write failed.
int final_exit(int session_exit, bool write_failed);

// Formats a double for a TSV field: NA when NaN, otherwise %.*f, or %.6g when decimals < 0.
std::string fmt(double v, int decimals = -1);

} // namespace fcp::bench::clockdiag
