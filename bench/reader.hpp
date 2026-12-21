// fcp_read's logic (bench/reader_main.cpp, docs/reader.md): the ledger reader of docs/slot.md §6.
// It works an attempt out again from its ledger, holds the attempt's own files to the result, and
// writes the tables that fcp_gate (docs/gate.md §1) and fcp_outcomes (docs/outcomes.md §1) read,
// both under deviations 12 and 13 and as docs/prereg.md §3 is written.
//
// The replay is separate from run_length: it takes the flags, the rounds, the re-runs and the
// cells from the ledger's lines alone, and refuses a ledger that fcp_slot could not have written.
// What it shares with fcp_slot is the plan list, the candidates, the rows' text and the void rules'
// thresholds.
//
// docs/prereg.md §3 (Blind) lets no program but the harness read a slot's times before its sessions
// have ended and are pushed. So an eval attempt is read only when the caller says it has checked
// that: bench/eval_read.hpp does, and fcp_read reads one no other way. Nothing here times anything.
#pragma once

#include "accuracy_file.hpp"
#include "harness.hpp"
#include "quiet.hpp"
#include "slot.hpp"

#include "features.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace fcp::bench::reader {

// One attempt's directory: a file's text by its name, or nothing when it has no such file. The
// ledger of one length is asked for at a time.
using file_source = std::function<std::optional<std::string>(const std::string &name)>;

// ---- The replay ---------------------------------------------------------------------------------

// The values in force, from the start record.
struct rules {
    int rounds = 0;
    int max_reruns = 0;
    bool stop_missing = false; // deviation 12
    double probe_min_ns = 0;
    thresholds th;
    reference ref; // the preflight's: flags 2 and 6, and the sentinel's m
};

// A ledger line as fcp_slot writes one (micro::ledger_rec). Throws std::invalid_argument for
// anything that does not print back to the same text.
micro::ledger_rec parse_ledger_line(const std::string &line);

struct replayed {
    std::vector<cell> cells; // in the order of the candidates
    bool all_missing = false;
    // Void rule (b)'s counts, as length_result has them, the sentinel included.
    int logical_batches = 0, still_flagged = 0, not_run = 0;
};

// One try of a length, from its ledger lines in order. Throws std::invalid_argument for lines that
// are not one whole try under r: flags 1, 2, 3, 5 or 6 that the line's own counters do not give, a
// batch re-run or kept against its flags, a candidate timed twice in a round, left out of one, or
// timed after it stopped, a round re-run or kept against its flags, or lines left over.
replayed replay(const std::vector<micro::ledger_rec> &lines,
                const std::vector<slot::candidate_spec> &specs, const rules &r);

// ---- An attempt ---------------------------------------------------------------------------------

struct attempt {
    slot::slot_id slot = slot::slot_id::s1;
    int number = 0;
    bool smoke = false;
    bool complete = false; // every length of the list ran
    std::vector<slot::cell_row> cells;
    std::vector<try_row> tries;
    slot::void_check verdict;
    std::size_t ledger_lines = 0;
    std::string outcome, why; // the launcher's reading of its files (bench/launch.hpp, judge)
};

// Whose attempts may be read: a rehearsal's, or eval mode's, whose set's times are no longer blind.
enum class reading : std::uint8_t { rehearsal, eval };

// An S, E or T attempt from its files and its plan list, whose bytes have list_sha256. Throws
// std::invalid_argument, naming the file, when:
// - the start record is not `as`'s, or names another list;
// - there is no end record, so the attempt was cut off, and the launcher has not settled it under
//   rule (d). One that it has settled is read up to the last length it completed;
// - the ledger cannot be replayed;
// - cells.tsv, times.tsv, gate-times.tsv or void.tsv is not, byte for byte, what the ledger gives,
//   or tries.tsv or waits.tsv disagrees with it.
attempt read_attempt(const file_source &f, const std::vector<slot::list_row> &rows,
                     const std::string &list_sha256, reading as = reading::rehearsal);

// Why an attempt's outcomes as docs/prereg.md §3 is written cannot be computed (deviation 13):
// "" when they can.
std::string written_refusal(const attempt &a);

// ---- The tables ---------------------------------------------------------------------------------

// plans.tsv (docs/outcomes.md §1): for each n of the list, a row for each of the twelve planners
// ("-" when it has no line) and for each audit plan listed, with the plan's place among n's plans
// by their bytes, and B2_1's prediction for its own plan and the audit plans. Each plan is lowered
// once and only its first head_bytes are kept, since a blob can be hundreds of MB: plans that agree
// there are lowered again and compared whole. no_choices gives B3m and B4 the key NA instead: E0
// (T0) ended early. Throws std::invalid_argument when a plan's bytes are not the listed ones.
std::string plans_table(const std::vector<slot::list_row> &rows, const planner::model::theta &b2_1,
                        std::size_t head_bytes = 4096, bool no_choices = false);

// The tables of a slot's three sessions, by file name, from their valid attempts in order (S1 to
// S3, E1 to E3 or T1 to T3) on one list:
// - sessions.tsv: each session's attempt, void rules (b) and (c), the same as written, and whether
//   the outcomes as written can be computed;
// - S slots: gate-times.tsv and excluded.tsv (the lengths dropped for the gate: a gate planner has
//   no plan there, or in eval mode one that failed §4);
// - E and T slots: times.tsv and plans.tsv;
// - and gate-times-written.tsv or times-written.tsv, in which a length whose first try was lost is
//   missing, when all three sessions' outcomes as written can be computed;
// - with `accuracy`, accuracy.tsv: each of its lines at its lengths that is no pass, a planner or
//   an audit place that is never timed there (§4: it is reported).
// b2_1 is B2_1's θ, for E and T slots. Each table is read back by the analysis before it is
// returned. Throws std::invalid_argument for other sessions, a smoke run, or an attempt that is not
// valid; and with `accuracy`, for a list that lacks a length of it, or a gate planner's line, that
// it does not say why. A length where it passes no gate planner is NA in the gate's table.
struct frozen_accuracy {
    std::vector<std::uint64_t> lengths; // the slot's
    std::vector<slot::accuracy_line> lines;
    // E0 (T0) ended early: B3m's and B4's keys are NA in plans.tsv, and fcp_outcomes then computes
    // no outcome that uses them or best_N (docs/prereg.md §3, Slots).
    bool no_choices = false;
};
std::map<std::string, std::string> tables_of(const std::array<attempt, 3> &a,
                                             const std::vector<slot::list_row> &rows,
                                             const planner::model::theta *b2_1,
                                             const frozen_accuracy *accuracy = nullptr);

// The lengths an attempt completed.
std::set<std::uint64_t> completed(const attempt &a);

// The tables of an attempt that docs/prereg.md §3 has reported beside its slot's result (one that
// was void or stopped, or the session of a set that has a slot with none), on the lengths it
// completed: times.tsv and plans.tsv, or gate-times.tsv and excluded.tsv, or for T all four, for
// the statistics of §6 or §5. It stands in its own slot's place among the set's three sessions, and
// in that of a slot with no session (null). `plans` is plans_table's text for the whole list, empty
// for S. Throws std::invalid_argument for an attempt that completed no length.
std::map<std::string, std::string> beside_tables(const attempt &a,
                                                 const std::array<const attempt *, 3> &sessions,
                                                 const std::vector<slot::list_row> &rows,
                                                 const std::string &plans,
                                                 const frozen_accuracy &accuracy);

// The null control's tables (docs/prereg.md §5, docs/gate.md §6): its one session, a valid
// rehearsal of S1 on the null control's list, read three times, as S1, S2 and S3, each copy_f in
// b1fit_f's column. The files are an S set's. tables_of refuses the null control's list, and this
// refuses any other.
std::map<std::string, std::string> null_control_tables(const attempt &a,
                                                       const std::vector<slot::list_row> &rows);

// The SHA-256 the list's comments give for B2_1's θ file; "" when they give none.
std::string theta_sha_in(const std::string &list_text);

// ---- E0's and T0's parts ------------------------------------------------------------------------

// B3m's batches in one part (deviation 9's report): how many, and how many were more than 2% from
// the part's preflight reference frequency, first tries and re-runs apart. Entry 15's report beside
// it: the tries that carried flag 2, first tries and re-runs apart; the batches still flagged on it
// after their re-runs; and the lines left with no time because every batch stayed flagged.
struct frequency_count {
    int first = 0, first_off = 0, rerun = 0, rerun_off = 0;
    int first_flag2 = 0, rerun_flag2 = 0, still_flag2 = 0, no_batch = 0;
};

// Entry 16's report for one kind of ledger line (piece, root or whole) in one part: the timings,
// those with flag 4 (host load over h, or unknown), the timings after which the plan was timed
// again for its load and for want of a batch alone, the waits, their ms (each rounded as the
// ledger has it) and those that reached the limit, and the plans whose counted timing had flag 4.
struct load_count {
    int timings = 0, flag4 = 0, again_load = 0, again_no_batch = 0;
    int waits = 0, timeouts = 0, counted_flag4 = 0;
    std::int64_t wait_ms = 0;
};

struct part {
    std::uint64_t n = 0;
    int number = 0;
    // planning.tsv's rows, each with the time less 0.1 s per spin (deviation 4's second report)
    // and less its waits (entry 16's).
    std::vector<std::string> planning;
    frequency_count pieces, roots; // B3m's pieces, and its trees timed whole as pieces
    load_count piece_load, root_load, whole_load; // entry 16's, by kind of line
    std::string load_rule;            // "entry 16"; "none" for a part that ran before it
    std::string piece_flags;          // the flags its pieces took: "1,3,5" (entry 9), "1,2,3,5"
    std::vector<std::string> choices; // plans.tsv's rows: B3m's and B4's choices that passed §4
    std::vector<std::string> failed;  // checks.tsv's rows that did not
    std::string left_out;             // left-out.tsv's row
};

// A part of E0 or T0 that ran to its end. Throws std::invalid_argument for another slot's files, a
// part that stopped, spins in planning.tsv that the ledger does not give, a plan in plans.tsv that
// checks.tsv does not pass, in eval mode a rehearsed ledger line, or a piece's try whose flag 2 is
// not what its frequency and the part's rule give. A part whose start record has no
// timer_piece_flags ran before entry 15: its pieces took flags 1, 3 and 5.
//
// A part whose start record has timer_timings ran under entry 16, and its ledger has entry 16's
// columns. Each line is checked against the rule: a timed line has a host load, which gives its
// flag 4 against max_host_load; a plan is timed again exactly when its timing had flag 4 or no
// batch and was not its last allowed; a timing again follows its plan's previous one at once,
// after a wait that ended quiet (at least timer_quiet_windows windows) or at timer_wait_max_s.
// planning.tsv's waits must be the ledger's: B3m's and B4's own add to it, and B4's is both. A part
// without the key ran before entry 16, with neither the columns nor any wait.
part read_part(const file_source &f, reading as = reading::rehearsal);

// planning.tsv, piece-frequency.tsv and plan-waits.tsv (entry 16) over the parts, in ascending n;
// choices.tsv, B3m's and B4's lines of E1's (T1's) plan list; and failed-checks.tsv, the plans of
// theirs that failed §4. Throws std::invalid_argument for two parts of one n.
std::map<std::string, std::string> part_tables(std::vector<part> parts);

} // namespace fcp::bench::reader
