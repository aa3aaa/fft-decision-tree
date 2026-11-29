// fcp_clockdiag2: clock-diag-2 (docs/clock-diag-2.md, bench/clockdiag2.hpp). One unscored pass of
// fcp_aa's own procedure on its 69 train lengths, in the A/A's order, under a stated battery
// condition. It is not an A/A attempt and computes no T, a or A/A statistic.
//
//     fcp_clockdiag2 --battery charging|idle --out DIR [--max-load15 X]
//     fcp_clockdiag2 --smoke --out DIR [--battery any|charging|idle]  (never under results/)
//     fcp_clockdiag2 --state                 (the battery now; times nothing, takes no lock)
//     fcp_clockdiag2 --read CHARGING IDLE1 IDLE2   (the reading; "-" for a pass that is missing)
//
// A pass runs the preflight itself and holds the bench lock until it exits. It creates its files
// only once the battery gate holds, opens each "wx" in an existing directory, and never
// overwrites one. Exit codes are docs/clock-diag-2.md's: 0 done; 1 a sentinel batch flagged in
// the preflight; 2 a usage, length, build or --out refusal (or, for --read, an input that does
// not parse or the same directory as idle-1 and idle-2); 3 the pass ran but a write failed (for
// --state and --read: stdout could not be written); 4 the battery gate not met; 5 the reference
// guard failed in a full pass; 6 the preflight or QoS failed; 7 the battery unreadable; 8 the
// output directory missing, an output file there, or one that could not be created (nothing is
// left behind).
#include "aa_config.hpp"
#include "clockdiag.hpp"
#include "clockdiag2.hpp"
#include "clockdiag_sys.hpp"
#include "fcp/planner.hpp"
#include "harness.hpp"
#include "lengths.hpp"
#include "plan_instance.hpp"
#include "sysprobe.hpp"

#include <sys/stat.h>

#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#ifndef FCP_CLOCKDIAG2_BUILD_TYPE
#define FCP_CLOCKDIAG2_BUILD_TYPE "unknown"
#endif
#ifndef FCP_CLOCKDIAG2_NATIVE
#define FCP_CLOCKDIAG2_NATIVE 0
#endif

namespace {

using namespace fcp;
using namespace fcp::bench;
using namespace fcp::bench::clockdiag2;
using clockdiag::fmt;
using clockdiag::tsv_file;

void usage(const char *argv0)
{
    std::fprintf(stderr,
                 "usage: %s --battery charging|idle --out DIR [--max-load15 X]\n"
                 "       %s --smoke --out DIR [--battery any|charging|idle]\n"
                 "       %s --state\n"
                 "       %s --read CHARGING_DIR IDLE1_DIR IDLE2_DIR   (- for a missing pass)\n",
                 argv0, argv0, argv0, argv0);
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

const char *kFiles[] = {"config.tsv", "ledger.tsv",  "rounds.tsv",
                        "power.tsv",  "lengths.tsv", "pass.tsv"};

std::string real_path(const std::string &p)
{
    char buf[PATH_MAX];
    return realpath(p.c_str(), buf) != nullptr ? std::string(buf) : std::string();
}

// pass.tsv of one directory; false, with why, if it is missing or does not parse.
bool read_pass(const std::string &dir, pass_summary &out, std::string &why)
{
    std::ifstream in(dir + "/pass.tsv");
    std::string header, line, extra;
    if (!in || !std::getline(in, header) || !std::getline(in, line)) {
        why = dir + "/pass.tsv is missing or has no data line";
        return false;
    }
    if (std::getline(in, extra) && !extra.empty()) {
        why = dir + "/pass.tsv has more than one data line";
        return false;
    }
    if (!pass_summary::parse(header, line, out)) {
        why = dir + "/pass.tsv does not parse";
        return false;
    }
    return true;
}

} // namespace

int main(int argc, char **argv)
{
    const std::uint64_t t_process_start = now_ticks();
    std::string out_dir, mode_s;
    std::vector<std::string> read_dirs;
    bool smoke = false, state = false;
    preflight_options popt;
    const char *home_env = std::getenv("HOME");
    const std::string home = home_env != nullptr ? home_env : "";
    popt.lock_path = (home.empty() ? std::string("/tmp") : home) + "/.fcp-bench.lock";
    for (int i = 1; i < argc; ++i) {
        const bool more = i + 1 < argc;
        if (std::strcmp(argv[i], "--out") == 0 && more) {
            out_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--battery") == 0 && more) {
            mode_s = argv[++i];
        } else if (std::strcmp(argv[i], "--max-load15") == 0 && more) {
            char *end = nullptr;
            popt.max_load15 = std::strtod(argv[++i], &end);
            if (end == argv[i] || *end != '\0') {
                usage(argv[0]);
                return 2;
            }
        } else if (std::strcmp(argv[i], "--smoke") == 0) {
            smoke = true;
        } else if (std::strcmp(argv[i], "--state") == 0 && argc == 2) {
            state = true;
        } else if (std::strcmp(argv[i], "--read") == 0 && argc == 5 && i == 1) {
            read_dirs = {argv[2], argv[3], argv[4]};
            i = argc;
        } else {
            usage(argv[0]);
            return 2;
        }
    }

    if (state) {
        const power_sample p = clockdiag::sys::read_power();
        double la[3] = {kNaN, kNaN, kNaN};
        (void)getloadavg(la, 3);
        std::printf("%s ia_ma %s external %s charging %s fully_charged %s capacity %s "
                    "charging_current %s not_charging_reason %s inhibit %s update_time %s "
                    "adapter_w %s system_power_in %s battery_power %s temp_c %s load15 %s\n",
                    battery_state(p).c_str(), fmt(p.instant_amperage_ma, 0).c_str(),
                    fmt(p.external_connected, 0).c_str(), fmt(p.is_charging, 0).c_str(),
                    fmt(p.fully_charged, 0).c_str(), fmt(p.current_capacity, 0).c_str(),
                    fmt(p.charging_current, 0).c_str(), fmt(p.not_charging_reason, 0).c_str(),
                    fmt(p.charger_inhibit_reason, 0).c_str(), fmt(p.update_time, 0).c_str(),
                    fmt(p.adapter_watts_ips, 0).c_str(), fmt(p.system_power_in, 0).c_str(),
                    fmt(p.battery_power, 0).c_str(), fmt(p.battery_temp_c, 2).c_str(),
                    fmt(la[2], 2).c_str());
        return std::fflush(stdout) == 0 ? 0 : 3;
    }
    if (!read_dirs.empty()) {
        pass_summary s[3];
        const pass_summary *ptr[3] = {nullptr, nullptr, nullptr};
        for (int k = 0; k < 3; ++k) {
            if (read_dirs[static_cast<std::size_t>(k)] == "-") {
                continue;
            }
            std::string why;
            if (!read_pass(read_dirs[static_cast<std::size_t>(k)], s[k], why)) {
                std::fprintf(stderr, "fcp_clockdiag2: %s\n", why.c_str());
                return 2;
            }
            ptr[k] = &s[k];
        }
        // The same directory, directly or through a link. Equal summaries are not enough: every
        // pass that stopped at the sentinel preflight has the same one.
        if (ptr[1] != nullptr && ptr[2] != nullptr &&
            real_path(read_dirs[1]) == real_path(read_dirs[2])) {
            std::fprintf(stderr, "fcp_clockdiag2: IDLE1 and IDLE2 are the same directory; the "
                                 "null control needs two passes\n");
            return 2;
        }
        for (const std::string &l : read_passes(ptr[0], ptr[1], ptr[2]).lines) {
            std::printf("%s\n", l.c_str());
        }
        return std::fflush(stdout) == 0 ? 0 : 3;
    }

    battery_mode mode = battery_mode::any;
    if (mode_s.empty() && smoke) {
        mode_s = "any";
    }
    if (out_dir.empty() || !parse_mode(mode_s, smoke, mode)) {
        usage(argv[0]);
        return 2;
    }
    const bool release_native =
        std::strcmp(FCP_CLOCKDIAG2_BUILD_TYPE, "Release") == 0 && FCP_CLOCKDIAG2_NATIVE != 0;
    const pass_config pc = make_config(smoke, mode, release_native);
    std::printf("fcp_clockdiag2: clock-diag-2, not an A/A attempt, not scored; %s, battery %s, "
                "seed 0x%016llx, %zu lengths, lengths table %s, build %s native %d\n",
                smoke ? "smoke" : "full", name(mode), static_cast<unsigned long long>(pc.seed),
                pc.lengths.size(), std::string(builtin_lengths_sha256()).c_str(),
                FCP_CLOCKDIAG2_BUILD_TYPE, FCP_CLOCKDIAG2_NATIVE != 0 ? 1 : 0);
    std::fflush(stdout);

    auto path = [&](const char *f) { return out_dir + "/" + f; };
    std::map<std::string, tsv_file> files;
    std::map<std::string, bool> reported;
    auto check_file = [&](tsv_file &f) {
        if (!f.ok() && !reported[f.name()]) {
            reported[f.name()] = true;
            std::fprintf(stderr,
                         "fcp_clockdiag2: writing %s failed: %s; the output is incomplete\n",
                         clockdiag::redact_home(path(f.name().c_str()), home).c_str(),
                         std::strerror(f.error()));
        }
    };
    const clockdiag::sys::cluster_map_result cm = clockdiag::sys::cpu_cluster_map();

    pass_hooks h;
    h.smooth7 = [](std::uint64_t n) { return planner::is_smooth7(n); };
    h.files_absent = [&](std::string &why) {
        struct stat st{};
        if (stat(out_dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
            why = out_dir + " is not an existing directory (the tool never creates one)";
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
    h.preflight = [&] { return preflight(popt); };
    h.qos = [] { return set_interactive_qos(); };
    h.power = [] { return clockdiag::sys::read_power(); };
    h.thermal = [] { return clockdiag::sys::read_thermal_level(); };
    h.threads = [] { return clockdiag::sys::read_thread_count(); };
    h.create_files = [&](std::string &why) {
        std::vector<std::string> created;
        for (const char *f : kFiles) {
            errno = 0;
            std::FILE *fp = std::fopen(path(f).c_str(), "wx");
            if (fp == nullptr) {
                why = "cannot create " + path(f) + ": " + std::strerror(errno);
                // Nothing was written to them: remove the files this call created, so that
                // exit 8 leaves the directory as it found it.
                for (auto &kv : files) {
                    kv.second.close();
                }
                files.clear();
                for (const std::string &c : created) {
                    if (std::remove(path(c.c_str()).c_str()) != 0) {
                        why += "; could not remove the empty " + c;
                    }
                }
                return false;
            }
            created.emplace_back(f);
            files.emplace(f, tsv_file(fp, f));
        }
        files["ledger.tsv"].line(ledger_header());
        files["rounds.tsv"].line(round_row::header());
        files["power.tsv"].line(power_row::header());
        files["lengths.tsv"].line(length_row::header());
        files["pass.tsv"].line(pass_summary::header());
        return true;
    };
    h.config = [&](const std::vector<std::pair<std::string, std::string>> &kvs) {
        tsv_file &cf = files["config.tsv"];
        cf.line("key\tvalue");
        for (const auto &kv : kvs) {
            cf.line(kv.first + "\t" + kv.second);
        }
        const clockdiag::sys::sys_info si = clockdiag::sys::sysinfo();
        const clockdiag::sys::reader_check rc = clockdiag::sys::check_cpu_reader();
        cf.line("macos_version\t" + si.macos_version);
        cf.line("macos_build\t" + si.macos_build);
        cf.line("hw_model\t" + si.hw_model);
        cf.line("cpu_brand\t" + si.cpu_brand);
        cf.line("p_cores\t" + std::to_string(si.p_cores));
        cf.line("e_cores\t" + std::to_string(si.e_cores));
        cf.line("cpu_cluster_map\t" + (cm.map.empty() ? std::string("NA") : cm.map));
        cf.line("cpu_cluster_map_source\t" + cm.source);
        cf.line("percpu_reader_check\t" + rc.detail);
        cf.line(std::string("build_type\t") + FCP_CLOCKDIAG2_BUILD_TYPE);
        cf.line(std::string("native\t") + (FCP_CLOCKDIAG2_NATIVE != 0 ? "1" : "0"));
        cf.line("qos\tuser-interactive");
        cf.line("started_utc\t" + utc_now());
        cf.flush();
        check_file(cf);
    };
    h.flush = [&](const pass_data &d) {
        files["ledger.tsv"].rows(d.ledger);
        files["rounds.tsv"].rows(d.rounds);
        files["power.tsv"].rows(d.power);
        files["lengths.tsv"].rows(d.lengths);
        for (auto &kv : files) {
            check_file(kv.second);
        }
    };
    h.say = [](const std::string &s) {
        std::printf("%s\n", s.c_str());
        std::fflush(stdout);
    };
    h.cpu_sample = [] { return clockdiag::sys::read_cpu_sample(); };
    h.to_ns = [](std::uint64_t t) { return ticks_to_ns(t); };
    h.blob_for = [](std::uint64_t n) {
        return std::make_shared<const std::vector<std::uint8_t>>(
            planner::plan_blob(n, false, false));
    };
    h.make_factory = [](const blob_ptr &blob) { return plan_factory(blob); };
    h.cluster_map = cm.map;

    pass_data d;
    const pass_result res = run_pass(length_table::builtin(), pc, out_dir, home, popt.max_load15,
                                     t_process_start, h, d);
    if (files.empty()) {
        return res.exit; // refused before the files were created: nothing to close
    }
    tsv_file &cf = files["config.tsv"];
    cf.line("sentinel_m\t" + std::to_string(d.sp.ref.sentinel_m));
    cf.line("sentinel_ns\t" + fmt(d.sp.ref.sentinel_ns, 3));
    cf.line("reference_frequency_hz\t" + fmt(d.sp.ref.frequency_hz, 0));
    cf.line(std::string("reference_guard\t") + (d.ref_ok ? "ok" : "FAIL"));
    for (const std::string &p : d.problems) {
        cf.line("problem\t" + p);
    }
    cf.line("ended_utc\t" + utc_now());
    cf.line("wall_s\t" + fmt(ticks_to_ns(now_ticks() - t_process_start) / 1e9, 3));
    // pass.tsv, the file --read reads, is written last: after stdout and every other file have
    // been flushed, checked and closed. A pass whose output is incomplete says exit 3 there.
    pass_summary s = res.summary;
    std::printf("%s\n", describe_pass(std::string("pass ") + name(s.mode), &s).c_str());
    bool write_failed = std::fflush(stdout) != 0 || std::ferror(stdout) != 0;
    for (auto &kv : files) {
        if (kv.first != "pass.tsv") {
            kv.second.flush();
            check_file(kv.second);
            write_failed = write_failed || !kv.second.ok();
        }
    }
    int exit_code = clockdiag::final_exit(s.exit, write_failed);
    // The data files are closed first, then config.tsv gets the exit as it then stands and is
    // closed, then pass.tsv is written. Only config.tsv's own close or pass.tsv can fail after
    // config.tsv's exit line; pass.tsv and the process's exit are the record when they differ.
    for (auto &kv : files) {
        if (kv.first != "pass.tsv" && kv.first != "config.tsv") {
            kv.second.close();
            check_file(kv.second);
            if (!kv.second.ok()) {
                exit_code = clockdiag::final_exit(exit_code, true);
            }
        }
    }
    cf.line("exit\t" + std::to_string(exit_code));
    cf.close();
    check_file(cf);
    if (!cf.ok()) {
        exit_code = clockdiag::final_exit(exit_code, true);
    }
    if (exit_code != 0 && s.exit == 0) {
        s.exit = exit_code;
        s.valid = false;
        s.why_invalid = "exit " + std::to_string(exit_code);
        std::printf("pass %s: exit %d: an output write failed after the summary above; pass.tsv "
                    "records it\n",
                    name(s.mode), exit_code);
        std::fflush(stdout);
    }
    tsv_file &pf = files["pass.tsv"];
    pf.line(s.format());
    pf.close();
    check_file(pf);
    if (!pf.ok()) {
        exit_code = clockdiag::final_exit(exit_code, true);
    }
    if (exit_code == 3) {
        std::fprintf(stderr,
                     "fcp_clockdiag2: exit 3: the pass ran, but its output is incomplete\n");
    }
    return exit_code;
}
