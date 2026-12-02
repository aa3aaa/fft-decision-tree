// fcp_context: the "context matters" test of docs/plan.md's M2 row (docs/context-test.md,
// bench/context.hpp). Each pass of the 7-smooth train parents' plans at its in-parent strides,
// against the same work with unit batch strides. Exploratory: it has no pass or fail.
//
//     fcp_context --out DIR [--run K] [--radix8-unit] [--max-load15 X]
//     fcp_context --smoke --out DIR         (three parents, three rounds; never under results/)
//     fcp_context --list [--radix8-unit]    (what a run would time; times nothing, takes no lock)
//
// No option names a length. A run does the preflight itself and holds the bench lock until it
// exits. It opens each file "wx" in an existing directory and never overwrites one. Exit codes: 0
// every parent ran, whatever the ratios; 1 a sentinel batch flagged in the preflight; 2 a usage,
// length, build or --out refusal; 3 a write failed, and nothing was timed if that was config.tsv's
// first part; 5 the reference guard failed in a full run; 6 the preflight or QoS failed; 8 the
// output directory missing, an output file there, or one that could not be created (nothing is left
// behind).
#include "clockdiag.hpp"
#include "clockdiag_sys.hpp"
#include "context.hpp"
#include "fcp/planner.hpp"
#include "lengths.hpp"
#include "plan_instance.hpp"
#include "power.hpp"
#include "sysprobe.hpp"

#include <sys/stat.h>

#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <string>
#include <vector>

#ifndef FCP_CONTEXT_BUILD_TYPE
#define FCP_CONTEXT_BUILD_TYPE "unknown"
#endif
#ifndef FCP_CONTEXT_NATIVE
#define FCP_CONTEXT_NATIVE 0
#endif

namespace {

using namespace fcp;
using namespace fcp::bench;
using clockdiag::tsv_file;

const char *kFiles[] = {"config.tsv", "ledger.tsv", "passes.tsv", "power.tsv", "summary.tsv"};

std::string utc_now()
{
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
    gmtime_r(&t, &tm);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

std::string real_path(const std::string &p)
{
    char buf[PATH_MAX];
    return realpath(p.c_str(), buf) != nullptr ? std::string(buf) : std::string();
}

format::plan parent_plan(std::uint64_t n)
{
    return planner::plan(n, false, false);
}

// The session of one run or smoke.
int run_session(const context::options &o)
{
    const std::uint64_t t_start = now_ticks();
    const char *home_env = std::getenv("HOME");
    const std::string home = home_env != nullptr ? home_env : "";
    preflight_options popt;
    popt.max_load15 = o.max_load15;
    popt.lock_path = (home.empty() ? std::string("/tmp") : home) + "/.fcp-bench.lock";

    auto path = [&](const std::string &f) { return o.out + "/" + f; };
    std::map<std::string, tsv_file> files;
    std::map<std::string, bool> reported;
    auto check_file = [&](tsv_file &f) {
        if (!f.ok() && !reported[f.name()]) {
            reported[f.name()] = true;
            std::fprintf(stderr, "fcp_context: writing %s failed: %s; the output is incomplete\n",
                         clockdiag::redact_home(path(f.name()), home).c_str(),
                         std::strerror(f.error()));
        }
        return f.ok();
    };
    auto write_config = [&](const aa::key_values &kvs) {
        tsv_file &cf = files["config.tsv"];
        for (const auto &kv : kvs) {
            cf.line(kv.first + "\t" + kv.second);
        }
        cf.flush();
        return check_file(cf);
    };

    context::hooks h;
    h.files_absent = [&](std::string &why) {
        struct stat st{};
        if (stat(o.out.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
            why = o.out + " is not an existing directory (the tool never creates one)";
            return false;
        }
        for (const char *f : kFiles) {
            // lstat: a dangling symlink is absent to stat, but "wx" (O_EXCL) refuses it.
            if (lstat(path(f).c_str(), &st) == 0) {
                why = path(f) + " exists";
                return false;
            }
        }
        return true;
    };
    h.resolve = real_path;
    h.preflight = [&](power_sample *gate) { return preflight(popt, gate); };
    h.qos = [] { return set_interactive_qos(); };
    h.power = [] { return read_power(); };
    h.thermal = [] { return read_thermal_level(); };
    h.threads = [] { return read_thread_count(); };
    h.create_files = [&](std::string &why) {
        std::vector<std::string> created;
        for (const char *f : kFiles) {
            errno = 0;
            std::FILE *fp = std::fopen(path(f).c_str(), "wx");
            if (fp == nullptr) {
                why = "cannot create " + path(f) + ": " + std::strerror(errno);
                // Nothing was written to them: remove the files this call created, so that exit 8
                // leaves the directory as it found it.
                for (auto &kv : files) {
                    kv.second.close();
                }
                files.clear();
                for (const std::string &c : created) {
                    if (std::remove(path(c).c_str()) != 0) {
                        why += "; could not remove the empty " + c;
                    }
                }
                return false;
            }
            created.emplace_back(f);
            files.emplace(f, tsv_file(fp, f));
        }
        files["config.tsv"].line("key\tvalue");
        files["ledger.tsv"].line(clockdiag2::ledger_header());
        files["passes.tsv"].line(context::pass_row::header());
        files["power.tsv"].line(power_row::header());
        files["summary.tsv"].line(context::group_row::header());
        return true;
    };
    h.host = [] {
        const clockdiag::sys::sys_info si = clockdiag::sys::sysinfo();
        return context::host_facts{si.hw_model,    si.cpu_brand,           si.macos_version,
                                   si.macos_build, FCP_CONTEXT_BUILD_TYPE, FCP_CONTEXT_NATIVE != 0,
                                   utc_now()};
    };
    h.config = write_config;
    h.flush = [&](const context::run_data &d) {
        files["ledger.tsv"].rows(d.ledger);
        files["passes.tsv"].rows(d.passes);
        files["power.tsv"].rows(d.power);
        files["summary.tsv"].rows(d.summary);
        for (auto &kv : files) {
            check_file(kv.second);
        }
    };
    h.say = [](const std::string &s) {
        std::printf("%s\n", s.c_str());
        std::fflush(stdout);
    };
    h.to_ns = [](std::uint64_t t) { return ticks_to_ns(t); };
    h.parent_plan = parent_plan;
    h.make_factory = [](const context::blob_ptr &blob) { return plan_factory(blob); };

    context::run_data d;
    const int session = context::run_context(length_table::builtin(), o, home, t_start, h, d);
    if (files.empty()) {
        return session; // refused before the files were created: nothing to close
    }
    // The data files are closed first, then config.tsv gets the exit as it then stands. Only its
    // own close can fail after that line, and the process's exit is then the record.
    bool write_failed = std::fflush(stdout) != 0 || std::ferror(stdout) != 0;
    for (auto &kv : files) {
        if (kv.first != "config.tsv") {
            kv.second.close();
        }
        write_failed = !check_file(kv.second) || write_failed;
    }
    int exit = clockdiag::final_exit(session, write_failed);
    write_config(
        context::config_tail(d, utc_now(), ticks_to_ns(now_ticks() - t_start) / 1e9, exit));
    files["config.tsv"].close();
    exit = clockdiag::final_exit(exit, !check_file(files["config.tsv"]));
    if (exit == 3 && session == 0) {
        std::fprintf(stderr,
                     "fcp_context: exit 3: the session ran, but its output is incomplete\n");
    }
    return exit;
}

} // namespace

int main(int argc, char **argv)
{
    context::options o;
    o.release_native = std::strcmp(FCP_CONTEXT_BUILD_TYPE, "Release") == 0 && FCP_CONTEXT_NATIVE;
    switch (context::parse_args(std::vector<std::string>(argv + 1, argv + argc), o)) {
    case context::command::usage:
        std::fprintf(stderr, "usage: fcp_context --out DIR [--run K] [--radix8-unit] "
                             "[--max-load15 X]\n"
                             "       fcp_context --smoke --out DIR\n"
                             "       fcp_context --list [--radix8-unit]\n");
        return 2;
    case context::command::list:
        for (const std::string &line :
             context::list_lines(length_table::builtin(), o.radix8_unit, parent_plan)) {
            std::printf("%s\n", line.c_str());
        }
        return std::fflush(stdout) == 0 ? 0 : 3;
    case context::command::run:
        break;
    }
    std::printf("fcp_context: the context test (docs/context-test.md), exploratory, no pass or "
                "fail\n");
    std::fflush(stdout);
    return run_session(o);
}
