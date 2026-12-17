// Rule (d)'s check (docs/prereg.md §3, Void; docs/launch.md §3): what the system shows about an
// attempt that ended without its end record, and the verdict that gives. An attempt is void under
// (d) if the system stopped it (a kernel panic, a power, battery or thermal shutdown, a restart for
// an update, a memory kill, as the system log shows) or the harness ended itself (an error, its
// crash report, or the watchdog). A stop that a person or another process caused is not.
//
// Everything here is pure: the reports' and the log's text come in, a verdict goes out. The
// launcher's real hooks (bench/launch_git.cpp) read the files and run the commands.
#pragma once

#include "aa_config.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace fcp::bench::rule_d {

// ---- A small JSON reader, for the system's .ips reports ----------------------------------------

struct json {
    enum class kind : std::uint8_t { null, boolean, number, string, array, object };
    kind k = kind::null;
    bool b = false;
    double num = 0;
    std::string str;
    std::vector<json> items;                           // an array's
    std::vector<std::pair<std::string, json>> members; // an object's, in order
    // An object's member, or nullptr.
    const json *get(const std::string &key) const;
};
// One JSON value, the whole text (white space around it allowed); false, with why, else.
bool parse_json(const std::string &text, json &out, std::string &why);

// ---- The reports -------------------------------------------------------------------------------

// A crash report (~/Library/Logs/DiagnosticReports/<process>-<date>.ips): a JSON header line, then
// the JSON body. termination.byPid names the process that ended it: its own pid for a crash of
// its own, another's for a signal sent to it.
struct crash_report {
    std::string file; // its name, without the directory
    std::string proc; // procName
    long pid = 0;
    std::string signal;    // exception.signal, such as SIGSEGV
    std::string exception; // exception.type, such as EXC_BAD_ACCESS
    std::string by_proc;   // termination.byProc
    long by_pid = 0;       // termination.byPid; 0 when absent
};
bool parse_crash_report(const std::string &text, crash_report &out);

// A memory-kill report (/Library/Logs/DiagnosticReports/JetsamEvent-<date>.ips): whether the
// process with pid is in it with a kill reason (such as per-process-limit), and its name.
bool jetsam_reason(const std::string &text, long pid, std::string &name, std::string &reason);

// "Previous shutdown cause: N" in the system log's text, which the kernel writes at boot.
bool shutdown_cause(const std::string &log_text, int &cause);

// A shutdown cause's kind: a reading of the codes macOS logs (docs/launch.md §9).
enum class cause_kind : std::uint8_t { power, battery, thermal, software, button, other };
cause_kind kind_of(int cause);
std::string meaning_of(int cause);

// ---- Times -------------------------------------------------------------------------------------

// Seconds since 1970 from "YYYY-MM-DDTHH:MM:SSZ"; false if it is not that.
bool parse_utc(const std::string &s, long long &t);
std::string utc_of(long long t);
// The time at the start of an install.log line, "YYYY-MM-DD HH:MM:SS+HH" (or -HH, +HHMM).
bool install_log_time(const std::string &line, long long &t);
// Whether install.log shows an update between from and to: softwareupdated, as it starts, writes
// "Previous System Version : A, Current System Version : B"; A and B differ after an update.
bool update_between(const std::string &install_log, long long from, long long to);

// ---- Verdicts ----------------------------------------------------------------------------------

enum class verdict_kind : std::uint8_t {
    d,          // void under (d)
    stopped,    // a person or another process stopped it: not under (d)
    unresolved, // the evidence does not say
};
std::string name_of(verdict_kind v); // "d", "stopped", "unresolved", as launch.tsv holds them
bool parse_verdict(const std::string &s, verdict_kind &v);

struct verdict {
    verdict_kind what = verdict_kind::unresolved;
    std::string why;
};

// The signals whose default action leaves a crash report.
bool is_crash_signal(int sig);

// fcp_slot ended on a signal while the launcher ran on, so the system did not shut down: a crash
// report of its pid, or a memory-kill report naming it, is the system's word.
struct after_signal {
    int signal = 0;
    long pid = 0;
    std::vector<crash_report> crashes; // the reports found; the one of pid is used
    std::string jetsam_file, jetsam_reason;
};
verdict judge_signal(const after_signal &e);

// The launcher ended too (its launch.tsv is missing), so --push-record asks what happened from
// the attempt's start on.
struct after_loss {
    long long start = 0;             // the attempt's start (start.tsv's started_utc)
    long long boot = 0;              // the Mac's last boot (kern.boottime)
    long slot_pid = 0;               // start.tsv's pid: fcp_slot
    long launcher_pid = 0;           // start.tsv's ppid: the launcher
    std::vector<std::string> panics; // panic reports written between start and 10 minutes after
                                     // boot
    bool cause_found = false;
    int cause = 0;                     // the boot's "Previous shutdown cause"
    bool update = false;               // install.log shows an update from start to an hour
                                       // after boot
    std::vector<crash_report> crashes; // fcp_slot's and fcp_launch's, written after start
    std::string jetsam_file;           // a memory-kill report naming either pid
    std::string jetsam_name, jetsam_reason;
};
verdict judge_loss(const after_loss &e);

// The evidence and verdict as rule-d.tsv's lines.
aa::key_values lines_of(const after_signal &e, const verdict &v);
aa::key_values lines_of(const after_loss &e, const verdict &v);

} // namespace fcp::bench::rule_d
