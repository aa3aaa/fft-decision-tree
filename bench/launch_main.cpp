// fcp_launch: the launcher (docs/launch.md). It runs fcp_slot's attempts, pushes each start record
// before the attempt's timing starts and its files when it ends, and runs E0's and T0's parts in
// ascending N: rehearsals on train lengths, and eval mode's slots (docs/eval.md).
//
//     fcp_launch --rehearsal --series NAME --slot S1 --list FILE --records DIR [--max-load15 X]
//     fcp_launch --rehearsal --series NAME --slot E0 --n N[,N...] --records DIR
//                --estimate THETA0 [--b2_1 .. --b2_3 THETA] [--b1fit_1 .. --b1fit_3 THETA]
//                [--vdsp RULE] [--partial] [--time-limit-s S] [--max-load15 X]
//     fcp_launch --rehearsal --smoke [--series NAME] --slot ... --records DIR ...
//                                         (no git: nothing is read, committed or pushed)
//     fcp_launch --rehearsal --series NAME --push-record DIR
//                                         (push one attempt's files that were not pushed)
//     fcp_launch --eval ...               (the usage below; docs/eval.md)
//
// Common options: --remote NAME (default origin), --fcp-slot PATH (default: the fcp_slot next to
// this binary), --watchdog-s S (120 to 86400, default 3600: no batch ending in S seconds stops the
// attempt). Run it from the checkout whose commit it records, that commit on the remote: the
// records go to the branch rehearsal/NAME/<slot> of the remote, each attempt under
// results/prereg/rehearsal/NAME/<slot>-<k>/. --records must be outside the checkout.
// The exit codes are run_launch's (bench/launch.hpp).
#include "digest.hpp"
#include "eval_start.hpp"
#include "launch.hpp"
#include "launch_git.hpp"
#include "settle.hpp"

#include <climits>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mach-o/dyld.h>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {

using namespace fcp::bench;
using namespace fcp::bench::launch;

int usage(const std::string &why)
{
    std::fprintf(
        stderr,
        "fcp_launch: %s\n"
        "usage: fcp_launch --rehearsal --series NAME --slot SLOT --records DIR\n"
        "                  (--list FILE | --n N[,N...] --estimate THETA0 ...)\n"
        "                  [--remote NAME] [--fcp-slot PATH] [--watchdog-s S] [--smoke]\n"
        "                  [fcp_slot's options]\n"
        "       fcp_launch --rehearsal --series NAME --push-record DIR [--remote NAME]\n"
        "       fcp_launch --eval --status [--remote NAME]\n"
        "       fcp_launch --eval --slot SLOT --check-list FILE [--remote NAME]\n"
        "       fcp_launch --eval --slot SLOT --records DIR [--parts K] [--fcp-slot PATH]\n"
        "                  [--remote NAME]\n"
        "       fcp_launch --eval --push-record DIR [--remote NAME]\n"
        "       fcp_launch --eval --settle ATTEMPT [--as CAUSE --evidence TEXT] [--remote NAME]\n",
        why.c_str());
    return 2;
}

std::string executable_path()
{
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) {
        return "";
    }
    buf.resize(std::strlen(buf.c_str()));
    char real[PATH_MAX];
    return realpath(buf.c_str(), real) != nullptr ? std::string(real) : buf;
}

} // namespace

int main(int argc, char **argv)
{
    // A write to a child that has gone gives EPIPE, not a signal (bench/launch_git.cpp).
    std::signal(SIGPIPE, SIG_IGN);
    options o;
    std::string why;
    const std::vector<std::string> args(argv + 1, argv + argc);
    const command cmd = parse_args(args, o, why);
    if (cmd == command::usage) {
        return usage(why);
    }

    eval::sources from;
    from.git.remote = o.remote;
    from.activity = eval::gh_activity;
    from.boot = real_system().boot;
    if (cmd == command::status || cmd == command::check_list) {
        eval::view v;
        if (!eval::read_world(from, v, why)) {
            std::fprintf(stderr, "fcp_launch: cannot say what eval mode may start: %s\n",
                         why.c_str());
            return 2;
        }
        if (cmd == command::check_list) {
            std::ifstream in(o.check_list, std::ios::binary);
            std::stringstream text;
            text << in.rdbuf();
            if (!in || !text) {
                std::fprintf(stderr, "fcp_launch: cannot read %s\n", o.check_list.c_str());
                return 2;
            }
            const std::string name = slot::name_of(o.slot);
            why = eval::list_refusal(from.git, v.w, o.slot, text.str());
            if (!why.empty()) {
                std::fprintf(stderr, "fcp_launch: %s would not start on %s: %s\n", name.c_str(),
                             o.check_list.c_str(), why.c_str());
                return 1;
            }
            std::printf("ok   %s has the plans that %c0 chose, as %s asks\n", o.check_list.c_str(),
                        name[0], name.c_str());
            return 0;
        }
        for (const std::string &line : eval::status_lines(v)) {
            std::printf("%s\n", line.c_str());
        }
        return 0;
    }

    // Git runs in the checkout (git -C), so the attempts' directories are named absolutely.
    for (std::string *dir : {&o.records, &o.push_record}) {
        if (dir->empty()) {
            continue;
        }
        char real[PATH_MAX];
        struct stat st{};
        if (realpath(dir->c_str(), real) == nullptr || stat(real, &st) != 0 ||
            !S_ISDIR(st.st_mode)) {
            return usage(*dir + " is not a directory");
        }
        *dir = real;
    }
    const std::string self = executable_path();
    hooks h;
    system_file_hooks(h);
    const char *home = std::getenv("HOME");
    h.home = home != nullptr ? home : "";
    if (self.empty() || !sha256_file(self, h.launcher_sha256, why)) {
        std::fprintf(stderr, "fcp_launch: cannot hash its own binary: %s\n", why.c_str());
        return 2;
    }
    if (o.fcp_slot.empty()) {
        o.fcp_slot = self.substr(0, self.rfind('/') + 1) + "fcp_slot";
    }
    if (cmd == command::run && access(o.fcp_slot.c_str(), X_OK) != 0) {
        std::fprintf(stderr, "fcp_launch: no fcp_slot to run at %s\n", o.fcp_slot.c_str());
        return 2;
    }

    git_store g;
    g.remote = o.remote;
    if (o.eval) {
        g.prefix = kRawPrefix;
        g.root = kRawRoot;
        g.by_series = false;
    }
    h.plan_eval = [&from](const options &with, const std::string &commit, eval_plan &out,
                          std::string &w) {
        std::string sha;
        return sha256_file(with.fcp_slot, sha, w) &&
               eval::plan_slot(from, with, commit, sha, out, w);
    };
    h.checkout = [&g, &o](std::string &commit, std::string &w) {
        if (!g.checkout(commit, w)) {
            return false;
        }
        // The attempts' files are written outside the checkout, so that none is the checkout's.
        char real[PATH_MAX];
        const std::string top = realpath(g.repo.c_str(), real) != nullptr ? real : g.repo;
        for (const std::string *dir : {&o.records, &o.push_record}) {
            if (*dir == top || dir->compare(0, top.size() + 1, top + "/") == 0) {
                w = *dir + " is inside the checkout: keep the attempts' files outside it";
                return false;
            }
        }
        return true;
    };
    h.records = [&g](std::vector<record_dir> &out, std::string &w) { return g.records(out, w); };
    h.push = [&g](const std::string &branch, const std::string &local, const std::string &repo,
                  const std::string &message, std::string &commit,
                  std::string &w) { return g.push(branch, local, repo, message, commit, w); };
    h.push_settled = [&g](const std::string &branch, const std::string &repo,
                          const aa::key_values &settled, const std::string &message,
                          std::string &commit, std::string &w) {
        return g.push_settled(branch, repo, settled, message, commit, w);
    };
    h.run = run_child;
    // Rule (d)'s check reads the system's reports (docs/launch.md §3).
    const report_dirs reports = default_report_dirs(h.home);
    const system_view sys = real_system();
    h.signal_check = [reports, sys](long pid, int sig, const std::string &started_utc) {
        return signal_check(reports, sys, pid, sig, started_utc,
                            rule_d::is_crash_signal(sig) ? 60 : 20);
    };
    h.loss_check = [reports, sys](const std::string &dir, const aa::key_values &start,
                                  rule_d::after_loss &out, std::string &w) {
        return loss_check(reports, sys, dir, start, out, w);
    };
    h.running = still_running;
    return cmd == command::push_record ? run_push_record(o, h)
           : cmd == command::settle    ? run_settle(o, h)
                                       : run_launch(o, h);
}
