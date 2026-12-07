// fcp_micro's logic (bench/micro_main.cpp): Stage A of the cost model (docs/plan.md §3), the
// microbenchmarks. docs/stage-a.md fixes the grids, the procedure and the output; it was committed
// before this code and before any Stage A run, as docs/prereg.md §2 (Kernels) asks.
//
// Every timed plan is a one-op plan or a chain of COPY ops whose header n is a train or an
// unlisted length (header_ok), never a test or stress length; the generic direct DFT runs only at
// radices that are train or unlisted lengths. The machine loops are not plans and have no n. No
// option names a length or a case.
//
// Everything here but the loops' and plans' own work is pure logic or a driver behind injected
// hooks: no clock, file or system call of its own, so the unit tests drive it with fakes and time
// nothing.
#pragma once

#include "aa_config.hpp"
#include "clockdiag.hpp"
#include "clockdiag2.hpp"
#include "fcp/plan.hpp"
#include "harness.hpp"
#include "lengths.hpp"
#include "power.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace fcp::bench::micro {

using clockdiag::kNaN;

// ---- Values fixed before any run (docs/stage-a.md) ----------------------------------------------

inline constexpr std::uint64_t kDefaultSeed = 0x4643505354474131ULL; // 'FCPSTGA1'
inline constexpr int kMaxRunNumber = 9; // --run 1 to 9; run K's seed is kDefaultSeed + K - 1
inline constexpr int kRounds = 11;
inline constexpr int kSmokeRounds = 3;
inline constexpr std::size_t kGroupMax = 24;
inline constexpr double kIncompleteShare = 0.25;
inline constexpr std::uint64_t kChaseSeed = 0x4643504348415345ULL;  // 'FCPCHASE'
inline constexpr std::uint64_t kGatherSeed = 0x4643504741544852ULL; // 'FCPGATHR'
inline constexpr std::uint64_t kChaseNodeBytes = 128;

inline constexpr std::array<unsigned, 7> kCodeletRadices{2, 3, 4, 5, 7, 8, 16};
inline constexpr std::array<unsigned, 15> kGenericRadices{2,  3,  5,  7,  11, 16, 19, 23,
                                                          27, 31, 36, 43, 47, 49, 64};
inline constexpr std::array<std::uint32_t, 9> kChainOps{1, 2, 4, 8, 16, 32, 64, 128, 256};
inline constexpr std::array<std::uint32_t, 3> kChainElems{3, 12, 48};

enum class level : std::uint8_t { none, l1, l2, dram };
const char *name(level l);
// The target n of a level: 1024, 65536 or 2097152; 0 for none.
std::uint64_t target_of(level l);

// ---- The grid -----------------------------------------------------------------------------------

// The page's rule for a plan's header n: a train or an unlisted length of t, never a test or a
// stress length, and nothing if the table did not parse. Stricter than dev_may_time.
bool header_ok(const length_table &t, std::uint64_t n);

// The first n >= target that header_ok allows (target itself if it does).
std::uint64_t first_ok(const length_table &t, std::uint64_t target);

// The geometric grid: floor(2^(j/q) + 1/2) for j = 6q to 21q, each moved up by first_ok.
std::vector<std::uint64_t> geometric(const length_table &t, int q);

// The stride sweep's 38 strides, ascending.
std::vector<std::uint32_t> strides();

// The chase's 29 sizes in nodes: floor(2^(j/2) + 1/2) for j = 10 to 38.
std::vector<std::uint64_t> chase_sizes();

struct case_spec {
    std::string id;    // unique
    std::string unit;  // what the cases are cut into groups by: 25 of them (docs/stage-a.md)
    std::string suite; // the page's suite
    std::string op;    // a loop's name, or COPY, ZERO, CMUL, ADDB, DFT
    std::string kind = "-";
    std::string layout = "-";
    level lv = level::none;
    std::uint32_t radix = 0;  // DFT ops
    std::uint32_t stride = 0; // stride cases
    std::uint32_t block = 0;  // B of vec and staged; e of a chain
    std::uint64_t count = 0;  // K, V, c, the ops of a chain or the chase's nodes
    std::uint64_t n = 0;      // the header n; 0 for a machine loop
    std::uint64_t elements = 0, units = 0;
    std::string per = "op"; // what one unit is
    int group = -1;

    bool is_plan() const
    {
        return n != 0;
    }
    static std::string header();
    std::string format() const;
};

// Every case of docs/stage-a.md, in its tables' order, with its group.
std::vector<case_spec> grid(const length_table &t);
// --smoke's cases: the first case of each unit, in grid order, cut into groups as a unit is.
std::vector<case_spec> smoke_grid(const length_table &t);
// The cases of each group, by group number (indices into cases).
std::vector<std::vector<std::size_t>> groups_of(const std::vector<case_spec> &cases);

// The plan of a plan case: forward, out of place, as the page gives it. Throws std::logic_error
// for a machine loop.
format::plan plan_of(const case_spec &c);

// The chase's cycle: next[i] is the node after node i, one cycle through all L nodes (Sattolo,
// SplitMix64(kChaseSeed ^ L)).
std::vector<std::uint32_t> chase_cycle(std::uint64_t nodes);
// The gather grid's PERM tables: the identity, or Fisher-Yates with SplitMix64(kGatherSeed ^ n).
std::vector<std::uint32_t> perm_table(std::uint64_t n, bool random);

// A machine loop's factory (bench/micro_loops.cpp): each instance allocates its memory at
// 128 * below(kOffsetSlots) bytes into a fresh allocation, as plan instances do. Throws
// std::logic_error for a plan case.
factory loop_factory(const case_spec &c);

// ---- Rows and statistics ------------------------------------------------------------------------

// The id ledger rows and cases.tsv give a group's round marker, as run_length writes it.
inline constexpr const char *kRoundId = "round";

// ledger.tsv's row: the group, then clock-diag-2's columns (n is the case's header n, 0 for a
// machine loop and for a round's marker, and the sentinel's 1024).
struct ledger_rec {
    int group = -1;
    ledger_row r;
    double t_us = kNaN;
    static std::string header();
    std::string format() const;
};

// Cycles and instructions per unit of one case: the median, over its accepted batches in the kept
// round tries, of (count / m) / units. A kept round try has no round marker row. NaN without
// such a batch.
struct per_unit {
    double cycles = kNaN, instructions = kNaN;
};
per_unit unit_costs(const std::vector<ledger_row> &rows, const std::string &id, double units);

struct case_row {
    case_spec spec;
    std::uint64_t m = 0; // 0 is written NA
    double T = kNaN;     // ns per call, §3's median
    double T_unit = kNaN, cyc_unit = kNaN, ins_unit = kNaN;
    bool missing = false;
    bool timed = false; // its group ran
    static std::string header();
    std::string format() const;
};

// The row of a case from its group's run_length result (cell k) and ledger rows.
case_row measured_row(const case_spec &s, const cell &c, const std::vector<ledger_row> &rows);

// Whether more than kIncompleteShare of the cases are missing; a case whose group never ran
// counts as missing.
bool incomplete(const std::vector<case_row> &rows, std::size_t cases);

// summary.tsv's header.
std::string summary_header();
// summary.tsv after its header: per suite the cases and the missing ones, then the '#' lines
// (the logical batches still flagged after their re-runs, incomplete, and that Stage A has no
// pass or fail).
std::vector<std::string> summary_lines(const std::vector<case_spec> &cases,
                                       const std::vector<case_row> &rows, int still_flagged,
                                       int logical_batches);

// ---- The driver ---------------------------------------------------------------------------------

struct options {
    bool smoke = false;
    int run = 1;
    std::string out;
    double max_load15 = 1.0;
    bool release_native = false; // the build: Release with FCP_NATIVE on
};

enum class command : std::uint8_t { usage, run, list };
// The command line without the program's name; o gets what it sets.
command parse_args(const std::vector<std::string> &args, options &o);

// fcp_aa's session (session_config{}) with kRounds rounds, or kSmokeRounds in smoke.
session_config session_of(const options &o);
// kDefaultSeed + run - 1.
std::uint64_t seed_of(const options &o);

struct host_facts {
    std::string hw_model, cpu_brand, macos_version, macos_build, build_type;
    bool native = false;
    std::string started_utc;
};

// A line of text as tsv_file::rows writes it.
struct text_row {
    std::string text;
    const std::string &format() const
    {
        return text;
    }
};

struct run_data {
    sentinel_preflight sp;
    std::vector<int> order; // the groups as timed
    std::vector<ledger_rec> ledger;
    std::vector<case_row> cases;
    std::vector<power_row> power;
    std::vector<text_row> summary; // filled at the end
    int logical_batches = 0, still_flagged = 0;
};

aa::key_values config_head(const options &o, const std::vector<case_spec> &cases,
                           const std::vector<check> &checks, const host_facts &host,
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
    std::function<host_facts()> host;
    // Writes and flushes lines of config.tsv; false when the file is not whole.
    std::function<bool(const aa::key_values &)> config;
    std::function<void(const run_data &)> flush;  // after the preflight and between groups
    std::function<void(const std::string &)> say; // one stdout line
    bench_env env;
    std::function<double(std::uint64_t)> to_ns;
    // The sentinel: planner::plan(1024)'s blob, read from its file before each batch.
    std::function<factory()> sentinel;
    // Optional: before a group's factories are made, and after its run_length (or the exception
    // that stopped it); the blobs of a group live between the two.
    std::function<void(int group)> group_begin, group_end;
    // A case's factory: a plan case's blob is written to a file of its group and read back before
    // each batch; a machine loop's is loop_factory. Throws when a blob cannot be written.
    std::function<factory(const case_spec &)> make_factory;
};

// Runs the session over cases (grid(t), or smoke_grid(t) in smoke) and returns its exit code, as
// fcp_context's: 0 every group ran; 1 a sentinel batch stayed flagged in the preflight; 2 a
// table, case, build, run number or --out refusal; 3 config.tsv could not be written, so nothing
// was timed, or a group's blob could not be written, so the run stopped there; 5 the reference
// guard failed in a full run (smoke reports it and runs on); 6 the preflight or QoS failed; 8 the
// output directory missing, an output file there, or one that cannot be created. 2, 6 and 8 time
// nothing and leave nothing behind.
//
// Order: the refusals of exit 2, files_absent, preflight, qos, create_files, config, then fcp_aa's
// steps: rng(seed), a spin of kRefWarmS, the sentinel's preflight, the reference guard, the
// shuffle of the groups, and per group a battery read, group_begin, its factories, run_length
// (which probes each case first), group_end and its rows.
int run_micro(const length_table &t, const options &o, const std::vector<case_spec> &cases,
              const std::string &home, std::uint64_t t_origin, const hooks &h, run_data &d);

// --list: cases.tsv's static columns for every case, header first.
std::vector<std::string> list_lines(const length_table &t);

} // namespace fcp::bench::micro
