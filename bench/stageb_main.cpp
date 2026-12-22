// fcp_stageb: Stage B of the cost model, whole plans timed on train lengths (docs/stage-b.md,
// bench/stageb.hpp). It has no pass or fail.
//
//     fcp_stageb --plans FILE --out DIR [--run K] [--max-load15 X] [--continue DIR]...
//     fcp_stageb --smoke --plans FILE --out DIR   (the first plan of each length, three rounds;
//                                                  never under results/)
//
// The plan list names every length and plan it times; each must be a train length. A run does the
// preflight itself and holds the bench lock until it exits. It opens each file "wx" in an existing
// directory and never overwrites one. The exit codes are run_stageb's (bench/stageb.hpp).
//
// Once the files are there, SIGINT (Ctrl-C), SIGTERM or SIGHUP ends the run after the batch under
// way, with its files whole; a second one kills it. --continue times the lengths that a stopped or
// killed run left: it names each earlier part's directory, in order, and reads them only.
#include "clockdiag.hpp"
#include "clockdiag_sys.hpp"
#include "fcp/planner.hpp"
#include "lengths.hpp"
#include "plan_instance.hpp"
#include "power.hpp"
#include "stageb.hpp"
#include "sysprobe.hpp"

#include <sys/stat.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#ifndef FCP_STAGEB_BUILD_TYPE
#define FCP_STAGEB_BUILD_TYPE "unknown"
#endif
#ifndef FCP_STAGEB_NATIVE
#define FCP_STAGEB_NATIVE 0
#endif
#ifndef FCP_STAGEB_BOUNDS
#define FCP_STAGEB_BOUNDS 0 // 1: this build has fcp_core_checked (bench/bounds.hpp)
#endif

namespace {

using namespace fcp;
using namespace fcp::bench;
using clockdiag::tsv_file;

const char *kFiles[] = {"config.tsv", "ledger.tsv", "cells.tsv",
                        "power.tsv",  "tries.tsv",  "summary.tsv"};

std::atomic<bool> asked_to_stop{false};
static_assert(std::atomic<bool>::is_always_lock_free); // a signal handler writes it

extern "C" void on_stop_signal(int)
{
    asked_to_stop = true;
}

// The first signal asks run_stageb to stop; SA_RESETHAND leaves the second its default, a kill. A
// closed terminal (SIGHUP) also ends what reads the output, which must not kill the run before its
// files are whole: SIGPIPE is ignored.
void listen_for_stop()
{
    struct sigaction sa{};
    sa.sa_handler = on_stop_signal;
    sa.sa_flags = static_cast<int>(SA_RESETHAND);
    sigemptyset(&sa.sa_mask);
    for (const int s : {SIGINT, SIGTERM, SIGHUP}) {
        sigaction(s, &sa, nullptr);
    }
    std::signal(SIGPIPE, SIG_IGN);
}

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

// The parts that --continue names. Throws std::invalid_argument for one that cannot be read.
std::vector<stageb::earlier_part> read_parts(const std::vector<std::string> &dirs)
{
    std::vector<stageb::earlier_part> out;
    for (const std::string &dir : dirs) {
        std::ifstream config(dir + "/config.tsv"), cells(dir + "/cells.tsv"),
            tries(dir + "/tries.tsv");
        if (!config || !cells || !tries) {
            throw std::invalid_argument("cannot read config.tsv, cells.tsv and tries.tsv in " +
                                        dir);
        }
        try {
            out.push_back(stageb::parse_part(dir, config, cells, tries));
        } catch (const std::invalid_argument &ex) {
            throw std::invalid_argument(dir + ": " + ex.what());
        }
    }
    return out;
}

int run_session(const stageb::options &o, const std::vector<stageb::plan_spec> &list,
                const std::vector<stageb::earlier_part> &before, const load_reading &load_at_start)
{
    const std::uint64_t t_start = now_ticks();
    const char *home_env = std::getenv("HOME");
    const std::string home = home_env != nullptr ? home_env : "";
    preflight_options popt;
    popt.max_load15 = o.max_load15;
    popt.load_at_start = load_at_start;
    popt.lock_path = (home.empty() ? std::string("/tmp") : home) + "/.fcp-bench.lock";

    auto path = [&](const std::string &f) { return o.out + "/" + f; };
    std::map<std::string, tsv_file> files;
    std::map<std::string, bool> reported;
    auto check_file = [&](tsv_file &f) {
        if (!f.ok() && !reported[f.name()]) {
            reported[f.name()] = true;
            std::fprintf(stderr, "fcp_stageb: writing %s failed: %s; the output is incomplete\n",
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

    // The session's blobs: the sentinel's for the whole run, each length's while it runs. Both
    // directories are removed with their files.
    std::unique_ptr<blob_dir> session_blobs, group_blobs;

    stageb::hooks h;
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
        files["ledger.tsv"].line(micro::ledger_rec::header());
        files["cells.tsv"].line(stageb::cell_row::header());
        files["power.tsv"].line(power_row::header());
        files["tries.tsv"].line(try_row::header());
        files["summary.tsv"].line(stageb::summary_header());
        listen_for_stop();
        return true;
    };
    h.host = [] {
        const clockdiag::sys::sys_info si = clockdiag::sys::sysinfo();
        return micro::host_facts{si.hw_model,    si.cpu_brand,          si.macos_version,
                                 si.macos_build, FCP_STAGEB_BUILD_TYPE, FCP_STAGEB_NATIVE != 0,
                                 utc_now()};
    };
    h.config = write_config;
    h.flush = [&](const stageb::run_data &d) {
        files["ledger.tsv"].rows(d.ledger);
        files["cells.tsv"].rows(d.cells);
        files["power.tsv"].rows(d.power);
        files["tries.tsv"].rows(d.tries);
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
    h.sentinel = [&] {
        session_blobs = std::make_unique<blob_dir>();
        const std::vector<std::uint8_t> blob = planner::plan_blob(aa::kSentinelN, false, false);
        return plan_file_factory(session_blobs->write("sentinel.blob", blob), blob.size());
    };
    h.group_begin = [&](int) { group_blobs = std::make_unique<blob_dir>(); };
    h.group_end = [&](int) { group_blobs.reset(); };
    // In steps of a second, so that a stop does not wait for the window's end: the signal may reach
    // another thread than the one asleep.
    h.sleep = [](double s) {
        const auto end = std::chrono::steady_clock::now() + std::chrono::duration<double>(s);
        while (!asked_to_stop) {
            const std::chrono::duration<double> left = end - std::chrono::steady_clock::now();
            if (left.count() <= 0) {
                return;
            }
            std::this_thread::sleep_for(std::min(left, std::chrono::duration<double>(1)));
        }
    };
    h.stop_asked = [] { return asked_to_stop.load(); };
    h.make_factory = [&](const stageb::plan_spec &p) -> factory {
        if (stageb::is_vdsp(p)) {
            return vdsp::vdsp_factory(p.n, stageb::vdsp_entry_of(p));
        }
#if FCP_STAGEB_BOUNDS
        if (stageb::is_bounds(p)) {
            const stageb::bounds_line b = stageb::bounds_line_of(p);
            return bounds::work_factory(std::make_shared<const std::vector<std::uint8_t>>(
                                            format::serialize(stageb::plan_of(b.plan))),
                                        b.what);
        }
#endif
        // The plan goes away here, and its bytes once written: the batches read the file.
        const std::vector<std::uint8_t> blob = format::serialize(stageb::plan_of(p));
        return plan_file_factory(group_blobs->write(p.id + ".blob", blob), blob.size());
    };

    stageb::run_data d;
    const length_table &t = length_table::builtin();
    const std::vector<stageb::plan_spec> plans = o.smoke ? stageb::smoke_plans(list) : list;
    int session = 0;
    try {
        session = stageb::run_stageb(t, o, plans, home, t_start, h, d, before);
    } catch (const std::exception &ex) {
        // The sentinel's blob, written before the preflight's batches: nothing was timed.
        std::fprintf(stderr, "fcp_stageb: %s\n", ex.what());
        session = 3;
    }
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
    write_config(stageb::config_tail(d, utc_now(), ticks_to_ns(now_ticks() - t_start) / 1e9, exit));
    files["config.tsv"].close();
    exit = clockdiag::final_exit(exit, !check_file(files["config.tsv"]));
    if (exit == 3 && session == 0) {
        std::fprintf(stderr, "fcp_stageb: exit 3: the session ran, but its output is incomplete\n");
    }
    return exit;
}

} // namespace

int main(int argc, char **argv)
{
    const load_reading load_at_start = read_load(); // before the list's plans are checked
    stageb::options o;
    o.release_native = std::strcmp(FCP_STAGEB_BUILD_TYPE, "Release") == 0 && FCP_STAGEB_NATIVE;
    if (stageb::parse_args(std::vector<std::string>(argv + 1, argv + argc), o) !=
        stageb::command::run) {
        std::fprintf(stderr, "usage: fcp_stageb --plans FILE --out DIR [--run K] [--max-load15 X] "
                             "[--continue DIR]...\n"
                             "       fcp_stageb --smoke --plans FILE --out DIR\n");
        return 2;
    }
    std::vector<stageb::plan_spec> list;
    std::vector<stageb::earlier_part> before;
    try {
        std::ifstream in(o.plans);
        if (!in) {
            std::fprintf(stderr, "fcp_stageb: cannot read %s\n", o.plans.c_str());
            return 2;
        }
        list = stageb::read_plans(in);
        before = read_parts(o.continues);
    } catch (const std::exception &ex) {
        std::fprintf(stderr, "fcp_stageb: %s\n", ex.what());
        return 2;
    }
    std::printf("fcp_stageb: Stage B (docs/stage-b.md), no pass or fail\n");
    std::fflush(stdout);
    return run_session(o, list, before, load_at_start);
}
