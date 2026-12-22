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
#include "bounds.hpp"
#include "fcp/plan.hpp"
#include "harness.hpp"
#include "lengths.hpp"
#include "micro.hpp"
#include "power.hpp"
#include "quiet.hpp"
#include "vdsp.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <istream>
#include <set>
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
// A run may be timed in parts, on different nights (below): part P's seed is the run's plus
// (P - 1) * 256, 'FCPSTGC3' for part 2 of run 3.
inline constexpr int kMaxParts = 20;
// The exit of a part that a person stopped with SIGINT, SIGTERM or SIGHUP.
inline constexpr int kStoppedExit = 9;

// A length lost whole is timed again after a wait for a quiet Mac: bench/quiet.hpp has the rule and
// its values.

// ---- The plan list ------------------------------------------------------------------------------

// A line of the plan list: n, id and the tree in its canonical text (planner::to_text), or one of
// vDSP's entry points, or one side of the core's -fbounds-safety cost (both below).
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

// What -fbounds-safety costs the core (bench/bounds.hpp): a line whose tree is "bounds:WORK TREE",
// with WORK one of bounds::name's, times that work on TREE's plan. The fits refuse such a line, as
// they do vDSP's.
struct bounds_line {
    bounds::work what{};
    plan_spec plan; // the line with TREE alone
};
bool is_bounds(const plan_spec &p);
// Throws std::invalid_argument for a line that is not "bounds:WORK TREE" with a known WORK.
bounds_line bounds_line_of(const plan_spec &p);

// The plan of a list line: its tree lowered forward and out of place. Throws what from_text and
// lower throw, and std::invalid_argument for a tree of another length, a vDSP line or a bounds
// line.
format::plan plan_of(const plan_spec &p);

// "" when the list may be timed, else why not: the length table must parse, and the list must be
// non-empty; every n a train length of t; every (n, id) once; every tree one of n, lowerable
// forward and out of place, or a vDSP entry point that vDSP takes at n, or a bounds line of such a
// tree; no two plans of one n with the same bytes, and no entry point or bounds line twice at one
// n; at most kGroupMax lines of one n. It lowers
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

// Whether more than kIncompleteShare of the plans are missing; a plan whose length never ran
// counts as missing.
bool incomplete(const std::vector<cell_row> &rows, std::size_t plans);

// A row of cells.tsv as it is read back, by the fits and by a later part of the run.
struct cell_line {
    std::uint64_t n = 0;
    std::string id;
    std::string t_ns;   // the T column as written (NA when missing)
    std::string status; // timed, missing or not_run
    std::string tree;
};

// The rows of a cells.tsv text. Throws std::invalid_argument unless its first line is
// cell_row::header() and every other line has that many columns, with a decimal n. A last line
// without its newline is dropped: a killed run can leave one, and its length is not finished.
std::vector<cell_line> parse_cells(std::istream &in);

// summary.tsv's header, and its lines after it: per size band (docs/prereg.md §1; a length below
// 8 counts in the first) the lengths, the plans and the missing ones, then the '#' lines.
std::string summary_header();
std::vector<std::string> summary_lines(const std::vector<plan_spec> &plans,
                                       const std::vector<cell_row> &rows, int still_flagged,
                                       int logical_batches);

// ---- A run in parts -----------------------------------------------------------------------------
//
// docs/stage-b.md §3: a run that was stopped, or killed, carries on as another part, in a directory
// of its own. A part times the lengths that no earlier part has finished, whole: its own preflight,
// sentinel and reference, and a shuffled order of those lengths from its own seed.

struct earlier_part {
    std::string dir;               // as --continue gives it
    aa::key_values config;         // config.tsv's lines
    std::vector<cell_line> cells;  // cells.tsv's
    std::set<std::uint64_t> tried; // the lengths with a line in tries.tsv
};
// Reads a part's three files. Throws std::invalid_argument for one that fcp_stageb did not write.
// A last line without its newline is dropped, as parse_cells does.
earlier_part parse_part(const std::string &dir, std::istream &config, std::istream &cells,
                        std::istream &tries);

// "" when the parts are parts 1, 2, ... of one full run, else why not: each has fcp_stageb's
// config.tsv in full mode with its number in this order (none is part 1), and every line of part
// 1's that is not of a part's own (its seed, times, preflight, load limit and paths, and what the
// end of a run adds) is the same in all of them. So they agree on the run, the plans, every
// threshold, the Mac, its macOS and the build type.
std::string same_run(const std::vector<earlier_part> &parts);

// The cells of the lengths the parts finished, in the parts' order. A length is finished once both
// files have it: fcp_stageb writes its cells only when it was timed, or lost for good, and before
// its line in tries.tsv. Throws std::invalid_argument when two parts finished the same length.
std::vector<cell_line> finished_cells(const std::vector<earlier_part> &parts);

// ---- The driver ---------------------------------------------------------------------------------

struct options {
    bool smoke = false;
    int run = 1;
    std::vector<std::string> continues; // --continue: the run's earlier parts, in order
    std::string plans;                  // the plan list's path
    std::string out;
    double max_load15 = 1.0;
    bool release_native = false; // the build: Release with FCP_NATIVE on
};

enum class command : std::uint8_t { usage, run };
// The command line without the program's name; o gets what it sets.
command parse_args(const std::vector<std::string> &args, options &o);

// fcp_aa's session (session_config{}) with kRounds rounds, or kSmokeRounds in smoke.
session_config session_of(const options &o);
// kDefaultSeed + run - 1, plus 256 for each earlier part.
std::uint64_t seed_of(const options &o);

struct run_data {
    sentinel_preflight sp;
    std::vector<int> order; // the groups as timed
    std::vector<micro::ledger_rec> ledger;
    std::vector<cell_row> cells;
    std::vector<power_row> power;
    std::vector<micro::text_row> summary; // filled at the end
    std::vector<try_row> tries;
    std::vector<cell_row> before; // the lengths that earlier parts finished; not written again
    int logical_batches = 0, still_flagged = 0;
    int retried = 0, waits = 0; // lengths timed again; waits for a quiet Mac
    double wait_s = 0;          // the waits' time in all
};

// lengths_before: the lengths that earlier parts finished.
aa::key_values config_head(const options &o, const std::vector<plan_spec> &plans,
                           const std::vector<check> &checks, const micro::host_facts &host,
                           const std::string &home, std::size_t lengths_before = 0);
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
    // Optional: whether a person asked the run to stop. It is asked after each batch, before each
    // length and after each window of a wait.
    std::function<bool()> stop_asked;
    // A plan's factory: its blob (plan_of) is written to a file of its length and read back before
    // each batch; a vDSP line's is vdsp::vdsp_factory, and a bounds line's bounds::work_factory.
    // Throws when a blob cannot be written.
    std::function<factory(const plan_spec &)> make_factory;
};

// Runs the session over plans (the whole list, or smoke_plans of it in smoke) and returns its exit
// code, as fcp_micro's: 0 every length ran; 1 a sentinel batch stayed flagged in the preflight; 2
// a table, list, build, run number or --out refusal; 3 config.tsv could not be written, so nothing
// was timed, or a length's blob could not be written, so the run stopped there; 5 the reference
// guard failed in a full run (smoke reports it and runs on); 6 the preflight or QoS failed; 8 the
// output directory missing, an output file there, or one that cannot be created; kStoppedExit a
// person stopped it: the length under way is not finished, and the others are whole. 2, 6 and 8
// time nothing and leave nothing behind.
//
// before: the run's earlier parts, one for each of o.continues. Their finished lengths are not
// timed again, and the summary counts them. Refused with exit 2 unless same_run holds, this part
// would be the next of it, their cells are of this list, and a length is left.
//
// Order: the refusals of exit 2 (check_plans among them), files_absent, preflight, qos,
// create_files, config, then fcp_aa's steps: rng(seed), a spin of kRefWarmS, the sentinel's
// preflight, the reference guard, the shuffle of the lengths, and per length a battery read,
// group_begin, its factories, run_length (which probes each plan first), group_end and its rows.
// A length lost whole is followed by a wait for a quiet Mac, a battery read (kind length_retry), a
// spin of kRetryWarmS and another try from group_begin, as kLengthTries and the waits allow; its
// rows are the last try's.
int run_stageb(const length_table &t, const options &o, const std::vector<plan_spec> &plans,
               const std::string &home, std::uint64_t t_origin, const hooks &h, run_data &d,
               const std::vector<earlier_part> &before = {});

} // namespace fcp::bench::stageb
