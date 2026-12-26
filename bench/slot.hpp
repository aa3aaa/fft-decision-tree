// fcp_slot's logic (bench/slot_main.cpp): one attempt at a timing slot of docs/prereg.md §3, one
// of S1-S3, E1-E3 and T1-T3, from a plan list. docs/slot.md gives the procedure and the output.
// E0 and T0, which plan B3m and B4 by timing, one part per length, are in bench/part.hpp; they
// share this file's slots, options, hooks and the opening of an attempt.
//
// This piece of PR E runs in rehearsal mode only (docs/prereg.md §2, Rehearsals): every length of
// the list must be a train length. Eval mode starts only through the launcher, which reads the
// tags and pushes the start record; until it exists the tool refuses eval mode before anything
// runs.
//
// Every plan is a tree lowered forward and out of place, as Stage B times them, and timed whole.
// Everything here but the plans' own work is pure logic or a driver behind injected hooks: no
// clock, file or system call of its own, so the unit tests drive it with fakes and time nothing.
// The driver follows fcp_stageb's (bench/stageb.hpp), with §3's Candidates, Seeds, Attempts and
// Void rules on top, and two rules the prereg does not have: deviation 12's (a candidate whose cell
// is missing is not timed again at that length) and deviation 13's (a length lost whole is timed
// again once the Mac is quiet, bench/quiet.hpp).
#pragma once

#include "aa_config.hpp"
#include "harness.hpp"
#include "lengths.hpp"
#include "micro.hpp"
#include "power.hpp"
#include "quiet.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <istream>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace fcp::bench::slot {

// ---- Values fixed before any run ----------------------------------------------------------------

// §3, Seeds and builds: attempt k's seed is kSeedBase + k.
inline constexpr std::uint64_t kSeedBase = 0x4643505345535331ULL; // 'FCPSESS1'
inline constexpr int kMaxAttempt = 999;
// The launcher's handshake (--handshake, docs/launch.md): once start.tsv is written, fcp_slot
// prints kStartReadyLine and waits for one line on its stdin. kPushedReply, sent once the start
// record is pushed, lets the timing start; anything else stops the attempt before it (exit 4).
inline constexpr const char *kStartReadyLine =
    "fcp_slot: start record written; waiting for the launcher's push";
inline constexpr const char *kPushedReply = "pushed";
// The handshake: kStartReadyLine to out, then one line from in. true when it is kPushedReply;
// else false, with why.
bool await_push(std::FILE *in, std::FILE *out, std::string &why);
inline constexpr int kRounds = 31; // §3, Unit
inline constexpr int kSmokeRounds = 3;
// §3, Void: (b) more than 10% of the logical batches still flagged after their re-runs; (c) more
// than 10% of the lengths missing, or more than 25% of those of one size band.
inline constexpr double kVoidFlaggedShare = 0.10;
inline constexpr double kVoidMissingShare = 0.10;
inline constexpr double kVoidBandMissingShare = 0.25;
// §3, Ledger: every file below 50 MB. 50 000 000 bytes, the smaller of the two readings of "MB".
inline constexpr std::uint64_t kLedgerFileCap = 50000000;
inline constexpr std::size_t kAuditPlans = 64;
// The largest length lengths.tsv may hold (range=[8, 1048576]).
inline constexpr std::uint64_t kMaxListedN = std::uint64_t{1} << 20;

// ---- Slots --------------------------------------------------------------------------------------

enum class slot_id : std::uint8_t { s1, s2, s3, e1, e2, e3, t1, t2, t3, e0, t0 };

// "S1" to "T3", "E0" and "T0"; false for anything else.
bool parse_slot(const std::string &s, slot_id &out);
std::string name_of(slot_id s);
// §3, Seeds and builds: build 2 for S2, E2 and T2, build 1 for the rest (E0 and T0 included).
int build_of(slot_id s);
// S1 to S3, the gate's slots; E1 to E3 and T1 to T3 time more candidates and are judged for G.
bool is_gate(slot_id s);
// E0 and T0: run in parts, one length each, which plan B3m and B4 and time every planner's
// planning (§3, Slots); bench/part.hpp.
bool is_part(slot_id s);

enum class mode : std::uint8_t { rehearsal, eval };

// ---- The plan list ------------------------------------------------------------------------------

// The roles a list may name: the planners as analysis/outcomes.hpp names them (b0, b1, b1prime,
// b1fit_1..3, b2_1..3, b2minus, b3m, b4), the audit plans audit_00 to audit_63, vdsp, and the null
// control's copy_1..3.
bool role_ok(const std::string &role);
// b1fit_1..3 and b2_1..3: the six an S slot times, besides the twin.
bool gate_role(const std::string &role);
// copy_1..3, the null control's (docs/prereg.md §5): copy_f is a second copy of b2_f's plan, never
// shared with another candidate, and plays b1fit_f in the gate's table. played_role gives b1fit_f
// for it, and any other role as it is.
bool copy_role(const std::string &role);
std::string played_role(const std::string &role);

// A line of a slot's plan list: n, role, the tree in its canonical text (planner::to_text) and the
// SHA-256 of its blob, lowered forward and out of place (§3, Ledger: "each plan's tree and the
// SHA-256 of its blob, which the planner rebuilds and checks"). vDSP's line has the tree
// "vdsp:dft" or "vdsp:fft", its entry point at n, and the SHA-256 "-".
struct list_row {
    std::uint64_t n = 0;
    std::string role;
    std::string tree;
    std::string sha256;
};

// Reads a plan list: tab-separated, '#' lines and empty lines skipped, the header
// "n role tree sha256" first. Throws std::invalid_argument, naming the line, for a malformed line,
// an n of more than 9 digits, a role role_ok refuses, or a SHA-256 that is neither 64 lowercase hex
// digits nor "-". It checks nothing that needs the planner or the length table: check_list does.
std::vector<list_row> read_list(std::istream &in);

// The blob of a plan's line: its tree lowered forward and out of place, serialised. Throws what
// from_text and lower throw, and std::invalid_argument for a tree of another length or a vDSP
// line.
std::vector<std::uint8_t> blob_of(const list_row &r);

// The (n, role) pairs that accuracy-model-v1.tsv leaves out: no plan, or one that failed §4. About
// one audit plan in ten has no plan (docs/planners/audit.md §1), so most lengths have some.
using drop_set = std::set<std::pair<std::uint64_t, std::string>>;

// "" when slot s may time the list in mode m, else why not:
// - the length table parses and the list is not empty;
// - s is not E0 or T0, whose parts plan rather than read a list;
// - every n is a train length of t (rehearsal), or one of the slot's test lengths (eval: test-A
//   for S and E slots, test-B for T slots);
// - in eval mode, every one of those lengths has the slot's full candidate set (§3, Attempts), but
//   for the lines of `drops`: an S slot's six gate roles; else the ten model-v1 planners, the 64
//   audit plans and, where vDSP has an entry point for the
//   length, vdsp. b3m and b4 may be left out: a length with no valid E0 or T0 part has no plan of
//   theirs (§3, Slots);
// - every (n, role) once;
// - an S slot's roles are gate roles; other slots may name any role but the null control's;
// - a list with a copy_f is the null control's (is_null_control): a rehearsal of S1 in which every
//   n has b2_1..3 and copy_1..3, and no other role, with copy_f's plan b2_f's;
// - vdsp only outside S slots, at most once per n, with "vdsp:dft" or "vdsp:fft", "-" for its
//   SHA-256, and an entry point that vDSP takes at n (vdsp::accepts);
// - every other line's tree is one of n, lowers forward and out of place, and its blob's SHA-256
//   is the line's.
// It lowers one plan at a time: an audit plan's blob can be hundreds of MB.
std::string check_list(const length_table &t, slot_id s, mode m, const std::vector<list_row> &rows,
                       const drop_set &drops = {});

// Whether a list is the null control's: any of its roles is a copy_f.
bool is_null_control(const std::vector<list_row> &rows);

// The list's rows by length, ascending.
std::map<std::uint64_t, std::vector<list_row>> by_length(const std::vector<list_row> &rows);

// ---- Candidates ---------------------------------------------------------------------------------

// One timed candidate of a length (§3, Candidates): the plans of one n with the same bytes share
// it, keyed by their SHA-256; vDSP's line is keyed "vdsp"; the A/A twin is keyed "twin"; and each
// of the null control's copies is keyed by its role.
struct candidate_spec {
    std::uint64_t n = 0;
    std::string key;
    std::vector<std::string> roles; // the lines it stands for, in list order; empty for the twin
    std::string tree;               // its lines' tree; the twin's is b2_1's
    std::string sha256;             // its blob's: the key, or b2_1's for the twin; "-" for vDSP
};
inline constexpr const char *kTwinKey = "twin";
inline constexpr const char *kVdspKey = "vdsp";

// The candidates of one length, from its rows: one per key, in ascending key order, then the twin,
// a second copy of b2_1's plan, when b2_1 is listed.
std::vector<candidate_spec> candidates_of(const std::vector<list_row> &rows_of_n);

// ---- Rows ---------------------------------------------------------------------------------------

// cells.tsv's row: one per candidate.
struct cell_row {
    candidate_spec spec;
    std::uint64_t m = 0;    // 0 is written NA
    double T = micro::kNaN; // ns per call, §3's median over the rounds
    std::vector<double> ns; // the accepted rounds' times, in round order
    bool missing = false;
    static std::string header();
    std::string format() const;
};

// The row of a candidate from its length's run_length cell.
cell_row measured_row(const candidate_spec &s, const cell &c);

// The class of n in results/prereg/lengths.tsv ("" for an unlisted n).
std::string class_of(std::uint64_t n);

// times.tsv (docs/outcomes.md §1): n, session, key, t01 to t31, a missing cell NA in all 31.
std::string times_header();
std::string times_line(slot_id s, const cell_row &c);
// gate-times.tsv (docs/gate.md §1), S slots only: per length, n, its class, the session, then T in
// ns of b1fit_1..3, b2_1..3 and the twin, NA where the cell is missing or the role is not listed.
// The null control's copy_f stands in b1fit_f's column.
std::string gate_times_header();
std::string gate_times_line(slot_id s, std::uint64_t n, const std::vector<cell_row> &cells_of_n);

// Whether a length is missing for void rule (c): for an S slot, missing for the gate (a listed
// b1fit_f or b2_f, the copy_f that plays b1fit_f, or the twin, is missing); for the others, missing
// for G (a listed b1fit_1 or b2_1, or the twin). A length with none of these listed is not missing.
bool length_missing(slot_id s, const std::vector<cell_row> &cells_of_n);

// ---- Void rules (b) and (c) ---------------------------------------------------------------------

// The size band of docs/prereg.md §1, from 0: [8, 2^8), [2^8, 2^12), [2^12, 2^16), [2^16, 2^20].
int band_of(std::uint64_t n);
inline constexpr std::array<const char *, 4> kBandNames{"[8,2^8)", "[2^8,2^12)", "[2^12,2^16)",
                                                        "[2^16,2^20]"};

struct void_check {
    // False when the attempt did not reach its end, or in smoke: then (b) and (c) are not judged.
    bool judged = false;
    int logical_batches = 0, still_flagged = 0;
    double flagged_share = micro::kNaN;
    bool b = false;
    int lengths = 0, missing = 0;
    double missing_share = micro::kNaN;
    std::array<int, 4> band_lengths{}, band_missing{};
    bool c = false;
    // Deviation 12's batches that did not run, over every try. (b) counts the attempt's batches, so
    // not these.
    int not_run = 0;
    // (b) and (c) as docs/prereg.md §3 is written, without deviations 12 and 13: from each length's
    // first try alone. Reported; they decide nothing.
    struct written_check {
        int logical_batches = 0, still_flagged = 0, not_run = 0;
        // The flagged share if the batches that did not run had all passed, and if none had.
        double share_min = micro::kNaN, share_max = micro::kNaN;
        // For certain: 1 when even the least share is over 10%, 0 when the most is not, else
        // unknown.
        enum class answer : std::uint8_t { no, yes, unknown } b = answer::unknown;
        int missing = 0; // a length lost whole on its first try counts, whatever came after
        bool c = false;
    } written;
};

// (b) and (c) of an attempt from its counts and cells. complete: every length of the list ran.
void_check judge(slot_id s, const std::vector<cell_row> &cells, std::size_t lengths,
                 int logical_batches, int still_flagged, bool complete, bool smoke);
// Fills v.written from the first tries: first has their batches, tries says which were lost.
void judge_as_written(void_check &v, slot_id s, const std::vector<cell_row> &cells,
                      const std::vector<try_row> &tries, const void_check::written_check &first);
// void.tsv's lines after its header "key\tvalue".
aa::key_values void_lines(const void_check &v);

// ---- Ledger files -------------------------------------------------------------------------------

// Where a length's ledger lines go: part 1, then a new part whenever the next line would bring the
// part to kLedgerFileCap bytes or more. Each part opens with the header.
class ledger_parts {
  public:
    explicit ledger_parts(std::size_t header_bytes, std::uint64_t cap = kLedgerFileCap);
    // The part, from 1, that a line of `bytes` bytes (its newline included) goes in; a part it
    // opens counts its header. Throws std::length_error for a line that no part can hold.
    int place(std::size_t bytes);
    std::uint64_t bytes() const
    {
        return bytes_;
    }

  private:
    std::size_t header_;
    std::uint64_t cap_;
    int part_ = 0;
    std::uint64_t bytes_ = 0; // of the current part
};
// "ledger-<n>-<part>.tsv".
std::string ledger_name(std::uint64_t n, int part);

// ---- The driver ---------------------------------------------------------------------------------

struct options {
    bool slot_set = false;
    slot_id slot = slot_id::s1;
    bool rehearsal = false; // --rehearsal
    bool eval = false;      // --eval (docs/eval.md): the launcher's, for S, E and T slots
    int attempt = 0;
    std::string list; // the plan list's path (not for E0 and T0)
    std::string out;
    bool smoke = false;
    double max_load15 = 1.0;
    int build = 1;               // the binary's build (FCP_SLOT_BUILD)
    bool release_native = false; // a Release build with FCP_NATIVE on
    // The fitted planners' θ files, --b2_f and --b1fit_f: for E0 and T0 parts, and in eval mode,
    // whose preflight plans again (bench/accuracy_file.hpp).
    std::array<std::string, 3> b2, b1fit;
    std::string accuracy; // --accuracy: accuracy-model-v1.tsv, in eval mode only
    // E0 and T0 parts only (bench/part.hpp):
    std::uint64_t n = 0;         // --n, the part's length
    std::string estimate;        // --estimate: θ0, a rehearsed plan's expected time
    std::string vdsp = "none";   // --vdsp: none, dft or fft-else-dft, until model-v1
    bool partial = false;        // --partial: planners left out (smoke)
    bool following_part = false; // --following-part: not the first part of a launcher run
    double time_limit_s = 0;     // --time-limit-s: the part's limit; 0 for none
    // Set by the launcher (docs/launch.md):
    bool handshake = false;      // --handshake: wait for the start record's push before timing
    std::string commit;          // --commit: the commit the launcher runs from (40 hex digits)
    std::string launcher_sha256; // --launcher-sha256: the launcher binary's SHA-256
    int heartbeat_fd = -1;       // --heartbeat-fd: a byte here, at most once a second, as ledger
                                 // lines are written: the watchdog's sign that batches end
    double watchdog_s = 0;       // --watchdog-s: the launcher's watchdog, for the start record
    // Set by fcp_slot's main, not the command line: its pid and its parent's (the launcher's), for
    // rule (d)'s check of an attempt whose launcher ended with it.
    long pid = 0, ppid = 0;
};

mode mode_of(const options &o);
// The records' word for it: "eval", "rehearsal" or "rehearsal smoke".
std::string mode_name(const options &o);
// "" when o's mode may run at all: one of the two; and eval mode only as the launcher starts it
// (the handshake, the commit, the launcher's SHA-256, the heartbeat and the watchdog's time),
// whole, and not for E0 or T0, whose eval mode is not built yet.
std::string mode_refusal(const options &o);

enum class command : std::uint8_t { usage, run };
// The command line without the program's name; o gets what it sets, why says what is wrong.
command parse_args(const std::vector<std::string> &args, options &o, std::string &why);

// fcp_aa's session (session_config{}) with kRounds rounds, or kSmokeRounds in smoke.
session_config session_of(const options &o);
// kSeedBase + attempt.
std::uint64_t seed_of(const options &o);
// Where output may go: smoke never under results/; a rehearsal never under results/raw/, which
// holds slot attempts only. "" when allowed.
std::string out_dir_refusal(const options &o, const std::string &path);

// waits.tsv's row (deviation 13): one window of a wait for a quiet Mac, written as it ends, so that
// the attempt's files change during a wait (rule (d)'s check of a restart dates an attempt by
// them).
struct wait_row {
    int pos = 0;
    std::uint64_t n = 0;
    int attempt = 0; // the try the wait comes before
    quiet_window w;
    double t_us = 0; // the window's end
    static std::string header();
    std::string format() const;
};

struct run_data {
    sentinel_preflight sp;
    std::vector<std::uint64_t> order; // the lengths begun, in the seed's order
    int lengths_done = 0;             // of them, the ones whose rows were made
    std::vector<cell_row> cells;
    std::vector<micro::text_row> times, gate_times;
    std::vector<power_row> power;
    std::vector<std::string> battery; // deviation 5's report, after the last length
    // Entry 17: how long the Mac slept from the opening to the end, which no other time here
    // counts; NaN when unread.
    double slept_s = std::numeric_limits<double>::quiet_NaN();
    int logical_batches = 0, still_flagged = 0;
    int batch_reruns = 0, round_reruns = 0;
    int not_run = 0;                 // logical batches deviation 12 left out
    void_check::written_check first; // the batches of every length's first try
    std::vector<try_row> tries;      // deviation 13: one per try of a length
    std::vector<wait_row> waits;
    int retried = 0, wait_count = 0; // lengths timed again; waits for a quiet Mac
    double wait_s = 0;               // the waits' time in all
    void_check verdict;
};

// Records the binary and the list by their SHA-256, as the start record names them.
struct binary_facts {
    std::string path, sha256;
};

// The files fcp_slot reads besides the plan list, as (option, path): the θ files, --estimate and
// --accuracy, those that are given.
std::vector<std::pair<std::string, std::string>> input_files(const options &o);
// Two lines of a start record for each: its path, and its SHA-256 from shas, in the same order.
void add_input_lines(aa::key_values &kv, const options &o, const std::vector<std::string> &shas,
                     const std::string &home);

// The launcher's lines of a start record: the commit it runs from, its SHA-256 (both "NA (no
// launcher)" without one) and whether the start record's push is awaited.
void add_launcher_lines(aa::key_values &kv, const options &o);

// The record's lines for the values in force (fcp_aa's, less its bootstrap, bound and coverage).
aa::key_values values_lines(const options &o, std::size_t lengths);
// Each preflight check as a line "preflight.<name>", and the sentinel's reference.
void add_preflight_lines(aa::key_values &kv, const std::vector<check> &checks, const run_data &d,
                         const std::string &home);
// The start record's head: the tool, the record, the mode, the slot, the attempt, the build and
// the binary.
aa::key_values record_head(const options &o, const binary_facts &bin, const std::string &home);
// The start record's tail: the host.
void add_host_lines(aa::key_values &kv, const micro::host_facts &host);

// The preflight's record. error, when not empty, is why the sentinel's preflight could not run.
aa::key_values preflight_record(const options &o, const std::vector<check> &checks,
                                const run_data &d, bool reference_ok, const std::string &home,
                                const std::string &utc, const std::string &error = "");
aa::key_values start_record(const options &o, const std::vector<list_row> &rows,
                            const std::string &list_sha256,
                            const std::vector<std::string> &input_shas, const binary_facts &bin,
                            const micro::host_facts &host, const run_data &d,
                            const std::vector<check> &checks, const std::string &home);
aa::key_values end_record(const run_data &d, const std::string &ended_utc, double wall_s, int exit);

struct hooks {
    std::function<bool(std::string &why)> files_absent;
    std::function<std::string(const std::string &)> resolve; // optional
    std::function<std::vector<check>(power_sample *gate)> preflight;
    std::function<bool()> qos;
    // Holds the power assertion of §3 (Void) until the process exits.
    std::function<bool(std::string &why)> hold_power;
    std::function<power_sample()> power;
    std::function<double()> thermal;
    std::function<int()> threads;
    // Optional: ticks the Mac has slept since it started (asleep_ticks), read at the opening and at
    // the end.
    std::function<std::uint64_t()> asleep;
    std::function<bool(std::string &why)> create_files; // after the system checks
    std::function<micro::host_facts()> host;
    std::function<std::string()> utc; // the time now, for the preflight's log
    std::function<binary_facts()> binary;
    std::function<bool(const std::string &path, std::string &hex, std::string &why)> file_sha256;
    // Eval mode: the preflight's check of every plan against accuracy-model-v1.tsv (§3, Attempts),
    // and the lines that file leaves out. Without it, eval mode refuses to start.
    std::function<bool(const std::vector<list_row> &rows, drop_set &drops, std::string &why)>
        accuracy;
    // preflight.tsv and start.tsv: each written once, whole, and closed; false when not.
    std::function<bool(const aa::key_values &)> preflight_out, start_out;
    // Optional, after the start record and before the first timed batch: the launcher's push.
    std::function<bool(std::string &why)> before_timing;
    // Around one length, its tries and the waits between them included: its blobs and its ledger
    // files live between the two.
    std::function<void(std::uint64_t n)> length_begin, length_end;
    std::function<void(const micro::ledger_rec &)> ledger; // one row, into n's ledger files
    // Between lengths, before a wait, after each of its windows and at the end.
    std::function<void(const run_data &)> flush;
    // Sleeps (not spins) for the given seconds, while the attempt waits for a quiet Mac. A full
    // run needs it; smoke never calls it.
    std::function<void(double seconds)> sleep;
    // Optional: after each window of a wait, in which no batch ends: the watchdog's sign of life.
    std::function<void()> alive;
    std::function<void(const std::string &)> say; // one stdout line
    bench_env env;
    std::function<double(std::uint64_t)> to_ns;
    std::function<factory()> sentinel;
    // A candidate's factory: its blob written to a file of its length and read back before each
    // batch, or vdsp::vdsp_factory. Throws when a blob cannot be written.
    std::function<factory(const candidate_spec &)> make_factory;
};

// "" when h.accuracy passes (§3, Attempts: the preflight's check of every plan against
// accuracy-model-v1.tsv), else why not; drops, optional, gets what the file leaves out.
std::string freeze_refusal(const hooks &h, const std::vector<list_row> &rows,
                           drop_set *drops = nullptr);

// A battery read into d.power (deviation 5): kind, the position of the length it comes before (0
// for none) and n, with the read's time from t_origin.
void read_battery(const hooks &h, run_data &d, std::uint64_t t_origin, const char *kind, int pos,
                  std::uint64_t n);

// Deviation 5's report on the reads after the gate's, and entry 17's time asleep since the opening,
// when h.asleep gave asleep_at_open; both into d, for end.tsv.
void report_power(const hooks &h, run_data &d, const power_sample &gate,
                  std::uint64_t asleep_at_open);

// What an attempt's opening leaves for the rest of it.
struct opened {
    std::vector<check> checks;
    power_sample gate;  // the preflight's battery read
    candidate sentinel; // the sentinel's factory, its blob written once
    std::string stop;   // why the opening stopped, as it said; "" when it did not
};
// The start record, built once the preflight has passed; false and why when it cannot be.
using start_values = std::function<bool(const opened &, aa::key_values &kv, std::string &why)>;

// The opening every attempt shares, from its refusals to its first timed batch; 0 to go on, else
// the exit code, as run_slot lists them. `refusal`, when not empty, is the caller's own refusal of
// exit 2 (the list's, or the part's). A part after the first of a launcher run
// (o.following_part) does not check the load average: its check is kept, marked not checked
// (§3, Slots). rng is the attempt's, seeded by the caller; the sentinel's preflight draws from it.
int open_attempt(const length_table &t, const options &o, const std::string &refusal,
                 const std::string &home, const hooks &h, run_data &d, ref::SplitMix64 &rng,
                 opened &op, const start_values &start);

// Runs one attempt and returns its exit code:
// 0 every length ran (void or not: void.tsv says);
// 1 a sentinel batch stayed flagged in the preflight, which then fails: no attempt starts;
// 2 a refusal before anything ran: the table, the list, the mode, the slot's build, the attempt
//   number, --out, or a full run from a build that is not Release with FCP_NATIVE;
// 3 preflight.tsv or start.tsv could not be written, or a length's blob could not be written
//   (the run stops there);
// 4 before_timing failed: nothing was timed;
// 5 the reference guard failed in a full run (smoke reports it and runs on): no attempt starts;
// 6 the preflight, the QoS or the power assertion failed: no attempt starts;
// 8 the output directory is missing or holds an output file, or one cannot be created.
// 2, 6 and 8 time nothing and leave nothing behind.
//
// Order: the refusals of exit 2 (check_list among them), files_absent, the system preflight, qos,
// hold_power, create_files, then rng(seed), a spin of kRefWarmS, the sentinel's preflight and the
// reference guard, preflight_out (also when the preflight fails), start_out, before_timing, the
// shuffle of the lengths, and per length: a battery read, length_begin, its factories, b2_1's probe
// (the twin takes its m), run_length (which probes the rest; deviation 12's rule is on),
// length_end, its rows and a flush. A length lost whole is timed again first, under deviation 13:
// a flush, wait_quiet, a battery read, a spin of kRetryWarmS, then from b2_1's probe on, with the
// same factories. Only its last try's cells are kept; the batches of every try count in void rule
// (b). Then the final battery read, the verdict and a flush. No time from the attempt is said:
// only progress, flag counts and the waits' lengths (§3, Blind).
int run_slot(const length_table &t, const options &o, const std::vector<list_row> &rows,
             const std::string &home, std::uint64_t t_origin, const hooks &h, run_data &d);

} // namespace fcp::bench::slot
