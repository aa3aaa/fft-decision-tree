// E0's and T0's parts (docs/prereg.md §3, Slots; docs/slot.md section 9). A part is one attempt
// at one length n: it times the planning of every model-v1 planner at n, plans n with B3m and then
// B4 through one in-context timer (bench/in_context.hpp), and checks B4's plans against §4 in time
// order until one passes, which is B4's choice; B3m's choice is checked too. Its opening is
// run_slot's (open_attempt), behind the same hooks, so its tests time nothing.
//
// In rehearsal mode it plans a train length, and B3m and B4 plan in rehearsal mode (docs/prereg.md
// §2). In eval mode (docs/eval.md) it is the launcher's, at a test length of its slot: its
// preflight first checks every planner's plan of n against accuracy-model-v1.tsv, and B3m and B4
// time every plan they ask about. The launcher (docs/launch.md) pushes its start record and files,
// and its watchdog stops a part that hangs inside one call.
#pragma once

#include "in_context.hpp"
#include "slot.hpp"
#include "slot_list.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/tree.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace fcp::planner::model {
struct b3m_result;
struct b4_result;
} // namespace fcp::planner::model

namespace fcp::bench::slot {

// A planner's planning of n: one untimed call first, then this many timed calls, each from the
// start of the call to its plan's bytes (docs/slot.md section 9, a reading).
inline constexpr int kPlanningRuns = 3;

// Entry 17: a part reads the battery whenever this many seconds have passed since its last read,
// at the first point where its time limit is checked.
inline constexpr double kBatteryEveryS = 60;

// The exit of a part stopped at its time limit: void under (d).
inline constexpr int kTimeLimitExit = 7;

// What §4's check says of one plan: tests/plan_accuracy.hpp's accuracy_row in the tool.
struct accuracy {
    std::string sha256 = "-";
    unsigned L = 0;
    double bound = std::numeric_limits<double>::quiet_NaN();
    double error = std::numeric_limits<double>::quiet_NaN();
    std::string verdict; // "pass", "fail", "no plan: ...", or "rejected: ..."
};

// planning.tsv's row: one planner's planning of n.
struct planning_row {
    std::uint64_t n = 0;
    // A list role (b0 .. b2minus); vdsp for its setup; b3m; b4_own for B4 after B3m, sharing
    // B3m's pieces; b4 for the two together, B4's planning time as written.
    std::string role;
    std::string sha256 = "-"; // the plan's; "-" for none and for vDSP
    std::vector<double> ns;   // the timed calls' times, in order
    std::size_t spins = 0;    // deviation 4's spins in them, counted from the ledger
    std::int64_t wait_ms = 0; // entry 16's waits in them, from the ledger, each rounded to ms
    std::string note;         // why there is no plan; "" with one

    static std::string header();
    // n, role, sha256, the median of ns (3 decimals), ns ';'-separated, spins, wait_ms, note ("-"
    // for "").
    std::string format() const;
};

// checks.tsv's row: §4's check of a plan of B3m's or B4's.
struct check_row {
    std::uint64_t n = 0;
    std::string role; // b3m or b4
    int rank = 0;     // a B4 plan's place in time order, from 1; 0 for B3m's
    accuracy a;

    static std::string header();
    std::string format() const;
};

struct part_data {
    run_data run; // the opening's: the sentinel's reference and the battery reads
    std::vector<planning_row> planning;
    std::vector<check_row> checks;
    std::vector<list_row> plans;    // B3m's and B4's choices as plan-list lines (role b3m, b4)
    std::vector<std::string> notes; // a planner, B3m or B4 with no plan at n, and why
    std::size_t ledger_lines = 0, timed = 0, rehearsed = 0, spins = 0, batch_reruns = 0;
    // Entry 16: the timings after which a plan was timed again, the waits, their total (each
    // rounded to ms, as the ledger has them) and those that reached the limit.
    std::size_t timed_again = 0, waits = 0, wait_timeouts = 0;
    std::int64_t wait_ms = 0;
    std::size_t b3m_pieces = 0, b4_plans = 0;
    // What B3m and B4 left out (deviations 6 and 9): the pieces and root trees with no time, and
    // B4's plans or top-level choices that have no plan in format v1.
    std::size_t b3m_no_time = 0, b4_no_time = 0, b4_no_plan = 0;
    int b4_choice = 0;    // the rank of B4's choice; 0 for none
    bool started = false; // the opening passed: an attempt started
    bool done = false;    // every step ran
    std::string stopped;  // why it stopped early, in the opening or after; "" when it did not
    bool void_d = false;  // rule (d): it stopped on an error or at its time limit
};

struct part_hooks {
    // The model-v1 planners other than B3m and B4, in the list's order (planners_of).
    std::vector<named_planner> planners;
    // vDSP's setup at n, made and freed: its entry point's name, or "" when vDSP takes neither.
    // Optional: none when no vDSP rule is given.
    std::function<std::string()> vdsp;
    // The timer's: a factory for a plan's bytes, a rehearsed plan's expected ns per call (θ0's
    // prediction; rehearsal mode only), and where its ledger lines go.
    std::function<factory(std::shared_ptr<const std::vector<std::uint8_t>>)> make_factory;
    std::function<double(const format::plan &)> estimate_ns;
    std::function<void(const in_context::ledger_line &)> ledger;
    // §4's check of a tree of length n, forward and out of place.
    std::function<accuracy(const planner::tree &)> check;
    std::function<void(const part_data &)> flush; // between steps and at the end
};

// "" when o may run as a part of t, else why not: E0 or T0; n of at most 2^20. In rehearsal mode n
// is a train length, the θ0 estimate is given, and unless partial, all six fitted planners' θ and a
// vDSP rule. In eval mode n is a test-A length for E0 and a test-B length for T0, the six θ, the
// vDSP rule and the time limit are given, and nothing is partial.
std::string part_refusal(const length_table &t, const options &o);

// What B3m and B4 left out, from their results, into d.
void count_left_out(const planner::model::b3m_result &b3, const planner::model::b4_result &b4,
                    part_data &d);

// The part's start record; inputs are the SHA-256 of input_files(o), in its order.
aa::key_values part_start_record(const options &o, const binary_facts &bin,
                                 const micro::host_facts &host, const run_data &d,
                                 const std::vector<check> &checks,
                                 const std::vector<std::string> &inputs, const std::string &home);

// end.tsv's lines, before the tool's own (peak memory, the largest ledger file, the battery).
aa::key_values part_end_record(const part_data &d, std::uint64_t n, const std::string &ended_utc,
                               double wall_s, int exit);

// void.tsv's lines: rule (d) alone judges a part (§3, Void).
aa::key_values part_void_lines(const part_data &d);

// Spins and batch re-runs in one ledger line: a tree B4 timed whole has a spin in its probe and
// one before each batch try (deviation 4); a piece, B3m's root trees and a rehearsed plan none.
std::size_t spins_of(const in_context::ledger_line &l);
std::size_t reruns_of(const in_context::ledger_line &l);

// Runs one part and returns its exit code: run_slot's codes, and
// 3 also when a planner, B3m, B4 or a check throws: the part stops there, void under (d);
// 7 (kTimeLimitExit) when it ran past o.time_limit_s: it stops there, void under (d).
//
// Order: in eval mode the check against accuracy-model-v1.tsv (h.accuracy, with no list rows); then
// open_attempt (its refusals, part_refusal among them; the preflight, with the load
// average unchecked in a following part; the sentinel's reference; the start record), a battery
// read, each planner's planning (an untimed call, then kPlanningRuns timed calls, which must give
// the same bytes), vDSP's setup likewise, B3m through a timer with trees whole as pieces, then B4
// through the same timer with trees whole as plans, §4's check of B3m's choice, then of B4's plans
// in time order until one passes, the final battery read and a flush. After each planner call, at
// each ledger line and wait window and after each check, the battery is read if kBatteryEveryS has
// passed since the last read (entry 17), then the time limit is checked. Only progress counts are
// said (§3, Blind).
int run_part(const length_table &t, const options &o, const std::string &home,
             std::uint64_t t_origin, const hooks &h, const part_hooks &p, part_data &d);

} // namespace fcp::bench::slot
