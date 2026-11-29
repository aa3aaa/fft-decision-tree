// fcp_clockdiag2's logic (bench/clockdiag2_main.cpp): clock-diag-2, one unscored pass of fcp_aa's
// own procedure (deviation 4) on its 69 train lengths, in the A/A's order, under a stated battery
// condition. It records the battery before every length and the per-CPU load at every one of
// run_length's CPU samples. It is not an A/A and has no pass/fail: no T, no a and no A/A statistic
// is computed or written. docs/clock-diag-2.md fixes the passes, their validity and their reading
// (read_passes) before any pass runs.
//
// Everything here is pure logic or a driver behind injected hooks, so the unit tests drive it with
// fakes and time nothing. The system readers are in clockdiag_sys.hpp, linked into the executable
// only.
#pragma once

#include "clockdiag.hpp"
#include "clockdiag_sys.hpp"
#include "harness.hpp"
#include "lengths.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace fcp::bench::clockdiag2 {

using clockdiag::kNaN;
using clockdiag::sys::power_sample;

inline constexpr std::uint64_t kDefaultSeed = 0x464350434C4B4432ULL; // 'FCPCLKD2'

// fcp_aa's 69 train lengths in the order A/A runs 3 to 6 timed them: fcp_aa's shuffle with its
// default seed after a preflight with no re-run.
inline constexpr std::array<std::uint64_t, 69> kOrder{
    10584,  1024,  25,     1344,  2016,  126,    100,     420175, 65536,  10368,  168,    1215,
    518616, 70,    393660, 16384, 4320,  16,     1048576, 54880,  524288, 18144,  72,     784,
    2400,   42,    21168,  1600,  350,   240,    675,     256,    714420, 448,    50176,  1176,
    2401,   245,   204120, 16807, 25600, 317520, 45360,   165888, 6912,   450,    235298, 663552,
    500000, 140,   36015,  21,    63,    4050,   4608,    67228,  15120,  214326, 192,    113400,
    35,     62208, 12,     64,    720,   10,     560,     500,    236196,
};

// The top band of aa_coverage (n >= 2^16) with m1-aa-6's median first-try instructions per call,
// pooled over the plan and the twin: the check that a pass runs m1-aa-6's kernels.
struct top_ref {
    std::uint64_t n;
    double instructions_per_call;
    bool high_power; // IPC >= 3.8 and a call >= 0.8 ms in m1-aa-6
};
inline constexpr std::array<top_ref, 17> kTopBand{{
    {420175, 45481012, true},
    {65536, 4482063, false},
    {518616, 53712837, true},
    {393660, 47708914, true},
    {1048576, 87614807, false},
    {524288, 41976603, false},
    {714420, 82036728, true},
    {204120, 20483435, true},
    {317520, 32092475, true},
    {165888, 14208189, false},
    {235298, 24673999, true},
    {663552, 63913424, true},
    {500000, 53350761, true},
    {67228, 6131332, false},
    {214326, 23938337, true},
    {113400, 10744859, false},
    {236196, 28498319, true},
}};
inline constexpr double kIdentityTol = 0.01;
const top_ref *find_top(std::uint64_t n);
// The 11 high-power lengths, in kOrder's order.
std::vector<std::uint64_t> high_power_lengths();

// Smoke mode: two short lengths and one top-band length, three rounds; output never under
// results/.
inline constexpr std::array<std::uint64_t, 3> kSmokeLengths{1024, 2016, 65536};
inline constexpr int kSmokeRounds = 3;

// ---- The battery condition --------------------------------------------------------------------

enum class battery_mode { charging, idle, any };
const char *name(battery_mode m);
// "charging" or "idle"; "any" only when smoke is true. false for anything else.
bool parse_mode(const std::string &s, bool smoke, battery_mode &out);

// Fixed before any pass (docs/clock-diag-2.md).
struct gate_values {
    double charging_gate_ma = 2000;   // at the gate
    double charging_during_ma = 1500; // during the pass
    double idle_min_ma = 0;           // at the gate: the preflight's own rule is >= 0
    double idle_max_ma = 100;
    double idle_during_lo_ma = -100; // during the pass
    double idle_during_hi_ma = 100;
    double valid_share = 0.90; // of the distinct battery updates during lengths
};
inline constexpr gate_values kGate{};

// One reading's state: "unread" when InstantAmperage or ExternalConnected is NaN; "charging"
// (ExternalConnected and InstantAmperage >= charging_gate_ma); "idle" (ExternalConnected,
// idle_min_ma <= InstantAmperage <= idle_max_ma, and the battery full or holding: FullyCharged,
// or not IsCharging); "neither" otherwise.
std::string battery_state(const power_sample &p, const gate_values &g = kGate);
// The gate: mode any always passes; charging and idle need that state.
bool gate_ok(battery_mode m, const power_sample &p, const gate_values &g = kGate);
// The condition during a pass: ExternalConnected, and charging >= charging_during_ma or idle
// within the during bounds; any always.
bool in_condition(battery_mode m, const power_sample &p, const gate_values &g = kGate);

// ---- Recording run_length's CPU samples --------------------------------------------------------

struct rec_sample {
    std::uint64_t t = 0; // ticks, read just before the CPU sample
    clockdiag::cpu_sample cpu;
};

// bench_env's cpu during run_length: the time, then one CPU sample, whose aggregate it returns as
// read_cpu_ticks would. run_length calls it once as a length opens, then at the start and at the
// end of every round try.
class recorder {
  public:
    recorder(std::function<std::uint64_t()> now, std::function<clockdiag::cpu_sample()> cpu)
        : now_(std::move(now)), cpu_(std::move(cpu))
    {
    }
    cpu_ticks sample();
    // The samples since the last take, in order.
    std::vector<rec_sample> take();

  private:
    std::function<std::uint64_t()> now_;
    std::function<clockdiag::cpu_sample()> cpu_;
    std::vector<rec_sample> s_;
};

// ---- Rows ---------------------------------------------------------------------------------------

// fcp_aa's ledger row (bench/aa_main.cpp), then t_us: us since the pass's origin at the ledger
// call.
std::string ledger_header();
std::string ledger_line(const ledger_row &r, double t_us);

struct round_row {
    int pos = 0;
    std::uint64_t n = 0;
    int round = 0, round_try = 0;
    double t_start_us = kNaN, t_end_us = kNaN;
    double window_start_us = kNaN, host_load = kNaN; // run_length's window rule, recomputed
    bool flag4 = false;                              // recomputed from the samples
    unsigned marker_flags = 0;                       // flags of the try's marker row
    bool kept = false;                               // no marker row
    bool flag4_agrees = false;                       // flag4 == (marker_flags has flag 4)
    double p_other_window = kNaN, e_window = kNaN;   // cores, over the window
    double p_other_round = kNaN, e_round = kNaN;     // cores, over the round try itself
    static std::string header();
    std::string format() const;
};

// One length's round tries: its samples (the opening one, then a start and an end per round try)
// paired with its ledger rows' round tries in order. ok is false, and no row is built, when the
// counts disagree. Times are us since t_origin.
struct rounds_result {
    bool ok = false;
    std::string why;
    std::vector<round_row> rows;
};
rounds_result build_rounds(int pos, std::uint64_t n, const std::vector<rec_sample> &samples,
                           const std::vector<ledger_row> &ledger, const session_config &cfg,
                           const std::string &cluster_map, std::uint64_t t_origin,
                           const std::function<double(std::uint64_t)> &to_ns);

struct length_row {
    int pos = 0;
    std::uint64_t n = 0, m = 0;
    int band = 0;
    bool plan_missing = false, twin_missing = false, all_missing = false;
    // Why: a plan or twin logical batch in a kept round try still flagged after its re-runs, with
    // flag 2 on its last try (lost_flag2) or without it (lost_other_batch); every try of a round
    // carrying a round flag (lost_round, which is all_missing), and among those, whether a
    // sentinel stayed flagged with flag 2 on its last try in a try of the lost round
    // (round_sentinel_f2).
    bool lost_flag2 = false, lost_other_batch = false, lost_round = false;
    bool round_sentinel_f2 = false;
    // The cells' missing flags match the losses above.
    bool consistent = false;
    int round_tries = 0, rounds_kept = 0;
    // Plan and twin first tries (batch_try 0) in every round try, pooled.
    int first_tries = 0, first_flag1 = 0, first_flag2 = 0, first_flag3 = 0;
    double f_ratio_median = kNaN, f_ratio_p10 = kNaN; // f / f_ref
    double ns_median = kNaN, ipc_median = kNaN, instructions_per_call = kNaN;
    // Top band only: instructions_per_call over m1-aa-6's; NaN elsewhere.
    double identity_ratio = kNaN;
    int batch_reruns = 0, round_reruns = 0, batches = 0;
    double t_start_us = kNaN, t_end_us = kNaN;
    static std::string header();
    std::string format() const;
};
length_row attribute(int pos, std::uint64_t n, std::uint64_t m, const length_result &r,
                     const std::vector<ledger_row> &ledger, const reference &ref);
// L2's event: a top-band length lost with flag 2, by a batch or through a sentinel's round.
bool lost_to_flag2(const length_row &l);

// Every battery read of a pass: the gate's, one before each length, and the final one.
struct power_row {
    int sample = 0;
    std::string kind; // gate, length_start or final
    int pos = 0;      // the length about to run; 0 for gate and final
    std::uint64_t n = 0;
    double t_us = kNaN;
    power_sample p;
    double thermal = kNaN;
    int threads = -1;
    double read_us = kNaN;
    static std::string header();
    std::string format() const;
};

// ---- The pass and its reading -------------------------------------------------------------------

struct pass_summary {
    battery_mode mode = battery_mode::any;
    bool smoke = false;
    int exit = -1;
    int lengths_planned = 0, lengths_run = 0;
    bool ref_ok = false;
    double ref_hz = kNaN;
    bool identity_ok = false;
    double adapter_w_min = kNaN, adapter_w_max = kNaN;
    int updates = 0, updates_in = 0; // distinct battery updates during lengths, and in condition
    double share_in = kNaN;
    int missing = 0;
    std::array<int, 4> missing_band{0, 0, 0, 0};
    bool coverage_ok = false; // aa_coverage's void rule (c)
    int l2 = 0, l_round = 0, l_other = 0, inconsistent = 0;
    int hp_kept20 = 0;             // high-power lengths with >= 20 kept rounds
    std::vector<double> hp_median; // per high-power length, in high_power_lengths() order
    std::vector<double> hp_flag2;  // the share of its first tries with flag 2
    bool margin_ok = false;        // every hp_median >= 0.99 and every hp_flag2 <= 0.05
    int first_tries = 0, first_flag2 = 0;
    double ia_median = kNaN, ia_min = kNaN, ia_max = kNaN;
    double sysin_median = kNaN, sysin_max = kNaN;
    double temp_start = kNaN, temp_end = kNaN;
    int threads_max = -1;
    bool valid = false;
    std::string why_invalid; // "" when valid
    static std::string header();
    std::string format() const;
    // One data line of pass.tsv under header(); false if it does not parse.
    static bool parse(const std::string &header_line, const std::string &line, pass_summary &out);
};

// valid: not smoke, a battery mode, exit 0, every planned length run, the reference guard passed,
// every length consistent, the kernels' identity, one adapter wattage, >= 1 distinct battery
// update with share_in >= valid_share, and >= 10 of the 11 high-power lengths with >= 20 kept
// rounds. during: the reads taken during lengths (each length's start read and the final one).
pass_summary summarise_pass(battery_mode mode, bool smoke, int exit, int lengths_planned,
                            const std::vector<length_row> &lengths,
                            const std::vector<power_row> &during, bool ref_ok, double ref_hz,
                            const gate_values &g = kGate);

struct reading {
    std::string verdict; // docs/clock-diag-2.md's table
    std::vector<std::string> lines;
};
// The reading of the passes that exist (nullptr for a missing one), fixed before any runs:
// docs/clock-diag-2.md, "The reading".
reading read_passes(const pass_summary *charging, const pass_summary *idle1,
                    const pass_summary *idle2);
// One pass's line of the reading, as read_passes prints it ("<label>: no pass" for nullptr).
std::string describe_pass(const std::string &label, const pass_summary *p);

// ---- The driver ---------------------------------------------------------------------------------

using blob_ptr = std::shared_ptr<const std::vector<std::uint8_t>>;

struct pass_config {
    bool smoke = false;
    battery_mode mode = battery_mode::any;
    std::uint64_t seed = kDefaultSeed;
    std::vector<std::uint64_t> lengths; // kOrder, or kSmokeLengths in smoke
    session_config cfg;                 // fcp_aa's (deviation 4); kSmokeRounds rounds in smoke
    bool release_native = false;        // the build: Release with FCP_NATIVE on
};
pass_config make_config(bool smoke, battery_mode mode, bool release_native,
                        std::uint64_t seed = kDefaultSeed);

// One ledger row as written: the row and the time of its ledger call.
struct ledger_rec {
    ledger_row r;
    double t_us = kNaN;
    std::string format() const
    {
        return ledger_line(r, t_us);
    }
};

struct pass_data {
    power_sample gate;
    std::string gate_state;
    sentinel_preflight sp;
    bool ref_ok = false;
    std::vector<ledger_rec> ledger;
    std::vector<round_row> rounds;
    std::vector<power_row> power;
    std::vector<length_row> lengths;
    std::vector<std::string> problems; // a length whose samples and rounds did not pair
};

struct pass_hooks {
    std::function<bool(std::uint64_t)> smooth7; // planner::is_smooth7
    std::function<bool(std::string &why)> files_absent;
    std::function<std::string(const std::string &)> resolve; // optional
    std::function<std::vector<check>()> preflight;
    std::function<bool()> qos;
    std::function<power_sample()> power;
    std::function<double()> thermal;
    std::function<int()> threads;
    std::function<bool(std::string &why)> create_files; // after the gate
    // The keys of config.tsv up to the values in force, before the first sentinel batch.
    std::function<void(const std::vector<std::pair<std::string, std::string>> &)> config;
    std::function<void(const pass_data &)> flush; // after the preflight and after every length
    std::function<void(const std::string &)> say; // one stdout line
    // time, spin and now as fcp_aa has them; cpu for anything outside run_length.
    bench_env env;
    std::function<clockdiag::cpu_sample()> cpu_sample; // the recorder's reader
    std::function<double(std::uint64_t)> to_ns;
    // fcp_aa's blob_for (planner::plan_blob(n, false, false)) and plan_factory: one blob per
    // length, shared by the plan's and the twin's factories.
    std::function<blob_ptr(std::uint64_t)> blob_for;
    std::function<factory(const blob_ptr &)> make_factory;
    std::string cluster_map;
};

// Exit codes (docs/clock-diag-2.md): 0 every length run; 1 a sentinel batch still flagged in the
// preflight (files kept); 2 a length, build or --out refusal; 4 the battery gate not met; 5 the
// reference guard failed in a full pass (files kept; a smoke pass reports it and runs on); 6 the
// preflight or QoS failed; 7 the battery unreadable; 8 the output directory missing, an output
// file there, or one that cannot be created. 2, 4, 6, 7 and 8 create nothing and time
// nothing. Order: lengths and build (before any hook), out_dir_ok on the path and its resolved
// path, files_absent, preflight and its gate, qos, the battery gate, create_files, config, then
// fcp_aa's steps: rng(seed), a spin of kRefWarmS, the sentinel's factory, run_sentinel_preflight,
// the reference guard, and per length a battery read, its blob and factory, the plan's probe, the
// twin with the plan's m, and run_length with its CPU samples recorded.
struct pass_result {
    int exit = 0;
    pass_summary summary;
};
pass_result run_pass(const length_table &table, const pass_config &pc, const std::string &out,
                     const std::string &home, double max_load15, std::uint64_t t_origin,
                     const pass_hooks &h, pass_data &d);

} // namespace fcp::bench::clockdiag2
