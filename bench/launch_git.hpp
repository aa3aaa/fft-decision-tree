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
child_end run_child(const std::vector<std::string> &argv,
                    const std::function<void(const std::string &)> &line,
                    const std::function<std::string()> &ready);

struct git_store {
    std::string repo = "."; // the checkout; its top level once checked
    std::string remote = "origin";
    std::string prefix = kRehearsalPrefix; // the record branches: <prefix>/...
    std::string root = kRehearsalRoot;     // their attempts' directories
    std::string provenance;                // default: <top level>/tools/check_provenance.sh
    env_list env;     // added to every git call (the tests: an empty global config)
    std::string head; // the commit run from, once checked
    // Per branch, the last commit whose push git called failed (it may have reached the remote).
    mutable std::map<std::string, std::string> tried;

    proc_result git(const std::vector<std::string> &args, const env_list &extra = {}) const;
    bool checkout(std::string &commit, std::string &why);
    bool records(std::vector<record_dir> &out, std::string &why) const;
    bool push(const std::string &branch, const std::string &local_dir, const std::string &repo_dir,
              const std::string &message, std::string &commit, std::string &why) const;
};

// hooks' file, clock, interrupt and voice members on the real system.
void system_file_hooks(hooks &h);

} // namespace fcp::bench::launch
