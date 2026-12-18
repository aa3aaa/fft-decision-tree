// fcp_stageb's logic (bench/stageb_main.cpp): Stage B of the cost model (docs/plan.md §3), whole
// plans timed on train lengths. docs/stage-b.md gives the procedure and the output. It times a
// list of plans it is given; which plans Stage B times (docs/fit.md §4) is decided elsewhere.
//
// Every plan is a tree of a train length, lowered forward and out of place, and timed whole: no
// node of it is timed on its own (docs/prereg.md §2, the node rule). The tool refuses any other
// length before anything runs.
//
// Everything here but the plans' own work is pure logic or a driver behind injected hooks: no
// clock, file or system call of its own, so the unit tests drive it with fakes and time nothing.
// It follows fcp_micro's driver (bench/micro.hpp) step for step, with lengths for groups.
#pragma once

#include "aa_config.hpp"
#include "fcp/plan.hpp"
#include "harness.hpp"
#include "lengths.hpp"
#include "micro.hpp"
#include "power.hpp"
#include "vdsp.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <istream>
#include <string>
#include <vector>

namespace fcp::bench::stageb {

// ---- Values fixed before any run ----------------------------------------------------------------

inline constexpr std::uint64_t kDefaultSeed = 0x4643505354474231ULL; // 'FCPSTGB1'
inline constexpr int kMaxRunNumber = 9; // --run 1 to 9; run K's seed is kDefaultSeed + K - 1
inline constexpr int kRounds = 11;      // the M4 design, agreed 7 Dec
inline constexpr int kSmokeRounds = 3;
// The most plans of one length: 16 top plans shared by the three seeds, and 10 neighbours and 6
// random plans for each seed (docs/fit.md §4).
inline constexpr std::size_t kGroupMax = 64;
inline constexpr double kIncompleteShare = 0.25;

// A length lost whole (a round whose tries all carried a round flag, 4 or 6: every plan of it
// missing) is timed again, from its probes, after a wait for a quiet Mac: the session sleeps in
// windows of kQuietWindowS until kQuietWindows of them in a row had host load at most flag 4's h,
// or until the wait has lasted kQuietWaitMaxS, then spins kRetryWarmS and times the length again.
// Runs 1 and 2 lost most of their lengths to two of Spotlight's tasks (docs/stage-b.md §9). A
// length is timed at most kLengthTries times. A wait ends after the window that reaches its limit,
// the lesser of kQuietWaitMaxS and what is left of kQuietWaitTotalS for the run; once less than a
// window of that is left, a lost length is not timed again. Only the last try's cells count. The
// wait decides nothing: the flags of the next try do. Smoke times each length once.
inline constexpr int kLengthTries = 3;
inline constexpr double kQuietWindowS = 30;
inline constexpr int kQuietWindows = 10;
inline constexpr double kQuietWaitMaxS = 3 * 3600.0;
inline constexpr double kQuietWaitTotalS = 8 * 3600.0;
// After a sleep the scheduler puts the thread on an E-core and can take seconds to move it back
// (bench/harness.hpp, round_pause_s), so a try after a wait opens with a longer spin than
// fcp_aa's kRefWarmS.
inline constexpr double kRetryWarmS = 10;

// ---- The plan list ------------------------------------------------------------------------------

// A line of the plan list: n, id and the tree in its canonical text (planner::to_text), or one of
// vDSP's entry points (below).
struct plan_spec {
    std::uint64_t n = 0;
    std::string id;
    std::string tree;
    int group = -1; // the place of n among the list's lengths, ascending, from 0
};

// Reads a plan list: tab-separated, '#' lines and empty lines skipped, the header "n id tree"
// first. Throws std::invalid_argument, naming the line, for a malformed line, an id outside
// [A-Za-z0-9_.-] or longer than 40, the ids "sentinel" and "round", or an n of more than 9 digits.
// The groups are set. It checks nothing that needs the planner or the length table: check_plans
// does.
std::vector<plan_spec> read_plans(std::istream &in);

// vDSP's entry points as candidates (docs/vdsp.md): a line whose tree is "vdsp:dft" or "vdsp:fft"
// is timed through that entry point (vdsp::vdsp_factory), forward and out of place, in place of a
// plan. They are there for the train timing that fixes the entry-point rule; they have no plan
// bytes, and the fits refuse them.
bool is_vdsp(const plan_spec &p);

// The entry point a vDSP line names. Throws std::invalid_argument for a tree that starts "vdsp:"
// and is neither of the two, or that does not start so.
vdsp::entry vdsp_entry_of(const plan_spec &p);

// The plan of a list line: its tree lowered forward and out of place. Throws what from_text and
// lower throw, and std::invalid_argument for a tree of another length or a vDSP line.
format::plan plan_of(const plan_spec &p);

// "" when the list may be timed, else why not: the length table must parse, and the list must be
// non-empty; every n a train length of t; every (n, id) once; every tree one of n, lowerable
// forward and out of place, or a vDSP entry point that vDSP takes at n; no two plans of one n with
// the same bytes, and no entry point twice at one n; at most kGroupMax lines of one n. It lowers
// every plan, one length at a time, and compares plans by a hash of their bytes (in full when two
// hashes match), so it holds at most two plans' bytes at once.
std::string check_plans(const length_table &t, const std::vector<plan_spec> &plans);

// --smoke's plans: the first plan of each length, in list order.
std::vector<plan_spec> smoke_plans(const std::vector<plan_spec> &plans);

// The plans of each group, by group number (indices into plans).
std::vector<std::vector<std::size_t>> groups_of(const std::vector<plan_spec> &plans);

// ---- Rows ---------------------------------------------------------------------------------------

// cells.tsv's row: one per plan.
struct cell_row {
    plan_spec spec;
    std::uint64_t m = 0;    // 0 is written NA
    double T = micro::kNaN; // ns per call, §3's median over the rounds
    double cycles = micro::kNaN, instructions = micro::kNaN; // per call (micro::unit_costs)
    bool missing = false;
    bool timed = false; // its length ran
    static std::string header();
    std::string format() const;
};

// The row of a plan from its length's run_length result (cell k) and ledger rows.
cell_row measured_row(const plan_spec &s, const cell &c, const std::vector<ledger_row> &rows);

// tries.tsv's row: one per try of a length. The wait is the one before the try: none before a
// length's first try, else quiet (kQuietWindows quiet windows in a row) or timeout
// (kQuietWaitMaxS, or what was left of kQuietWaitTotalS). A try's ledger rows are those of its
// group from its t_us to the next try's.
struct try_row {
    int pos = 0, group = -1;
    std::uint64_t n = 0;
    int attempt = 0; // 0 is the length's first try
    std::string wait_end = "none";
    double wait_s = 0;
    int windows = 0;
    double t_us = micro::kNaN; // the try's start, before its battery read
    bool lost = false;         // every plan missing
    bool stopped = false;      // a blob could not be written or read back: the run's exit 3
    static std::string header();
    std::string format() const;
};

// Whether more than kIncompleteShare of the plans are missing; a plan whose length never ran
// counts as missing.
bool incomplete(const std::vector<cell_row> &rows, std::size_t plans);

// summary.tsv's header, and its lines after it: per size band (docs/prereg.md §1; a length below
// 8 counts in the first) the lengths, the plans and the missing ones, then the '#' lines.
std::string summary_header();
std::vector<std::string> summary_lines(const std::vector<plan_spec> &plans,
                                       const std::vector<cell_row> &rows, int still_flagged,
                                       int logical_batches);

// ---- The driver ---------------------------------------------------------------------------------

struct options {
    bool smoke = false;
    int run = 1;
    std::string plans; // the plan list's path
    std::string out;
    double max_load15 = 1.0;
    bool release_native = false; // the build: Release with FCP_NATIVE on
};

enum class command : std::uint8_t { usage, run };
// The command line without the program's name; o gets what it sets.
command parse_args(const std::vector<std::string> &args, options &o);

// fcp_aa's session (session_config{}) with kRounds rounds, or kSmokeRounds in smoke.
session_config session_of(const options &o);
// kDefaultSeed + run - 1.
std::uint64_t seed_of(const options &o);

struct run_data {
    sentinel_preflight sp;
    std::vector<int> order; // the groups as timed
    std::vector<micro::ledger_rec> ledger;
    std::vector<cell_row> cells;
    std::vector<power_row> power;
    std::vector<micro::text_row> summary; // filled at the end
    std::vector<try_row> tries;
    int logical_batches = 0, still_flagged = 0;
    int retried = 0, waits = 0; // lengths timed again; waits for a quiet Mac
    double wait_s = 0;          // the waits' time in all
};

aa::key_values config_head(const options &o, const std::vector<plan_spec> &plans,
                           const std::vector<check> &checks, const micro::host_facts &host,
                           const std::string &home);
aa::key_values config_tail(const run_data &d, const std::string &ended_utc, double wall_s,
                           int exit);

struct hooks {
    std::function<bool(std::string &why)> files_absent;
    std::function<std::string(const std::string &)> resolve; // optional
    std::function<std::vector<check>(power_sample *gate)> preflight;
    std::function<bool()> qos;
    std::function<power_sample()> power;
    std::function<double()> thermal;
    std::function<int()> threads;
    std::function<bool(std::string &why)> create_files; // after the preflight
    std::function<micro::host_facts()> host;
    // Writes and flushes lines of config.tsv; false when the file is not whole.
    std::function<bool(const aa::key_values &)> config;
    std::function<void(const run_data &)> flush;  // after the preflight and between lengths
    std::function<void(const std::string &)> say; // one stdout line
    bench_env env;
    std::function<double(std::uint64_t)> to_ns;
    // The sentinel: planner::plan(1024)'s blob, read from its file before each batch.
    std::function<factory()> sentinel;
    // Optional: before a length's factories are made, and after its run_length (or the exception
    // that stopped it); the blobs of a length live between the two.
    std::function<void(int group)> group_begin, group_end;
    // Sleeps (not spins) for the given seconds, while the session waits for a quiet Mac. A full
    // run needs it; smoke never calls it.
    std::function<void(double seconds)> sleep;
    // A plan's factory: its blob (plan_of) is written to a file of its length and read back before
    // each batch; a vDSP line's is vdsp::vdsp_factory. Throws when a blob cannot be written.
    std::function<factory(const plan_spec &)> make_factory;
};

// Runs the session over plans (the whole list, or smoke_plans of it in smoke) and returns its exit
// code, as fcp_micro's: 0 every length ran; 1 a sentinel batch stayed flagged in the preflight; 2
// a table, list, build, run number or --out refusal; 3 config.tsv could not be written, so nothing
// was timed, or a length's blob could not be written, so the run stopped there; 5 the reference
// guard failed in a full run (smoke reports it and runs on); 6 the preflight or QoS failed; 8 the
// output directory missing, an output file there, or one that cannot be created. 2, 6 and 8 time
// nothing and leave nothing behind.
//
// Order: the refusals of exit 2 (check_plans among them), files_absent, preflight, qos,
// create_files, config, then fcp_aa's steps: rng(seed), a spin of kRefWarmS, the sentinel's
// preflight, the reference guard, the shuffle of the lengths, and per length a battery read,
// group_begin, its factories, run_length (which probes each plan first), group_end and its rows.
// A length lost whole is followed by a wait for a quiet Mac, a battery read (kind length_retry), a
// spin of kRetryWarmS and another try from group_begin, as kLengthTries and the waits allow; its
// rows are the last try's.
int run_stageb(const length_table &t, const options &o, const std::vector<plan_spec> &plans,
               const std::string &home, std::uint64_t t_origin, const hooks &h, run_data &d);

} // namespace fcp::bench::stageb
