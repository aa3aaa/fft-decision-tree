// The launcher's real hooks (bench/launch.hpp, docs/launch.md): processes through posix_spawn,
// the records through git's plumbing, and the file system.
//
// A record commit never touches a working tree or the checkout's index: its tree is built in a
// temporary index from its parent (the branch's tip, or the commit the launcher runs from for a new
// branch) plus the attempt's record files. tools/check_provenance.sh checks those files and the
// commit's identity as the pre-commit hook would (the parent's tree was checked when it was
// committed); then git commit-tree commits it, and it is pushed fast-forward only. A push that git
// calls failed but that reached the remote is found on the next try (git ls-remote).
//
// The records: rehearsal/<series>/<slot> holds results/prereg/rehearsal/<series>/<slot>-<k>/. Each
// directory is read from its own branch first, then from the commit run from (a series merged, its
// branches gone), then from any other branch, for the attempt numbers.
#pragma once

#include "launch.hpp"

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace fcp::bench::launch {

using env_list = std::vector<std::pair<std::string, std::string>>;

struct proc_result {
    bool spawned = false;
    int exit = -1;
    int signal = 0;
    std::string out, err;
};

// Runs argv (argv[0] looked up on PATH) in cwd ("" for the launcher's), with env added to the
// launcher's environment and stdin from /dev/null; its stdout and stderr are read whole.
proc_result run_process(const std::vector<std::string> &argv, const env_list &env,
                        const std::string &cwd);

// hooks::run: fcp_slot with its stdout and stderr read line by line, and the handshake (on stdout)
// answered. While it runs, the launcher ignores SIGINT, so a Ctrl-C stops the attempt and the
// launcher still pushes its files; fcp_slot gets SIGINT's default, git keeps it ignored.
// With watchdog_s above 0, the watchdog: the heartbeat pipe is the child's kHeartbeatFd, and
// with no heartbeat for watchdog_s seconds (uptime, so sleep does not count) the child gets
// SIGABRT, then SIGKILL grace_s later (kWatchdogGraceS).
child_end run_child(const std::vector<std::string> &argv,
                    const std::function<void(const std::string &)> &line,
                    const std::function<std::string()> &ready, double watchdog_s);
child_end run_child_with(const std::vector<std::string> &argv,
                         const std::function<void(const std::string &)> &line,
                         const std::function<std::string()> &ready, double watchdog_s,
                         double grace_s);

struct git_store {
    std::string repo = "."; // the checkout; its top level once checked
    std::string remote = "origin";
    std::string prefix = kRehearsalPrefix; // the record branches: <prefix>/...
    std::string root = kRehearsalRoot;     // their attempts' directories
    // Rehearsals: <prefix>/<series>/<slot> holds <root>/<series>/<slot>-<k>/. false, for eval
    // mode: <prefix>/<slot> holds <root>/<slot>-<k>/, and records() gives each one's commit.
    bool by_series = true;
    std::string provenance; // default: <top level>/tools/check_provenance.sh
    env_list env;           // added to every git call (the tests: an empty global config)
    std::string head;       // the commit run from, once checked
    // Per branch, the last commit whose push git called failed (it may have reached the remote).
    mutable std::map<std::string, std::string> tried;

    proc_result git(const std::vector<std::string> &args, const env_list &extra = {}) const;
    bool checkout(std::string &commit, std::string &why);
    bool records(std::vector<record_dir> &out, std::string &why) const;
    bool push(const std::string &branch, const std::string &local_dir, const std::string &repo_dir,
              const std::string &message, std::string &commit, std::string &why) const;
    // hooks::push_settled.
    bool push_settled(const std::string &branch, const std::string &repo_dir,
                      const aa::key_values &settled, const std::string &message,
                      std::string &commit, std::string &why) const;

  private:
    bool parent_of(const std::string &branch, std::string &parent, bool &on_remote,
                   std::string &why) const;
    bool push_files(const std::string &branch, const std::string &parent, bool on_remote,
                    const std::vector<std::pair<std::string, std::string>> &files,
                    const std::string &message, std::string &commit, std::string &why) const;
};

// hooks' file, clock, interrupt and voice members on the real system.
void system_file_hooks(hooks &h);

// ---- Rule (d)'s check on the real system (rule_d.hpp) ------------------------------------------

// Where the system's reports are. Each directory's Retired/ is read too.
struct report_dirs {
    std::string user;                                       // the user's processes' crash reports
    std::string system = "/Library/Logs/DiagnosticReports"; // memory-kill and panic reports
    std::string install_log = "/var/log/install.log";
};
report_dirs default_report_dirs(const std::string &home); // user: <home>/Library/Logs/...

// A boot or an orderly shutdown, as wtmp records them.
struct boot_record {
    bool boot = false; // else a shutdown
    long long time = 0;
};

// What the checks ask the system, so the tests can answer instead: its last boot, wtmp's boot and
// shutdown records (false when they cannot be read), the kernel's reason for the shutdown before
// this boot, the unified log's text for a predicate from one time to another, the time now, and
// a pause between looks for a report.
struct system_view {
    std::function<long long()> boot;
    std::function<bool(std::vector<boot_record> &out)> records;
    std::function<std::string()> shutdown_reason;
    std::function<std::string(long long from, long long to, const std::string &predicate)> log;
    std::function<long long()> now;
    std::function<void(double seconds)> pause;
};
system_view real_system();

// hooks::signal_check: the kernel's memory-kill line for pid in the log of the last 5 minutes,
// then fcp_slot's crash reports and the memory-kill reports written since started_utc, looked
// for every 2 s for up to wait_s while none names pid (the system writes them a little after the
// process ends).
rule_d::after_signal signal_check(const report_dirs &d, const system_view &v, long pid, int signal,
                                  const std::string &started_utc, double wait_s);
// hooks::loss_check: from the attempt's local directory dir and its start record's started_utc,
// pid, ppid and watchdog_s.
bool loss_check(const report_dirs &d, const system_view &v, const std::string &dir,
                const aa::key_values &start, rule_d::after_loss &out, std::string &why);
// hooks::running: "" unless the start record's fcp_slot (pid) or launcher (ppid) still runs.
std::string still_running(const aa::key_values &start);

} // namespace fcp::bench::launch
