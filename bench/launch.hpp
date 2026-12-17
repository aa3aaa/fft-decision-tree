// fcp_launch, the launcher (docs/launch.md; docs/prereg.md §2 and §3). It numbers attempts from
// the records pushed so far, runs fcp_slot for each one, pushes each attempt's start record before
// its timing starts and the rest of its files when it ends, and runs E0's and T0's parts in
// ascending N, a void part again up to 3 attempts. Rehearsal mode only so far: eval mode, its tags
// and builds.tsv come later.
//
// Everything that touches git, the child process, files or the clock comes through hooks, so the
// tests run the launcher on fakes; bench/launch_git.hpp holds the real ones.
#pragma once

#include "aa_config.hpp"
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
// The launcher's own files in each attempt's directory, written when the attempt has ended: its
// record, and every line fcp_slot printed (a failed preflight's log among them, §3 Attempts).
inline constexpr const char *kLaunchFile = "launch.tsv";
inline constexpr const char *kOutputFile = "fcp_slot-output.txt";

struct options {
    bool rehearsal = false; // --rehearsal, the only mode so far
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
};

enum class command : std::uint8_t { usage, run, push_record };
// The command line without the program's name.
command parse_args(const std::vector<std::string> &args, options &o, std::string &why);

// A series name: 1 to 16 of a-z, 0-9 and '-', not starting with '-'.
bool series_ok(const std::string &s);
// The record branch of a slot: rehearsal/<series>/<slot>.
std::string branch_of(const options &o);
// An attempt's directory in the repository: results/prereg/rehearsal/<series>/<slot>-<attempt>.
std::string repo_dir_of(const std::string &series, slot::slot_id s, int attempt);

// ---- Records -----------------------------------------------------------------------------------

// One attempt's directory as pushed: the branch it was read from (or HEAD), its key-value files
// (empty when absent), and the series its path names.
struct record_dir {
    std::string branch;
    std::string slot; // its name, as in the directory's name
    int attempt = 0;
    aa::key_values start, end, voids;
    std::string series;
    aa::key_values launch; // launch.tsv
};

enum class outcome : std::uint8_t {
    valid,      // it ended, and is not void
    void_d,     // void under (d): an error of the harness (a start record the launcher could not
                // push among them), or a part past its time limit
    void_bc,    // void under (b) or (c) (S, E and T slots)
    stopped,    // it stopped before its end for a reason other than (d), SIGINT among them: its
                // slot ends there
    unresolved, // no end record, and not SIGINT: it needs the system log (rule (d))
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
// record's handshake.
struct child_end {
    int exit = 0;
    int signal = 0;
    bool ready = false;
};

struct hooks {
    // The checkout the launcher runs from: its tracked files unchanged, a GitHub noreply identity,
    // the remote known. false, with why, else. Not called in smoke.
    std::function<bool(std::string &commit, std::string &why)> checkout;
    // Every attempt directory on the mode's record branches. Not called in smoke.
    std::function<bool(std::vector<record_dir> &out, std::string &why)> records;
    // Commits a local directory's record files into repo_dir on branch and pushes it,
    // fast-forward only. It refuses a repo_dir on record with another start record. Not called in
    // smoke.
    std::function<bool(const std::string &branch, const std::string &local_dir,
                       const std::string &repo_dir, const std::string &message, std::string &commit,
                       std::string &why)>
        push;
    // Runs fcp_slot with argv; line gets each line it prints but the handshake's; ready is called
    // at the handshake and returns the reply.
    std::function<child_end(const std::vector<std::string> &argv,
                            const std::function<void(const std::string &)> &line,
                            const std::function<std::string()> &ready)>
        run;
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

// Exit codes:
// 0 every attempt it planned ran and was pushed (void parts repeated as §3 says);
// 1 an attempt did not start, as fcp_slot stopped before its start record (its preflight failed,
//   or another refusal): the run stopped there, and nothing of it was pushed;
// 2 a usage error, or a refusal: the checkout, the records, the slot's state;
// 3 an attempt stopped other than under (d), or with no end record: the run stopped there;
// 4 a push failed: the run stopped there; an attempt whose files were not pushed must be pushed
//   within 24 hours (--push-record).
int run_launch(const options &o, const hooks &h);

// --push-record: pushes one attempt's directory as it is, for an attempt whose launcher did not
// push its files. Its slot and attempt come from its start.tsv; its series, when it has a
// launch.tsv, must be --series.
int run_push_record(const options &o, const hooks &h);

} // namespace fcp::bench::launch
