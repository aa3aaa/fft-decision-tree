// fcp_launch, the launcher (docs/launch.md; docs/prereg.md §2 and §3). It numbers attempts from
// the records pushed so far, runs fcp_slot for each one, pushes each attempt's start record before
// its timing starts and the rest of its files when it ends, and runs E0's and T0's parts in
// ascending N, a void part again up to 3 attempts. In eval mode (docs/eval.md), what may start and
// with what comes from GitHub (bench/eval_start.hpp).
//
// Everything that touches git, the child process, files or the clock comes through hooks, so the
// tests run the launcher on fakes; bench/launch_git.hpp holds the real ones.
#pragma once

#include "aa_config.hpp"
#include "rule_d.hpp"
#include "slot.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace fcp::bench::launch {

inline constexpr int kMaxAttempts = 3; // per slot, and per length for parts (§3, Attempts)
// Where a rehearsal's records go: its branches, and their files' directory in the repository.
inline constexpr const char *kRehearsalPrefix = "rehearsal";
inline constexpr const char *kRehearsalRoot = "results/prereg/rehearsal";
// Where eval mode's records go: raw/<slot>, with each attempt in results/raw/<slot>-<k>/ (§3,
// Ledger).
inline constexpr const char *kRawPrefix = "raw";
inline constexpr const char *kRawRoot = "results/raw";
// The launcher's own files in each attempt's directory, written when the attempt has ended: its
// record, and every line fcp_slot printed (a failed preflight's log among them, §3 Attempts).
inline constexpr const char *kLaunchFile = "launch.tsv";
inline constexpr const char *kOutputFile = "fcp_slot-output.txt";
// Rule (d)'s check of an attempt with no end record: what the system's reports show (rule_d.hpp).
inline constexpr const char *kRuleDFile = "rule-d.tsv";
// Eval mode: a person's settlement of an attempt that check left unresolved (settle.hpp).
inline constexpr const char *kSettledFile = "settled.tsv";

// The watchdog (rule (d)): fcp_slot writes a byte to descriptor kHeartbeatFd as its ledger lines
// are written, at most once a second; with none for watchdog_s seconds, the launcher stops it
// (SIGABRT, so the system writes its crash report, then SIGKILL after kWatchdogGraceS) and the
// attempt is void under (d). A rehearsal's default is long: the rehearsals measure the largest
// gap, from which model-v1 fixes the value (docs/launch.md §3).
inline constexpr int kHeartbeatFd = 3;
inline constexpr double kRehearsalWatchdogS = 3600;
// The least --watchdog-s: four windows of a wait for a quiet Mac (bench/quiet.hpp), in which no
// batch ends and fcp_slot beats once a window.
inline constexpr double kMinWatchdogS = 4 * kQuietWindowS;
inline constexpr double kWatchdogGraceS = 10;

struct options {
    bool rehearsal = false; // --rehearsal
    bool eval = false;      // --eval (docs/eval.md): --status, --check-list, a slot,
                            // --push-record, --settle
    int parts = 0;          // --parts: at most this many of E0's or T0's lengths; 0 for all
    std::string series;     // --series: names a rehearsal's record branches
    bool slot_set = false;
    slot::slot_id slot = slot::slot_id::s1;
    std::string list;                   // --list (S, E and T slots)
    std::vector<std::uint64_t> lengths; // --n (E0 and T0): ascending, each once
    std::vector<std::string> pass;      // fcp_slot's own options, passed on as they are
    bool smoke = false;                 // --smoke: no git; also passed to fcp_slot
    std::string records;                // --records: an existing directory for the attempts' files
    std::string remote = "origin";      // --remote
    std::string fcp_slot;               // --fcp-slot: the slot runner; default next to fcp_launch
    std::string push_record;            // --push-record DIR: push one attempt's files, and stop
    std::string check_list;             // --check-list FILE: may --slot start on it, once committed
    std::string settle;                 // --settle NAME: an attempt, as "S2-4" (settle.hpp)
    std::string settle_as;              // --as: one of stop_causes(); "" only shows the record
    std::string evidence;               // --evidence: what shows it
    double watchdog_s = kRehearsalWatchdogS; // --watchdog-s
};

enum class command : std::uint8_t { usage, run, push_record, status, check_list, settle };
// The command line without the program's name.
command parse_args(const std::vector<std::string> &args, options &o, std::string &why);

// A series name: 1 to 16 of a-z, 0-9 and '-', not starting with '-'.
bool series_ok(const std::string &s);
// The record branch of a slot: rehearsal/<series>/<slot>, or eval mode's raw/<slot>.
std::string branch_of(const options &o);
// An attempt's directory in the repository: results/prereg/rehearsal/<series>/<slot>-<attempt>.
std::string repo_dir_of(const std::string &series, slot::slot_id s, int attempt);
// The same in o's mode: eval mode's is results/raw/<slot>-<attempt>.
std::string repo_dir_of(const options &o, slot::slot_id s, int attempt);

// ---- Records -----------------------------------------------------------------------------------

// One attempt's directory as pushed: the branch it was read from (or HEAD), its key-value files
// (empty when absent), and the series its path names.
struct record_dir {
    std::string branch;
    std::string slot; // its name, as in the directory's name
    int attempt = 0;
    aa::key_values start, end, voids;
    std::string series;
    aa::key_values launch;      // launch.tsv
    aa::key_values rule_d = {}; // rule-d.tsv
    // Eval mode's records: the last commit that changed its files, settled.tsv left out (so that
    // settling an attempt is not a late push of it), and the last that changed any.
    std::string commit = "", last_commit = "";
    aa::key_values settled = {}; // settled.tsv
};

enum class outcome : std::uint8_t {
    valid,      // it ended, and is not void
    void_d,     // void under (d): an error of the harness (a start record the launcher could not
                // push among them, its watchdog), a part past its time limit, or the system's
                // stop as rule (d)'s check finds it
    void_bc,    // void under (b) or (c) (S, E and T slots)
    stopped,    // it stopped before its end for a reason other than (d), SIGINT among them: its
                // slot ends there
    unresolved, // no end record, and rule (d)'s check has not settled why: a person does (--settle)
};
std::string name_of(outcome w);

struct judged {
    slot::slot_id slot = slot::slot_id::s1;
    int attempt = 0;
    std::uint64_t n = 0; // a part's length; 0 for S, E and T
    outcome what = outcome::valid;
    std::string why;
};

// The value of key in kv; "" when absent (the first, when repeated).
std::string value_of(const aa::key_values &kv, const std::string &key);
// "key<TAB>value" lines, the header line "key<TAB>value" skipped.
aa::key_values parse_kv(const std::string &text);
// An attempt from its files. false, with why, when its directory is not an attempt's: a slot name
// that is not one, or no start record.
bool judge(const record_dir &r, judged &out, std::string &why);

// One more than the largest attempt number on record, over every series (1 when there is none).
int next_attempt(const std::vector<record_dir> &records);

// S, E or T: "" when the slot may have another attempt, else why not. on_branch holds the slot's
// own attempts.
std::string slot_refusal(slot::slot_id s, const std::vector<judged> &on_branch);

// E0 or T0: the parts to run, in ascending N, each with its attempts so far, and the lengths left
// out because their part is on record or they have had their 3 attempts. A length on record with
// only void parts and fewer than 3 attempts must be asked again: a void part is repeated.
struct part_plan {
    std::vector<std::pair<std::uint64_t, int>> todo; // (n, attempts already made)
    std::vector<std::uint64_t> done, exhausted;
    std::string refusal; // "" when the parts may run
};
part_plan plan_parts(slot::slot_id s, const std::vector<std::uint64_t> &asked,
                     const std::vector<judged> &on_branch);

// ---- The run -----------------------------------------------------------------------------------

// How fcp_slot ended: its exit code, or the signal that ended it; whether it reached the start
// record's handshake; and what the watchdog saw.
struct child_end {
    int exit = 0;
    int signal = 0;
    bool ready = false;
    long pid = 0;
    bool watchdog_fired = false; // it stopped fcp_slot
    double largest_gap_s = -1;   // the longest wait for a heartbeat (from the start, or the
                                 // handshake's reply, to the first; between two; from the last to
                                 // the end); -1 when there is no watchdog
    std::uint64_t beats = 0;     // heartbeat bytes read
};

// What eval mode runs a slot with (bench/eval_start.hpp): all of it comes from GitHub and the
// tagged commits, and nothing from the command line.
struct eval_plan {
    int next = 1;                       // the next attempt's number, over all slots
    std::vector<judged> on_record;      // the slot's own attempts
    std::vector<std::uint64_t> lengths; // E0 and T0: every length of the slot
    std::vector<std::string> args;      // fcp_slot's options, its input files written out
    double watchdog_s = 0;
    aa::key_values inputs; // for launch.tsv: each input file, its commit and its SHA-256
};

struct hooks {
    // The checkout the launcher runs from: its tracked files unchanged, a GitHub noreply identity,
    // the remote known. false, with why, else. Not called in smoke.
    std::function<bool(std::string &commit, std::string &why)> checkout;
    // Eval mode: what o's slot runs with, from the checkout's commit. false, with why, when the
    // slot may not start or something cannot be read.
    std::function<bool(const options &o, const std::string &commit, eval_plan &out,
                       std::string &why)>
        plan_eval;
    // Every attempt directory on the mode's record branches. Not called in smoke.
    std::function<bool(std::vector<record_dir> &out, std::string &why)> records;
    // Commits a local directory's record files into repo_dir on branch and pushes it,
    // fast-forward only. It refuses a repo_dir on record with another start record. Not called in
    // smoke.
    std::function<bool(const std::string &branch, const std::string &local_dir,
                       const std::string &repo_dir, const std::string &message, std::string &commit,
                       std::string &why)>
        push;
    // Commits settled.tsv alone into repo_dir on branch and pushes it. It refuses one that is there
    // already, unless it is the same.
    std::function<bool(const std::string &branch, const std::string &repo_dir,
                       const aa::key_values &settled, const std::string &message,
                       std::string &commit, std::string &why)>
        push_settled;
    // Runs fcp_slot with argv; line gets each line it prints but the handshake's; ready is called
    // at the handshake and returns the reply. With watchdog_s above 0, the watchdog listens on
    // kHeartbeatFd (its clock restarts at the handshake's reply, so the push is not counted).
    std::function<child_end(const std::vector<std::string> &argv,
                            const std::function<void(const std::string &)> &line,
                            const std::function<std::string()> &ready, double watchdog_s)>
        run;
    // Rule (d)'s check after fcp_slot ended on a signal with no end record, the launcher still
    // running: the system's crash and memory-kill reports of its pid, since started_utc.
    std::function<rule_d::after_signal(long pid, int signal, const std::string &started_utc)>
        signal_check;
    // Rule (d)'s check of an attempt whose launcher ended with it (--push-record of a directory
    // with no launch.tsv), from its local directory and start record. false, with why, when it
    // cannot be made.
    std::function<bool(const std::string &dir, const aa::key_values &start, rule_d::after_loss &out,
                       std::string &why)>
        loss_check;
    // "" unless the start record's fcp_slot or launcher still runs (--push-record refuses then).
    std::function<std::string(const aa::key_values &start)> running;
    // Creates a new empty directory; false if it exists or cannot be made.
    std::function<bool(const std::string &path)> make_dir;
    std::function<bool(const std::string &path)> exists;
    // A key-value file; an empty list when it is absent, empty or unreadable.
    std::function<aa::key_values(const std::string &path)> read_kv;
    std::function<bool(const std::string &path, const aa::key_values &kv)> write_kv;
    std::function<bool(const std::string &path, const std::string &text)> write_text; // new file
    std::function<void(double seconds)> pause; // between push retries
    // true: Ctrl-C (SIGINT) reaches fcp_slot only, so the launcher still pushes; false: as before.
    std::function<void(bool hold)> hold_interrupts;
    std::function<double()> clock_s; // a monotonic clock, for the start push's wait
    std::function<std::string()> utc_now;
    std::function<void(const std::string &)> say;
    std::string launcher_sha256;
    std::string home; // shown as ~ in what is said and written
};

inline constexpr int kPushTries = 3;
inline constexpr double kPushRetryPauseS = 30;
// Calls once up to kPushTries times, kPushRetryPauseS apart, until it succeeds.
bool with_retries(const hooks &h, const std::function<void(const std::string &)> &say,
                  const std::function<bool()> &once, const std::string &why);

// Exit codes:
// 0 every attempt it planned ran and was pushed (void parts repeated as §3 says);
// 1 an attempt did not start, as fcp_slot stopped before its start record (its preflight failed,
//   or another refusal): the run stopped there, and nothing of it was pushed;
// 2 a usage error, or a refusal: the checkout, the records, the slot's state;
// 3 an attempt stopped other than under (d), or rule (d)'s check left it unresolved: the run
//   stopped there;
// 4 a push failed: the run stopped there; an attempt whose files were not pushed must be pushed
//   within 24 hours (--push-record).
int run_launch(const options &o, const hooks &h);

// --push-record: pushes one attempt's directory as it is, for an attempt whose launcher did not
// push its files. Its slot and attempt come from its start.tsv, whose mode must be o's; its series,
// when it has a launch.tsv, must be --series (eval mode has none). With no launch.tsv and no end
// record, the launcher ended with the attempt: rule (d)'s loss check runs first, and its verdict
// goes into launch.tsv and rule-d.tsv.
int run_push_record(const options &o, const hooks &h);

} // namespace fcp::bench::launch
