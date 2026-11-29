// fcp_clockdiag: one unscored diagnostic session on train lengths that measures the P-core clock
// around a pause (bench/clockdiag.hpp). It answers, with numbers: what the clock and the cycles
// per call do after a spin or a sleep of a given length, as a function of time since the pause
// (Q1, Q2, Q3); how a procedure with a pause before every batch fares, judged against a reference
// taken by the same procedure (Q4); the power and load context (Q5); and what each pause would
// cost a full A/A (Q6). It is not an A/A, not a slot and has no pass/fail.
//
// It times the nine compiled-in lengths only, each split train in the pre-registered table, and
// refuses to start, before any timing, if any is not. It runs the preflight itself, holds the
// bench lock until it exits, and never overwrites a file: every output is opened "wx" in an
// existing directory. Every write to the output files is checked.
//
//     fcp_clockdiag --out DIR [--seed S] [--max-load15 X]
//     fcp_clockdiag --smoke --out DIR      (about 10 s; never under results/)
//     fcp_clockdiag --dry-run [--smoke]    (the schedule and the estimate; times nothing)
//
// Exit codes: 0 completed (a guard stop included); 1 a preflight or lock refusal, an output file
// that exists or cannot be created, a QoS failure, or an opening reference that failed before
// any data; 2 a usage error, a refused --out or a length refusal; 3 the session ran but a write
// to an output file or stdout failed, so the output is incomplete.
#include "clockdiag.hpp"
#include "clockdiag_sys.hpp"
#include "fcp/planner.hpp"
#include "harness.hpp"
#include "lengths.hpp"
#include "plan_instance.hpp"
#include "sysprobe.hpp"

#include <sys/stat.h>

#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#ifndef FCP_CLOCKDIAG_BUILD_TYPE
#define FCP_CLOCKDIAG_BUILD_TYPE "unknown"
#endif
#ifndef FCP_CLOCKDIAG_NATIVE
#define FCP_CLOCKDIAG_NATIVE 0
#endif

namespace {

using namespace fcp;
using namespace fcp::bench;
using namespace fcp::bench::clockdiag;

void usage(const char *argv0)
{
    std::fprintf(stderr,
                 "usage: %s --out DIR [--seed S] [--max-load15 X] [--smoke]\n"
                 "       %s --dry-run [--smoke] [--seed S]\n",
                 argv0, argv0);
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

const char *kFiles[] = {"config.tsv",   "context.tsv", "refs.tsv", "trials.tsv", "trace.tsv",
                        "subunits.tsv", "rounds.tsv",  "proc.tsv", "summary.tsv"};

void kv(tsv_file &f, const std::string &k, const std::string &v)
{
    f.line(k + "\t" + v);
}

// The directory with links and '..' resolved; empty if it cannot be.
std::string real_path(const std::string &p)
{
    char buf[PATH_MAX];
    return realpath(p.c_str(), buf) != nullptr ? std::string(buf) : std::string();
}

} // namespace

int main(int argc, char **argv)
{
    const std::uint64_t t_process_start = now_ticks();
    std::string out_dir;
    bool smoke = false, dry_run = false;
    std::uint64_t seed = kDefaultSeed;
    preflight_options popt;
    const char *home_env = std::getenv("HOME");
    const std::string home = home_env != nullptr ? home_env : "";
    popt.lock_path = (home.empty() ? std::string("/tmp") : home) + "/.fcp-bench.lock";
    for (int i = 1; i < argc; ++i) {
        const bool more = i + 1 < argc;
        if (std::strcmp(argv[i], "--out") == 0 && more) {
            out_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--seed") == 0 && more) {
            char *end = nullptr;
            seed = std::strtoull(argv[++i], &end, 0);
            if (end == argv[i] || *end != '\0') {
                usage(argv[0]);
                return 2;
            }
        } else if (std::strcmp(argv[i], "--max-load15") == 0 && more) {
            char *end = nullptr;
            popt.max_load15 = std::strtod(argv[++i], &end);
            if (end == argv[i] || *end != '\0') {
                usage(argv[0]);
                return 2;
            }
        } else if (std::strcmp(argv[i], "--smoke") == 0) {
            smoke = true;
        } else if (std::strcmp(argv[i], "--dry-run") == 0) {
            dry_run = true;
        } else {
            usage(argv[0]);
            return 2;
        }
    }
    if (!dry_run && out_dir.empty()) {
        usage(argv[0]);
        return 2;
    }
    config cfg = smoke ? smoke_config() : default_config();
    cfg.seed = seed;

    // Before anything else: every length this configuration times must be split train.
    const length_table &table = length_table::builtin();
    const train_check tc = startup_check(table, cfg);
    if (!tc.ok) {
        std::fprintf(stderr, "fcp_clockdiag: refusing to start: %s\n", tc.why.c_str());
        return 2;
    }
    for (std::uint64_t n : tc.lengths) {
        if (!planner::is_smooth7(n)) {
            std::fprintf(stderr, "fcp_clockdiag: refusing %" PRIu64 ": not 7-smooth\n", n);
            return 2;
        }
    }
    const schedule sched = build_schedule(cfg);
    const estimate est = estimate_seconds(cfg, sched);
    const std::string start =
        start_line(cfg, tc.lengths, std::string(builtin_lengths_sha256()), est);

    if (dry_run) {
        std::printf("%s\n", start.c_str());
        std::printf("dry run: nothing timed, no preflight, no lock\n");
        std::map<std::string, int> counts;
        auto count = [&](const char *phase, const unit &u) {
            std::string k = std::string(phase) + " ";
            switch (u.type) {
            case unit_type::trace:
                k += std::string("trace ") + name(u.kind) + " " + fmt(u.ms, 0) + " ms n " +
                     std::to_string(u.n);
                break;
            case unit_type::subunit:
                k += "subunit " + cfg.conds[static_cast<std::size_t>(u.cond)].id + " n " +
                     std::to_string(u.n);
                break;
            case unit_type::proc_ref:
                k += "ref " + cfg.conds[static_cast<std::size_t>(u.cond)].id;
                break;
            }
            ++counts[k];
        };
        for (const unit &u : sched.refs_open) {
            count("R1", u);
        }
        for (const unit &u : sched.phase1) {
            count("P1", u);
        }
        for (const unit &u : sched.refs_close) {
            count("R2", u);
        }
        for (const unit &u : sched.phase2) {
            count("P2", u);
        }
        for (const auto &c : counts) {
            std::printf("  %-48s %d\n", c.first.c_str(), c.second);
        }
        std::printf("units: R1 %zu, phase 1 %zu, R2 %zu, phase 2 %zu\n", sched.refs_open.size(),
                    sched.phase1.size(), sched.refs_close.size(), sched.phase2.size());
        for (const auto &b : est.breakdown) {
            std::printf("estimate %-18s %8.1f s\n", b.first.c_str(), b.second);
        }
        std::printf("estimate total %.1f s (%.1f min); the guard stops scheduling at %.0f s\n",
                    est.total_s, est.total_s / 60, cfg.guard_s);
        std::printf("estimate worst case %.1f s (%.1f min): every band-3 plan and twin batch "
                    "re-run %d times in every condition\n",
                    est.worst_s, est.worst_s / 60, cfg.session.max_reruns);
        return 0;
    }

    auto path = [&](const char *f) { return out_dir + "/" + f; };
    startup_hooks sh;
    sh.files_absent = [&](std::string &why) {
        struct stat st{};
        if (stat(out_dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) {
            why = out_dir + " is not an existing directory (the tool never creates one)";
            return false;
        }
        for (const char *f : kFiles) {
            if (stat(path(f).c_str(), &st) == 0) {
                why = path(f) + " exists";
                return false;
            }
        }
        return true;
    };
    sh.resolve = real_path;
    sh.preflight = [&] { return preflight(popt); };
    sh.qos = [] { return set_interactive_qos(); };
    sh.say = [](const std::string &s) {
        std::printf("%s\n", s.c_str());
        std::fflush(stdout);
    };
    std::printf("%s\n", redact_home(start, home).c_str());
    const startup_result st = startup(table, cfg, out_dir, home, sh);
    if (st.exit != 0) {
        return st.exit;
    }

    std::map<std::string, tsv_file> files;
    std::string created;
    for (const char *f : kFiles) {
        errno = 0;
        std::FILE *fp = std::fopen(path(f).c_str(), "wx");
        if (fp == nullptr) {
            const int err = errno;
            std::fprintf(stderr, "fcp_clockdiag: cannot create %s: %s; nothing timed%s%s%s\n",
                         redact_home(path(f), home).c_str(), std::strerror(err),
                         created.empty() ? "" : "; already created, empty: ", created.c_str(),
                         created.empty() ? ""
                                         : " (remove them before a re-run, which refuses "
                                           "existing files)");
            for (auto &kvp : files) {
                kvp.second.close();
            }
            return 1;
        }
        created += (created.empty() ? "" : ", ") + std::string(f);
        files.emplace(f, tsv_file(fp, f));
    }
    // Each file's first failure is reported once, as it happens; the run goes on and exits 3.
    std::map<std::string, bool> reported;
    auto check = [&](tsv_file &f) {
        if (!f.ok() && !reported[f.name()]) {
            reported[f.name()] = true;
            std::fprintf(stderr, "fcp_clockdiag: writing %s failed: %s; the output is incomplete\n",
                         redact_home(path(f.name().c_str()), home).c_str(),
                         std::strerror(f.error()));
        }
    };
    files["context.tsv"].line(context_row::header());
    files["refs.tsv"].line(ref_row::header());
    files["trials.tsv"].line(trial_row::header());
    files["trace.tsv"].line(trace_row::header());
    files["subunits.tsv"].line(subunit_row::header());
    files["rounds.tsv"].line(round_row::header());
    files["proc.tsv"].line(proc_row::header());
    files["summary.tsv"].line(summary_row::header());

    const sys::sys_info si = sys::sysinfo();
    const sys::cluster_map_result cm = sys::cpu_cluster_map();
    const sys::reader_check rc = sys::check_cpu_reader();
    tsv_file &cf = files["config.tsv"];
    cf.line("key\tvalue");
    for (const auto &line : config_lines(cfg, sched, est)) {
        kv(cf, line.first, line.second);
    }
    kv(cf, "macos_version", si.macos_version);
    kv(cf, "macos_build", si.macos_build);
    kv(cf, "hw_model", si.hw_model);
    kv(cf, "cpu_brand", si.cpu_brand);
    kv(cf, "p_cores", std::to_string(si.p_cores));
    kv(cf, "e_cores", std::to_string(si.e_cores));
    kv(cf, "cpu_cluster_map", cm.map.empty() ? "NA" : cm.map);
    kv(cf, "cpu_cluster_map_source", cm.source);
    kv(cf, "percpu_reader_check", rc.detail);
    kv(cf, "build_type", FCP_CLOCKDIAG_BUILD_TYPE);
    kv(cf, "native", FCP_CLOCKDIAG_NATIVE ? "1" : "0");
    kv(cf, "qos", "user-interactive");
    kv(cf, "max_load15", fmt(popt.max_load15));
    for (const auto &c : st.checks) {
        kv(cf, "preflight." + c.name, redact_home((c.ok ? "ok " : "FAIL ") + c.detail, home));
    }
    kv(cf, "started_utc", utc_now());
    for (auto &kvp : files) {
        kvp.second.flush();
        check(kvp.second);
    }
    std::printf("cpu cluster map %s (%s); per-CPU reader %s\n", cm.map.c_str(), cm.source.c_str(),
                rc.detail.c_str());

    // The plans, for the approved lengths only.
    const registry reg(st.tc, [](std::uint64_t n) {
        return plan_factory(
            std::make_shared<const std::vector<std::uint8_t>>(planner::plan_blob(n, false, false)));
    });

    env e;
    e.time = [](const instance &inst, std::uint64_t m) { return time_batch(inst, m); };
    e.spin = [](double s) { warm_up(s); };
    e.sleep = [](double s) { std::this_thread::sleep_for(std::chrono::duration<double>(s)); };
    e.now = [] { return now_ticks(); };
    e.to_ns = [](std::uint64_t t) { return ticks_to_ns(t); };
    e.cpu = [] { return sys::read_cpu_sample(); };
    e.energy = [] { return sys::read_energy(); };
    e.cluster_map = cm.map;

    sys::context_sampler sampler(cm.map);
    session_hooks hk;
    // The std reference as clock-diag-1 took it: one warm-up, then fcp_aa's preflight with no
    // spin per batch or per probe (std_ref_session; deviation 4 added both to fcp_aa).
    hk.std_ref = [&](candidate &s, ref::SplitMix64 &rng, int count, double warm_s) {
        warm_up(warm_s);
        return run_sentinel_preflight(s, rng, std_ref_session(cfg), count);
    };
    hk.context = [&](context_row &r) { sampler.fill(r); };
    hk.flush = [&](const session_data &d) {
        files["context.tsv"].rows(d.context);
        files["refs.tsv"].rows(d.refs);
        files["trials.tsv"].rows(d.trials);
        files["trace.tsv"].rows(d.trace);
        files["subunits.tsv"].rows(d.subunits);
        files["rounds.tsv"].rows(d.rounds);
        files["proc.tsv"].rows(d.proc);
        for (auto &kvp : files) {
            check(kvp.second);
        }
    };
    hk.say = sh.say;

    session_data d;
    const session_result res = run_session(e, cfg, sched, reg, hk, t_process_start, d);
    hk.flush(d);
    if (res.exit == 0) {
        const std::vector<summary_row> rows = summarise(cfg, d);
        files["summary.tsv"].rows(rows);
        for (const auto &line : digest(cfg, d, rows)) {
            std::printf("%s\n", line.c_str());
        }
    }
    for (const auto &p : d.probes) {
        kv(cf, "probe",
           "n=" + std::to_string(p.n) + " try=" + std::to_string(p.t) +
               " m=" + std::to_string(p.m) + " ticks=" + std::to_string(p.ticks) +
               " frequency_hz=" + fmt(p.frequency_hz, 0) + " offp=" + (p.offp ? "1" : "0") +
               " ratio_fref=" + fmt(p.ratio_fref, 6) + " expected_m=" + p.expected_m +
               " match=" + (p.match ? "1" : "0"));
    }
    for (const auto &r : d.ref_summaries) {
        kv(cf, "ref",
           "id=" + r.id + " phase=" + r.phase + " ok=" + (r.ok ? "1" : "0") +
               " frequency_hz=" + fmt(r.frequency_hz, 0) + " sentinel_ns=" + fmt(r.sentinel_ns, 3) +
               " m=" + std::to_string(r.m) + " cycles_per_call=" + fmt(r.cycles_per_call, 2) +
               " accepted=" + std::to_string(r.accepted) + " tries=" + std::to_string(r.tries));
    }
    kv(cf, "ended_utc", utc_now());
    kv(cf, "wall_s", fmt(ticks_to_ns(now_ticks() - t_process_start) / 1e9, 3));
    kv(cf, "stopped_early", res.stopped_early ? "1" : "0");
    kv(cf, "censored_subunits", std::to_string(d.censored_subunits));
    kv(cf, "failed_resets", std::to_string(d.failed_resets));
    // Everything else is flushed before the exit line is written, so that line can say whether
    // the output is whole.
    bool write_failed = std::fflush(stdout) != 0 || std::ferror(stdout) != 0;
    if (write_failed) {
        std::fprintf(stderr, "fcp_clockdiag: writing stdout failed; the digest is incomplete\n");
    }
    for (auto &kvp : files) {
        if (kvp.first != "config.tsv") {
            kvp.second.flush();
        }
        check(kvp.second);
        write_failed = write_failed || !kvp.second.ok();
    }
    int exit_code = final_exit(res.exit, write_failed);
    kv(cf, "exit", std::to_string(exit_code));
    for (auto &kvp : files) {
        kvp.second.close();
        check(kvp.second);
        if (!kvp.second.ok()) {
            exit_code = final_exit(exit_code, true);
        }
    }
    if (exit_code == 3) {
        std::fprintf(stderr, "fcp_clockdiag: exit 3: the session ran, but its output is "
                             "incomplete (see the write errors above)\n");
    }
    return exit_code;
}
