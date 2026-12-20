// B3m's and B4's in-context timer (docs/prereg-deviations.md entries 9 and 10, docs/planners/b3m.md
// section 7): the piece_timer that times a piece, or a tree whole, through the harness. Each is a
// plan (planner/piece_plans.hpp for a piece, lower() for a tree) that the harness's factory builds
// before each batch; its probe and batches are those of bench/harness.hpp.
//
// Rehearsal mode (docs/prereg.md section 2, entries 9 and 10): a plan that holds a test length runs
// exactly as it would be timed, its untimed calls and batches included, but no clock or counter is
// read for it, and its B1' count times kRehearsalNsPerCount stands in for its time.
//
// Everything here but the plans' own work runs behind injected hooks (bench_env, the factory, the
// ledger), so the unit tests drive it with fakes and time nothing. Eval mode is not here yet:
// before model-v1 B3m and B4 plan train lengths only, in rehearsal mode (docs/prereg.md section 2).
#pragma once

#include "harness.hpp"
#include "lengths.hpp"

#include "b3m.hpp"
#include "dp_costs.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/tree.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace fcp::bench::in_context {

// ---- Values fixed before any rehearsal ----------------------------------------------------------

// D4 (agreed 9 Dec): ns per unit of B1' count (planner::objective) in rehearsal mode, from θ0
// (results/dev/stage-a-prior/theta0.txt): its arithmetic coefficients (the 21 codelets',
// generic.terms', cmul's and cadd's), each per unit of B1' count of one unit of its feature, in a
// mean weighted by those counts. That is the sum of the 24 coefficients over the sum of the 24
// counts: 65.485561 / 1768. generic.elems, with no count, is left out. A test recomputes it.
inline constexpr double kRehearsalNsPerCount = 0.037039344683345424;

// ---- One plan, timed ----------------------------------------------------------------------------

// Entry 9: a piece of B3m's, and a tree B3m times whole at the root, are timed with no spin; a
// plan of B4's is timed with entry 4's spins. Both take flags 1, 2, 3 and 5: entry 15 gave pieces
// flag 2, whose 10% keeps the low clock level a batch with no spin runs at (0.916 of the
// reference).
enum class procedure : std::uint8_t { piece, whole };

struct timer_config {
    int batches = 3;
    int max_reruns = 3;   // a flagged batch is re-run at once, up to this many times
    double pause_s = 0.1; // procedure::whole: entry 4's spin, in the probe and before a batch
    double probe_min_ns = 100e3;
    thresholds th; // flags 2 and 3
};

// The flags a batch of p takes: the same for both since entry 15.
unsigned flags_of(procedure p);

// One batch try. flags holds only the flags p takes.
struct batch_try {
    int index = 0;   // which of the batches, from 0
    int attempt = 0; // 0 the first try, 1 to max_reruns the re-runs
    batch b;
    bool rehearsed = false; // run with no clock or counter read: b holds m alone
};

struct timing {
    std::uint64_t m = 0;          // calls per batch; 0 when the probe found none
    int probe_doublings = 0;      // how many probe batches ran
    std::vector<batch_try> tries; // every batch try, in order
    std::optional<double> ns;     // per call, over the batches left; empty for none
    bool rehearsed = false;
};

// The time over the batches that are not still flagged (entry 9): of 3 the middle one, of 2 their
// mean, of 1 that one; empty for none. Throws std::invalid_argument for more than 3.
std::optional<double> combine(std::vector<double> ns);

// c timed by procedure p: the probe (probe_after_pause), then cfg.batches batches
// (build_and_time), each re-run while it carries a flag p takes, up to cfg.max_reruns times. The
// spins are cfg.pause_s for procedure::whole and none for procedure::piece. c.m is ignored.
timing time_plan(const candidate &c, procedure p, ref::SplitMix64 &rng, const timer_config &cfg,
                 const reference &ref, const bench_env &e);

// c run as time_plan would run it, with no clock or counter read (docs/prereg.md section 2): the
// probe's untimed call and its doublings of m = 1, 2, 4, ... up to the m at which `estimate_ns` per
// call reaches cfg.probe_min_ns (or up to 2^40), then cfg.batches batches of that m, each after
// its untimed call. No spin (none is a measurement), no flag and no re-run. ns is stand_in_ns.
timing rehearse_plan(const candidate &c, ref::SplitMix64 &rng, const timer_config &cfg,
                     double estimate_ns, double stand_in_ns);

// ---- Rehearsal ----------------------------------------------------------------------------------

// Whether n is a test length (test-A or test-B) of t.
bool is_test(const length_table &t, std::uint64_t n);

// What makes a plan rehearsed: one of its node lengths, with `radices` the radix of any DFT op it
// runs, or its header n is a test length. "" when none is; else the first that is, as "node <n>",
// "radix <r>" or "header <n>".
std::string test_length_in(const length_table &t, const std::vector<std::uint64_t> &nodes,
                           const format::plan &p, bool radices);

// The node lengths of piece p (entry 9, "the length of its node"): its context's n, and the q of a
// kernel pass's Rader node and the M of a Rader or Bluestein piece's convolution, whose ops the
// piece runs.
std::vector<std::uint64_t> node_lengths(const planner::model::piece_ref &p);

// The B1' count of p's ops (planner::op_counts, planner::objective) times kRehearsalNsPerCount.
double stand_in_ns(const format::plan &p);

// A piece for the ledger: its kind and the arguments of its node_ops.hpp call.
std::string piece_text(const planner::model::piece_ref &p);

// ---- The timer ----------------------------------------------------------------------------------

// One ledger line (entry 9): one per piece or tree the timer ran, timed or rehearsed, and one per
// piece with no plan.
struct ledger_line {
    std::uint64_t n = 0;      // the length being planned
    std::string what;         // "piece"; "root" for B3m's trees timed whole, "whole" for B4's
    std::string piece;        // piece_text, or the tree's text
    std::string context;      // the piece's context; a tree's placement
    std::string maps;         // the maps' paths; "" with none
    std::uint64_t hash = 0;   // fnv1a of the plan's bytes; 0 for no plan
    std::uint64_t header = 0; // the plan's n
    std::size_t ops = 0, zeros = 0;
    std::string rehearsed; // test_length_in's reason; "" when timed
    timing t;
    std::string none; // why there is no time: no plan, or no batch left; "" when timed
};

// The ledger's columns, tab-separated, and a line as text. Empty strings are written "-", a value
// that is missing NA. hash is 16 hex digits. ns is the time per call (3 decimals) and ps the time
// the DP took. tries lists every batch try, ';'-separated, as b<batch>.<attempt>:<ns per
// call>:<flags as a number>:<GHz, 4 decimals>, or b<batch>.0:untimed for a rehearsed batch.
std::string ledger_header();
std::string ledger_text(const ledger_line &l);

struct timer_hooks {
    bench_env env;
    // A factory for a plan's bytes (plan_file_factory in the tool, plan_factory in tests).
    std::function<factory(std::shared_ptr<const std::vector<std::uint8_t>>)> make_factory;
    // The ns per call a rehearsed plan is expected to take, for its m (θ0's prediction in the
    // tool). Eval mode rehearses nothing and does not need it.
    std::function<double(const format::plan &)> estimate_ns;
    std::function<void(const ledger_line &)> ledger;
};

struct timer_options {
    const length_table *table = nullptr; // which lengths are train and test; required
    // true: a train length, with every plan that holds a test length rehearsed (docs/prereg.md
    // section 2), the only mode before model-v1. false: eval mode, E0's and T0's, a test length
    // with every plan timed.
    bool rehearsal = true;
    bool inverse = false;
    procedure wholes = procedure::piece; // trees whole: B3m's root trees; procedure::whole for B4
    timer_config cfg;
    reference ref; // the session's preflight reference (flag 2)
};

// The piece_timer B3m and B4 run with, for one length and direction: a piece is timed once per
// distinct list of op shapes, a tree once per text and placement, over every b3m() and b4() call
// it serves (entry 9: once per length in a rehearsal). Times are in ps, rounded. A tree whole is
// rehearsed only when n or its header is a test length: a train plan is timed whole whatever its
// nodes (docs/prereg.md section 2), so that is never in a rehearsal.
//
// Before a piece is run, its plan's own ops must have the shapes the DP costs (same_shapes): if
// not, it throws std::logic_error, since the DP and the plan would disagree. A piece with no plan
// (unlowerable) has no time. Throws std::invalid_argument for options with no table, and for an n
// that is not a train length in rehearsal mode or a test length in eval mode.
class timer final : public planner::model::piece_timer {
  public:
    timer(std::uint64_t n, const timer_options &o, timer_hooks h, ref::SplitMix64 &rng);

    std::optional<planner::model::cost_t> piece(const planner::model::piece_ref &p,
                                                const planner::model::shape_list &s) override;
    std::optional<planner::model::cost_t> whole(const planner::tree &t, bool inverse,
                                                bool in_place) override;

    // How trees whole are timed from now on: procedure::piece while it serves b3m(),
    // procedure::whole while it serves b4(). Pieces stay shared between the two.
    void set_wholes(procedure p)
    {
        o_.wholes = p;
    }

    std::size_t timed() const
    {
        return timed_;
    }
    std::size_t rehearsed() const
    {
        return rehearsed_;
    }

  private:
    std::optional<planner::model::cost_t> run(ledger_line &line, const format::plan &p,
                                              const std::vector<std::uint64_t> &nodes,
                                              procedure how, bool radices);

    std::uint64_t n_;
    timer_options o_;
    timer_hooks h_;
    ref::SplitMix64 &rng_;
    std::unordered_map<std::string, std::optional<planner::model::cost_t>> pieces_, wholes_;
    std::size_t timed_ = 0, rehearsed_ = 0;
};

} // namespace fcp::bench::in_context
