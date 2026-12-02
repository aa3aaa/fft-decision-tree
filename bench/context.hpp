// fcp_context's logic (bench/context_main.cpp): the "context matters" test of docs/plan.md's M2
// row, a codelet at its in-parent strides against the same work with unit batch strides. It is
// exploratory and has no pass or fail. docs/context-test.md fixes what is measured and what is
// reported before any run.
//
// A node is one pass of a parent's plan, and timing it counts as timing its radix in that context
// (docs/prereg.md section 2, node rule). The gate lets through single codelet passes of 7-smooth
// train-length parents only, so no test, stress or unlisted length is ever a parent, and no GENERIC
// node and no run of several passes is ever timed. Of the codelets' radices only 8 is a test
// length. Its passes are timed only with --radix8-unit, and then on both sides: the Kernels rule of
// the same section lets this test time that codelet at in-parent strides, and the unit side is the
// author's choice 1 in docs/context-test.md. No option names a length.
//
// Everything here is pure logic or a driver behind injected hooks: no clock, file or system call of
// its own, so the unit tests drive it with fakes and time nothing.
#pragma once

#include "aa_config.hpp"
#include "clockdiag2.hpp"
#include "fcp/plan.hpp"
#include "harness.hpp"
#include "lengths.hpp"
#include "power.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fcp::bench::context {

using clockdiag::kNaN;
using clockdiag2::blob_ptr;

// ---- Values fixed before any run (docs/context-test.md) -----------------------------------------

inline constexpr std::uint64_t kDefaultSeed = 0x4643504354585431ULL; // 'FCPCTXT1'
inline constexpr int kMaxRunNumber = 9; // --run 1 to 9; run K's seed is kDefaultSeed + K - 1
// The unit plan's contiguous runs, in elements: 8 KiB per array.
inline constexpr std::uint32_t kMaxRun = 1024;
// A run is reported as incomplete when more than this share of its timed passes is missing.
inline constexpr double kIncompleteShare = 0.25;
// The codelets (docs/prereg.md section 2, Kernels). 8 is the only one that is a test length.
inline constexpr std::array<unsigned, 7> kCodeletRadices{2, 3, 4, 5, 7, 8, 16};
// Smoke mode: three parents, three rounds, output never under results/.
inline constexpr std::array<std::uint64_t, 3> kSmokeParents{1024, 2016, 65536};
inline constexpr int kSmokeRounds = 3;

// ---- The gate -----------------------------------------------------------------------------------

struct node_ref {
    std::size_t first_op = 0;
    std::size_t n_ops = 1;
};

enum class refusal : std::uint8_t {
    none,
    table,             // the lengths table did not parse
    parent_test,       // a test-A or test-B length
    parent_stress,     // a stress length
    parent_unlisted,   // not in the table
    parent_not_smooth, // a prime factor above 7, so planner::plan has no plan
    multi_op,          // a run of several ops: a transform of their product in its context
    bad_index,         // no such op
    opcode,            // not a DFT
    generic,           // the GENERIC direct DFT, at any radix
    tw_out,            // twiddles on the outputs, which planner::plan never makes
    radix,             // no codelet of that radix
    indexed,           // a slot that is not AFFINE, or an AUX that is no slice of a COMPLEX table
    same_buffer,       // SRC and DST in one buffer
    partial,           // the op does not cover all n elements from offset 0
    whole_plan,        // the radix is n: there are no in-parent strides
    dims,              // four loops, so the unit plan has no room for its block loop
};
const char *name(refusal r);

// none only for a 7-smooth train length. Stricter than length_table::dev_may_time.
refusal refuse_parent(const length_table &t, std::uint64_t n);
// The parent first, then the node, in refusal's order. none only for one codelet pass, without
// twiddles or with twiddles on the inputs, that reads all of one buffer and writes all of another.
refusal refuse_node(const length_table &t, const format::plan &parent, node_ref node);

// ---- The two one-op plans of a pass -------------------------------------------------------------

// The largest divisor b of v with r * b <= kMaxRun (1 if none is larger).
std::uint32_t block_of(std::uint32_t v, std::uint32_t r);

// The pass as its parent runs it ("ctx"): the parent's n, direction and op record, reading IN and
// writing OUT, with the slice of the parent's twiddle table that the op reads. Counts, strides and
// inners are the parent's.
// Throws std::logic_error for a node that refuse_node refuses on the built-in table.
format::plan in_parent_plan(const format::plan &parent, std::size_t op);

// The same butterflies with unit batch strides ("unit"): ctx's batch loop of V cut into V / B runs
// of B = block_of(V, r), each reading and writing r * B contiguous elements, with the same twiddle
// entries in the same order. Throws std::logic_error for a plan in_parent_plan cannot give.
format::plan unit_plan(const format::plan &ctx);

// Whether the codelet runs its vectorised loop on this op: batch stride 1 on SRC and DST, and on a
// twiddle AUX 1 or 0 (core/codelets/codelets.c). Otherwise it runs its general loop.
bool vector_loop(const format::op &o);

// The canonical blob of one of the two plans. Throws std::logic_error unless the n in the blob's
// header is parent_n and that is a train length of t.
blob_ptr make_blob(const length_table &t, const format::plan &p, std::uint64_t parent_n);

// ---- The passes of a parent ---------------------------------------------------------------------

// Decided in this order: refused, identical, radix8_unit_off, timed.
enum class pass_status : std::uint8_t {
    timed,
    identical,       // ctx and unit are the same bytes, so they would share one candidate
    radix8_unit_off, // a radix-8 pass without --radix8-unit (N = 8 is a test length)
    refused,
};
const char *name(pass_status s);

struct pass_spec {
    std::uint64_t n = 0;      // the parent's
    int pass = 0, passes = 0; // pass from 1
    pass_status status = pass_status::refused;
    refusal why = refusal::none;
    format::op ctx;               // when refused, the parent's op as it is
    format::op unit;              // default when refused
    std::uint32_t block = 0;      // unit's B; 0 when refused
    bool vector_ctx = false;      // vector_loop(ctx); false when refused
    blob_ptr ctx_blob, unit_blob; // timed passes only, and only when asked for
};

// The 7-smooth train lengths, ascending: the 69 that fcp_aa times.
std::vector<std::uint64_t> default_parents(const length_table &t);

// One spec per op of the parent's plan, in order.
std::vector<pass_spec> passes_of(const length_table &t, const format::plan &parent,
                                 bool radix8_unit, bool with_blobs);

// The pass that the parent's twin repeats: the timed pass number rank mod (how many are timed),
// counting both from 0 and rank over the parents with a timed pass, ascending. It returns the
// pass's number from 1, or 0 when none is timed.
int twin_pass(const std::vector<pass_spec> &parent, std::size_t rank);

struct pass_counts {
    int parents = 0, parents_timed = 0; // timed: at least one timed pass
    int passes = 0, timed = 0, identical = 0, radix8_off = 0, refused = 0;
    void add(const std::vector<pass_spec> &parent);
};

// ---- Rows and statistics ------------------------------------------------------------------------

// One line of passes.tsv. The measured fields stay NaN (written NA) where nothing was measured.
struct pass_row {
    pass_spec spec;                         // without its blobs
    std::uint64_t m_ctx = 0, m_unit = 0;    // 0 is written NA
    double T_ctx = kNaN, T_unit = kNaN;     // section 3's medians, ns
    double c = kNaN;                        // ln T_ctx - ln T_unit
    double cyc_ctx = kNaN, cyc_unit = kNaN; // per butterfly
    double ins_ctx = kNaN, ins_unit = kNaN;
    double T_twin = kNaN, null_a = kNaN; // ln T_twin - ln T_ctx, on the twinned pass only
    bool missing = false;                // timed, and the ctx or the unit cell is missing

    // The columns that do not depend on a run, then the measured ones.
    static std::string static_header();
    static std::string header();
    std::string static_format() const;
    std::string format() const;
};

// "p<pass>.ctx", "p<pass>.unit", "p<pass>.twin": the candidates' ids.
std::string id_of(int pass, const char *side);

// Cycles and instructions per butterfly of one candidate: the median, over its accepted batches in
// the kept round tries, of (count / m) / butterflies. A kept round try has no "round" marker row.
// NaN without such a batch.
struct per_butterfly {
    double cycles = kNaN, instructions = kNaN;
};
per_butterfly butterfly_costs(const std::vector<ledger_row> &rows, const std::string &id,
                              double butterflies);

// The row of a timed pass from its parent's run_length result and ledger rows. The twin's fields
// are filled when the result has a cell for this pass's twin.
pass_row measured_row(const pass_spec &s, const length_result &r,
                      const std::vector<ledger_row> &rows);

// The session's null: a = ln T_twin - ln T_ctx over the rows that have one.
struct null_stat {
    int count = 0;
    double mean = kNaN, mean_abs = kNaN, max_abs = kNaN;
    std::string line() const;
};
null_stat summarise_null(const std::vector<pass_row> &rows);

// One line of summary.tsv over a group of timed passes. The groups, in order: path same (the
// vectorised loop on both sides) and changed (the general loop in the parent); band 0 to 3 over
// path same only; position first, middle and last; kernel, one per codelet and twiddle kind. No
// group mixes the two paths, so there is none over all passes.
struct group_row {
    std::string group, key;
    int passes = 0, present = 0; // timed; with both cells
    double ratio_median = kNaN, ratio_geomean = kNaN, ratio_min = kNaN, ratio_max = kNaN;
    double ins_ratio_median = kNaN;       // of ins_ctx / ins_unit
    int above_null = -1, below_null = -1; // c > A and c < -A, A = max |null a|; -1 without a null
    static std::string header();
    std::string format() const;
};
std::vector<group_row> summarise(const std::vector<pass_row> &rows);

// Whether more than kIncompleteShare of the timed passes are missing.
bool incomplete(const std::vector<pass_row> &rows);

// summary.tsv after its header: the groups, then the '#' lines (the null, the logical batches still
// flagged after their re-runs, incomplete, and that the test has no pass or fail).
std::vector<std::string> summary_lines(const std::vector<pass_row> &rows, int still_flagged,
                                       int logical_batches);

// ---- The driver ---------------------------------------------------------------------------------

struct options {
    bool smoke = false;
    bool radix8_unit = false;
    int run = 1;
    std::string out;
    double max_load15 = 1.0;
    bool release_native = false; // the build: Release with FCP_NATIVE on
};

enum class command : std::uint8_t { usage, run, list };
// The command line without the program's name; o gets what it sets.
command parse_args(const std::vector<std::string> &args, options &o);

// fcp_aa's session (session_config{}), with kSmokeRounds rounds in smoke.
session_config session_of(const options &o);
// kDefaultSeed + run - 1: the seed config.tsv records and the session's only generator starts from.
std::uint64_t seed_of(const options &o);
// The default parents, or kSmokeParents.
std::vector<std::uint64_t> parents_of(const length_table &t, const options &o);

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
    pass_counts counts;
    sentinel_preflight sp;
    std::vector<std::uint64_t> order; // the parents as timed
    std::vector<clockdiag2::ledger_rec> ledger;
    std::vector<pass_row> passes;
    std::vector<power_row> power;
    std::vector<text_row> summary; // filled at the end
    int logical_batches = 0, still_flagged = 0;
};

// config.tsv: the lines written before the first sentinel batch, and those of the end. home is
// replaced by '~' in the preflight's details.
aa::key_values config_head(const options &o, const pass_counts &counts,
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
    std::function<void(const run_data &)> flush;  // after the preflight and between parents
    std::function<void(const std::string &)> say; // one stdout line
    bench_env env;
    std::function<double(std::uint64_t)> to_ns;
    std::function<format::plan(std::uint64_t)> parent_plan; // planner::plan(n, false, false)
    std::function<factory(const blob_ptr &)> make_factory;  // plan_factory
};

// Runs the session and returns its exit code (clock-diag-2's, where they mean the same): 0 every
// parent ran, whatever the ratios; 1 a sentinel batch stayed flagged in the preflight; 2 a table,
// length, build or --out refusal; 3 config.tsv, the record of the values in force, could not be
// written, so nothing was timed; 5 the reference guard failed in a full run (smoke reports it and
// runs on); 6 the preflight or QoS failed; 8 the output directory missing, an output file there, or
// one that cannot be created. 2, 6 and 8 time nothing and leave nothing behind. 1, 3 and 5 time no
// parent and say so in summary.tsv. A write that fails later is the caller's to see, also exit 3.
//
// Order: the refusals of exit 2, files_absent, the passes' counts, preflight, qos, create_files,
// config, then fcp_aa's steps: rng(seed), a spin of kRefWarmS, the sentinel's preflight, the
// reference guard, the rows of parents with nothing to time, the shuffle of the others, and per
// parent a battery read, its blobs, the probes in candidate order and run_length.
int run_context(const length_table &t, const options &o, const std::string &home,
                std::uint64_t t_origin, const hooks &h, run_data &d);

// --list: passes.tsv's static columns for the default parents, header first.
std::vector<std::string> list_lines(const length_table &t, bool radix8_unit,
                                    const std::function<format::plan(std::uint64_t)> &parent_plan);

} // namespace fcp::bench::context
