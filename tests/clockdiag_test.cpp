// fcp_clockdiag's logic and runners (bench/clockdiag.hpp), driven by fakes only: no transform is
// timed and no clock is read here. The length refusals use synthetic parsed tables, so no test
// length is looked up; the builtin table is asked about the compiled-in train lengths only.
#include "clockdiag.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::bench::clockdiag {
namespace {

// The flag 2 and flag 6 values fcp_clockdiag's sessions ran under (deviation 4): 2% and 6%. The
// harness default became 10% for both after Stage B's run 1 (docs/stage-b.md section 8); these
// tests check the diagnostic's logic at the values it was written for.
session_config as_run_session()
{
    session_config s;
    s.th.frequency_tol = 0.02;
    s.th.sentinel_tol = 0.06;
    return s;
}

config as_run_config()
{
    config c = default_config();
    c.session.th = as_run_session().th;
    return c;
}

// ---- A fake environment: a virtual clock in ns (1 tick = 1 ns) ---------------------------------

struct fake_inst;

struct fake {
    std::uint64_t t = 1000000000; // ns
    std::vector<std::string> log;
    bool logging = false;
    double f_hi = 4.4e9;
    double f_lo = 4.4e9 * kLowLevelRatio;
    double high_work_ns = 5e6;      // after a spin or sleep, high for this much work
    double work_since_pause = 1e12; // starts low
    int time_calls = 0;
    int spins = 0, sleeps = 0, energy_calls = 0, cpu_calls = 0;
    int makes = 0, releases = 0; // counted whether or not logging is on
    // Optional per-batch edits; called with the instance's id ("" for a pause instance).
    std::function<void(batch &, const std::string &, int)> tweak;
    // Optional host-load rate (cores busy) for the interval ending at cpu call k.
    std::function<double(int)> busy_rate;
    double busy = 0;
    std::uint64_t last_cpu_t = 0;
    std::vector<std::unique_ptr<fake_inst>> insts;

    void note(const std::string &s)
    {
        if (logging) {
            log.push_back(s);
        }
    }
    double freq() const
    {
        return work_since_pause < high_work_ns ? f_hi : f_lo;
    }
};

struct fake_inst {
    fake *f = nullptr;
    std::string id;
    double call_ns = 1000;
};

void fake_run(void *ctx)
{
    auto *c = static_cast<fake_inst *>(ctx);
    c->f->t += static_cast<std::uint64_t>(c->call_ns);
    c->f->work_since_pause += c->call_ns;
    c->f->note("run");
}

// A factory that draws two offsets, as plan_factory draws them, and logs make and release.
factory fake_factory(fake &f, const std::string &id, double call_ns)
{
    return [&f, id, call_ns](ref::SplitMix64 &rng) {
        rng.below(32);
        rng.below(32);
        f.note("make");
        ++f.makes;
        f.insts.push_back(std::make_unique<fake_inst>(fake_inst{&f, id, call_ns}));
        instance inst;
        inst.run = fake_run;
        inst.ctx = f.insts.back().get();
        fake *fp = &f;
        inst.release = [fp] {
            fp->note("release");
            ++fp->releases;
        };
        return inst;
    };
}

env make_env(fake &f)
{
    env e;
    e.time = [&f](const instance &inst, std::uint64_t m) {
        f.note("time:" + std::to_string(m));
        const std::uint64_t t0 = f.t;
        for (std::uint64_t i = 0; i < m; ++i) {
            inst.run(inst.ctx);
        }
        batch b;
        b.m = m;
        b.ticks = f.t - t0;
        const double fr = f.freq();
        b.cycles =
            m == 0 ? 500 : static_cast<std::uint64_t>(fr * static_cast<double>(b.ticks) * 1e-9);
        b.pcycles = b.cycles;
        b.instructions = 2 * b.cycles;
        b.frequency_hz = fr;
        b.counters_ok = true;
        std::string id;
        if (inst.run == fake_run) {
            id = static_cast<const fake_inst *>(inst.ctx)->id;
        }
        if (f.tweak) {
            f.tweak(b, id, f.time_calls);
        }
        ++f.time_calls;
        return b;
    };
    e.spin = [&f](double s) {
        f.note("spin");
        ++f.spins;
        f.t += static_cast<std::uint64_t>(s * 1e9);
        f.work_since_pause = 0;
    };
    e.sleep = [&f](double s) {
        f.note("sleep");
        ++f.sleeps;
        f.t += static_cast<std::uint64_t>(s * 1e9);
        f.work_since_pause = 0;
    };
    e.now = [&f] {
        f.note("now");
        return f.t;
    };
    e.to_ns = [](std::uint64_t ticks) { return static_cast<double>(ticks); };
    e.cpu = [&f] {
        cpu_sample s;
        const int k = f.cpu_calls++;
        const double dt = f.last_cpu_t == 0 ? 0.0 : static_cast<double>(f.t - f.last_cpu_t);
        f.last_cpu_t = f.t;
        f.busy += (f.busy_rate ? f.busy_rate(k) : 0.0) * dt / 1e7;
        s.agg.ncpu = 10;
        s.agg.total = f.t / 1000000; // ten CPUs of 10 ms ticks
        s.agg.busy = static_cast<std::uint64_t>(f.busy);
        s.agg.thread_ns = 0;
        s.agg.ok = true;
        s.busy.assign(10, s.agg.busy / 10);
        s.total.assign(10, s.agg.total / 10);
        return s;
    };
    e.energy = [&f] {
        f.note("energy");
        ++f.energy_calls;
        return energy_sample{static_cast<double>(f.t), 0.0, true};
    };
    e.cluster_map = "EEEEEEPPPP";
    return e;
}

// A synthetic parsed table: never the pre-registered one.
length_table synthetic(const std::string &rows)
{
    return length_table::parse("n\tclass\tsplit\toctave\n" + rows);
}

bool smooth7(std::uint64_t n)
{
    for (std::uint64_t p : {2u, 3u, 5u, 7u}) {
        while (n > 1 && n % p == 0) {
            n /= p;
        }
    }
    return n == 1;
}

// ---- 1-4: length policy, registry and startup
// ----------------------------------------------------

TEST(ClockDiag, TrainOnlyAcceptsDefaultAndSmoke)
{
    const length_table &t = length_table::builtin();
    for (const config &cfg : {as_run_config(), smoke_config()}) {
        const train_check tc = startup_check(t, cfg);
        ASSERT_TRUE(tc.ok) << tc.why;
        EXPECT_EQ(tc.lengths, timed_lengths(cfg));
        EXPECT_NE(std::find(tc.lengths.begin(), tc.lengths.end(), kSentinelN), tc.lengths.end());
        int large = 0;
        for (std::uint64_t n : tc.lengths) {
            EXPECT_TRUE(smooth7(n)) << n;
            EXPECT_NE(find_length(n), nullptr) << n;
            large += n >= (std::uint64_t{1} << 19) ? 1 : 0;
        }
        EXPECT_GE(large, 2);
    }
    EXPECT_EQ(timed_lengths(as_run_config()).size(), 9u);
}

TEST(ClockDiag, TrainOnlyRefusesEverySplit)
{
    const length_table t =
        synthetic("64\tpow2\ttestA\t6\n168\tcoprime\ttestB\t7\n256\tpow2\tstress\t8\n"
                  "1024\tpow2\ttrain\t10\n");
    ASSERT_TRUE(t.ok());
    EXPECT_TRUE(check_train_only(t, {1024}).ok);
    struct refusal {
        std::uint64_t n;
        const char *split;
    };
    for (const refusal &r : {refusal{64, "testA"}, refusal{168, "testB"}, refusal{256, "stress"},
                             refusal{7, "unlisted"}, refusal{0, "unlisted"}}) {
        const train_check tc = check_train_only(t, {1024, r.n});
        EXPECT_FALSE(tc.ok) << r.n;
        EXPECT_NE(tc.why.find(std::to_string(r.n)), std::string::npos) << tc.why;
        EXPECT_NE(tc.why.find(r.split), std::string::npos) << tc.why;
        EXPECT_TRUE(tc.lengths.empty());
    }
    // The first refused n is named.
    const train_check two = check_train_only(t, {1024, 168, 64});
    EXPECT_NE(two.why.find("168"), std::string::npos);
    EXPECT_EQ(two.why.find("64 "), std::string::npos);
    const train_check none = check_train_only(t, {});
    EXPECT_FALSE(none.ok);
    EXPECT_NE(none.why.find("no lengths"), std::string::npos);
    const train_check bad = check_train_only(length_table::parse("garbage\n"), {1024});
    EXPECT_FALSE(bad.ok);
    EXPECT_NE(bad.why.find("table did not parse"), std::string::npos);
}

TEST(ClockDiag, RegistryRefusesUnapproved)
{
    const length_table t = synthetic("64\tpow2\ttrain\t6\n1024\tpow2\ttrain\t10\n");
    fake f;
    int made = 0;
    auto mk = [&](std::uint64_t n) {
        ++made;
        return fake_factory(f, std::to_string(n), 1000);
    };
    const registry reg(check_train_only(t, {64, 1024}), mk);
    EXPECT_EQ(made, 2);
    EXPECT_EQ(reg.approved(), (std::vector<std::uint64_t>{64, 1024}));
    EXPECT_NO_THROW(reg.get(64));
    EXPECT_NO_THROW(reg.get(1024));
    EXPECT_THROW(reg.get(168), std::logic_error);
    EXPECT_THROW(reg.get(0), std::logic_error);
    const length_table refused = synthetic("64\tpow2\ttestA\t6\n1024\tpow2\ttrain\t10\n");
    made = 0;
    EXPECT_THROW(registry(check_train_only(refused, {64, 1024}), mk), std::logic_error);
    EXPECT_EQ(made, 0);
}

struct startup_log {
    std::vector<std::string> calls;
    bool files_ok = true, qos_ok = true;
    std::vector<check> checks;
    startup_hooks hooks()
    {
        startup_hooks h;
        h.preflight = [this] {
            calls.push_back("preflight");
            return checks;
        };
        h.qos = [this] {
            calls.push_back("qos");
            return qos_ok;
        };
        h.files_absent = [this](std::string &why) {
            calls.push_back("files");
            why = files_ok ? "" : "exists";
            return files_ok;
        };
        h.say = [](const std::string &) {};
        return h;
    }
};

std::vector<check> all_checks(bool ok)
{
    std::vector<check> c;
    for (const char *nm :
         {"ac_power", "battery_not_draining", "low_power_mode_off", "thermal_nominal",
          "no_fuzz_processes", "load_average", "bench_lock", "no_pageouts"}) {
        c.push_back(check{nm, ok, "detail"});
    }
    return c;
}

TEST(ClockDiag, StartupRefusesBeforeAnyHook)
{
    config cfg = smoke_config();
    const std::string home = "/Users/x";
    // A table in which one of the smoke lengths is a test length: exit 2 and no hook called.
    const length_table refused =
        synthetic("64\tpow2\ttestA\t6\n1024\tpow2\ttrain\t10\n663552\tsmooth\ttrain\t19\n"
                  "1048576\tpow2\ttrain\t20\n");
    startup_log a;
    a.checks = all_checks(true);
    startup_result r = startup(refused, cfg, "/tmp/x/smoke", home, a.hooks());
    EXPECT_EQ(r.exit, 2);
    EXPECT_TRUE(a.calls.empty());
    // A refused out-dir: exit 2, still no hook.
    startup_log b;
    b.checks = all_checks(true);
    r = startup(length_table::builtin(), cfg, "/tmp/results/x", home, b.hooks());
    EXPECT_EQ(r.exit, 2);
    EXPECT_TRUE(b.calls.empty());
    // Existing files: exit 1 before the preflight.
    startup_log c;
    c.checks = all_checks(true);
    c.files_ok = false;
    r = startup(length_table::builtin(), cfg, "/tmp/x/smoke", home, c.hooks());
    EXPECT_EQ(r.exit, 1);
    EXPECT_EQ(c.calls, (std::vector<std::string>{"files"}));
    // A failed gate: exit 1 before qos.
    startup_log d;
    d.checks = all_checks(false);
    r = startup(length_table::builtin(), cfg, "/tmp/x/smoke", home, d.hooks());
    EXPECT_EQ(r.exit, 1);
    EXPECT_EQ(d.calls, (std::vector<std::string>{"files", "preflight"}));
    // QoS failure: exit 1.
    startup_log q;
    q.checks = all_checks(true);
    q.qos_ok = false;
    r = startup(length_table::builtin(), cfg, "/tmp/x/smoke", home, q.hooks());
    EXPECT_EQ(r.exit, 1);
    // Success: the order holds.
    startup_log s;
    s.checks = all_checks(true);
    r = startup(length_table::builtin(), cfg, "/tmp/x/smoke", home, s.hooks());
    EXPECT_EQ(r.exit, 0);
    EXPECT_TRUE(r.tc.ok);
    EXPECT_EQ(s.calls, (std::vector<std::string>{"files", "preflight", "qos"}));
}

// ---- 5-7: gate, out-dir, redaction
// ---------------------------------------------------------------

TEST(ClockDiag, GateSmokeEnforcesLockAndFuzz)
{
    std::vector<check> c = all_checks(true);
    EXPECT_TRUE(gate_ok(run_mode::full, c));
    EXPECT_TRUE(gate_ok(run_mode::smoke, c));
    for (auto &x : c) {
        if (x.name == "load_average" || x.name == "ac_power" || x.name == "no_pageouts") {
            x.ok = false;
        }
    }
    EXPECT_FALSE(gate_ok(run_mode::full, c));
    EXPECT_TRUE(gate_ok(run_mode::smoke, c)); // a busy machine may smoke-test
    for (const char *nm : {"bench_lock", "no_fuzz_processes"}) {
        std::vector<check> d = all_checks(true);
        for (auto &x : d) {
            x.ok = x.name != nm;
        }
        EXPECT_FALSE(gate_ok(run_mode::smoke, d)) << nm;
        EXPECT_FALSE(gate_ok(run_mode::full, d)) << nm;
        std::vector<check> missing;
        for (const auto &x : all_checks(true)) {
            if (x.name != nm) {
                missing.push_back(x);
            }
        }
        EXPECT_FALSE(gate_ok(run_mode::smoke, missing)) << nm;
    }
}

TEST(ClockDiag, OutDirRules)
{
    EXPECT_TRUE(out_dir_ok(run_mode::full, "results/dev/clock-diag-1"));
    EXPECT_TRUE(out_dir_ok(run_mode::full, "/a/b/results/dev/clock-diag-1/"));
    EXPECT_FALSE(out_dir_ok(run_mode::full, "results/raw/x"));
    EXPECT_FALSE(out_dir_ok(run_mode::full, "./results/prereg"));
    EXPECT_FALSE(out_dir_ok(run_mode::full, "/a/results//raw"));
    EXPECT_FALSE(out_dir_ok(run_mode::full, "results/dev/../raw/x"));
    EXPECT_FALSE(out_dir_ok(run_mode::full, ""));
    EXPECT_TRUE(out_dir_ok(run_mode::smoke, "/tmp/scratch/clockdiag/smoke-out"));
    EXPECT_FALSE(out_dir_ok(run_mode::smoke, "results/dev/smoke"));
    EXPECT_FALSE(out_dir_ok(run_mode::smoke, "/x/results"));
    EXPECT_TRUE(out_dir_ok(run_mode::smoke, "/x/myresults/y"));
    std::string why;
    EXPECT_FALSE(out_dir_ok(run_mode::smoke, "/x/results/y", &why));
    EXPECT_FALSE(why.empty());
    // The Mac's APFS volume is case-insensitive: RESULTS/PREREG is results/prereg there.
    EXPECT_FALSE(out_dir_ok(run_mode::full, "RESULTS/PREREG"));
    EXPECT_FALSE(out_dir_ok(run_mode::full, "Results/raw/x"));
    EXPECT_FALSE(out_dir_ok(run_mode::full, "/a/results/Raw"));
    EXPECT_FALSE(out_dir_ok(run_mode::smoke, "Results/dev"));
    EXPECT_FALSE(out_dir_ok(run_mode::smoke, "/x/RESULTS/y"));
    EXPECT_TRUE(out_dir_ok(run_mode::full, "Results/Dev/clock-diag-1"));
    EXPECT_TRUE(out_dir_ok(run_mode::smoke, "/x/MyResults/y"));
}

TEST(ClockDiag, StartupChecksTheResolvedOutDir)
{
    const std::string home = "/Users/x";
    // A link that resolves into results/prereg: exit 2 before the files hook.
    startup_log a;
    a.checks = all_checks(true);
    startup_hooks h = a.hooks();
    h.resolve = [&a](const std::string &p) {
        a.calls.push_back("resolve");
        return p == "/tmp/link" ? std::string("/repo/results/prereg") : p;
    };
    startup_result r = startup(length_table::builtin(), as_run_config(), "/tmp/link", home, h);
    EXPECT_EQ(r.exit, 2);
    EXPECT_EQ(a.calls, (std::vector<std::string>{"resolve"}));
    // Smoke: a scratch path that resolves under results.
    startup_log b;
    b.checks = all_checks(true);
    startup_hooks hb = b.hooks();
    hb.resolve = [](const std::string &) { return std::string("/repo/results/dev/x"); };
    r = startup(length_table::builtin(), smoke_config(), "/tmp/x/smoke", home, hb);
    EXPECT_EQ(r.exit, 2);
    EXPECT_TRUE(b.calls.empty());
    // A path that does not resolve: the literal path alone decides, and the files hook reports.
    startup_log c;
    c.checks = all_checks(true);
    startup_hooks hc = c.hooks();
    hc.resolve = [](const std::string &) { return std::string(); };
    r = startup(length_table::builtin(), smoke_config(), "/tmp/x/smoke", home, hc);
    EXPECT_EQ(r.exit, 0);
    EXPECT_EQ(c.calls, (std::vector<std::string>{"files", "preflight", "qos"}));
    // A literal refusal comes before resolve is called.
    startup_log e;
    startup_hooks he = e.hooks();
    he.resolve = [&e](const std::string &p) {
        e.calls.push_back("resolve");
        return p;
    };
    r = startup(length_table::builtin(), as_run_config(), "results/raw/x", home, he);
    EXPECT_EQ(r.exit, 2);
    EXPECT_TRUE(e.calls.empty());
}

TEST(ClockDiag, RedactHome)
{
    EXPECT_EQ(redact_home("held /Users/x/.fcp-bench.lock", "/Users/x"), "held ~/.fcp-bench.lock");
    EXPECT_EQ(redact_home("/Users/x and /Users/x/a", "/Users/x"), "~ and ~/a");
    EXPECT_EQ(redact_home("/Users/xy/a", "/Users/x"), "/Users/xy/a");
    EXPECT_EQ(redact_home("nothing", "/Users/x"), "nothing");
    EXPECT_EQ(redact_home("/a/b", ""), "/a/b");
    EXPECT_EQ(redact_home("/a/b", "/"), "/a/b");
}

// ---- 8-11: schedule, budget, defaults
// ------------------------------------------------------------

TEST(ClockDiag, ScheduleCounts)
{
    const config cfg = as_run_config();
    const schedule s = build_schedule(cfg);
    EXPECT_EQ(s.phase1.size(), 1176u);
    EXPECT_EQ(s.phase2.size(), 124u);
    EXPECT_EQ(s.refs_open.size(), 5u);
    EXPECT_EQ(s.refs_close.size(), 5u);
    std::size_t traces = 0, subunits = 0, sleeps1 = 0;
    std::map<std::pair<std::uint64_t, double>, int> spin_reps;
    std::map<std::string, int> sub_cells;
    const std::vector<std::uint64_t> timed = timed_lengths(cfg);
    for (const unit &u : s.phase1) {
        EXPECT_NE(std::find(timed.begin(), timed.end(), u.n), timed.end());
        if (u.type == unit_type::trace) {
            ++traces;
            sleeps1 += u.kind == pause_kind::sleep ? 1 : 0;
            if (u.kind == pause_kind::spin || u.kind == pause_kind::none) {
                ++spin_reps[{u.n, u.ms}];
                EXPECT_EQ(u.kind == pause_kind::none, u.ms == 0);
            }
        } else if (u.type == unit_type::subunit) {
            ++subunits;
            ++sub_cells[cfg.conds[static_cast<std::size_t>(u.cond)].id + "/" + std::to_string(u.n)];
        }
    }
    for (const unit &u : s.phase2) {
        EXPECT_EQ(u.type, unit_type::trace);
        ++traces;
        EXPECT_NE(u.kind, pause_kind::spin_sliced);
    }
    EXPECT_EQ(traces, 1168u);
    EXPECT_EQ(subunits, 132u);
    EXPECT_EQ(sleeps1, 0u);
    EXPECT_EQ(sub_cells.size(), 44u);
    for (const auto &kv : sub_cells) {
        EXPECT_EQ(kv.second, 3) << kv.first;
    }
    EXPECT_EQ((spin_reps[{1024, 0.0}]), 30);
    EXPECT_EQ((spin_reps[{1024, 1000.0}]), 30);
    EXPECT_EQ((spin_reps[{16384, 50.0}]), 24);
    EXPECT_EQ((spin_reps[{663552, 5.0}]), 24);
    EXPECT_EQ((spin_reps[{663552, 10.0}]), 24);
    EXPECT_EQ((spin_reps[{1048576, 500.0}]), 24);
    // 24 trials per pause, so a perfect share's effective-n Wilson bound can reach the pick's
    // 0.80 floor for 16384 and band 3 too (at 8, 6 or 12 trials it never could).
    EXPECT_EQ((spin_reps[{16384, 0.0}]), 24);
    EXPECT_EQ((spin_reps[{1048576, 2.0}]), 24);
    int rounds = 0;
    for (const unit &u : s.phase1) {
        rounds += u.type == unit_type::subunit ? u.rounds : 0;
    }
    EXPECT_EQ(rounds, 44 * 31);
}

TEST(ClockDiag, ScheduleSeeded)
{
    config a = as_run_config();
    const schedule s1 = build_schedule(a);
    const schedule s2 = build_schedule(a);
    a.seed ^= 1;
    const schedule s3 = build_schedule(a);
    ASSERT_EQ(s1.phase1.size(), s3.phase1.size());
    bool same = true, differs = false;
    std::set<std::uint64_t> ids;
    for (std::size_t i = 0; i < s1.phase1.size(); ++i) {
        same = same && s1.phase1[i].id == s2.phase1[i].id;
        differs = differs || s1.phase1[i].id != s3.phase1[i].id;
        EXPECT_EQ(s1.phase1[i].rng_seed, unit_seed(as_run_config().seed, s1.phase1[i].id));
        ids.insert(s1.phase1[i].id);
    }
    EXPECT_TRUE(same);
    EXPECT_TRUE(differs);
    EXPECT_EQ(ids.size(), s1.phase1.size());
    // Shuffled: not in canonical id order.
    bool sorted = std::is_sorted(s1.phase1.begin(), s1.phase1.end(),
                                 [](const unit &x, const unit &y) { return x.id < y.id; });
    EXPECT_FALSE(sorted);
    EXPECT_NE(unit_seed(1, 2), unit_seed(1, 3));
    EXPECT_EQ(unit_seed(1, 2), unit_seed(1, 2));
}

TEST(ClockDiag, ScheduleBudget)
{
    const config d = as_run_config();
    const estimate e = estimate_seconds(d, build_schedule(d));
    EXPECT_GE(e.total_s, 18 * 60.0);
    EXPECT_LE(e.total_s, 28 * 60.0);
    double sum = 0;
    for (const auto &kv : e.breakdown) {
        sum += kv.second;
    }
    EXPECT_NEAR(sum, e.total_s, 1e-6);
    // Band-3 plan and twin batches re-run three times in every condition: some 4-9 min more,
    // still inside the guard.
    EXPECT_GT(e.worst_s, e.total_s + 4 * 60.0);
    EXPECT_LT(e.worst_s, e.total_s + 9 * 60.0);
    EXPECT_LT(e.worst_s, d.guard_s);
    bool worst_line = false;
    for (const auto &kv : config_lines(d, build_schedule(d), e)) {
        worst_line = worst_line || kv.first == "estimate_worst_s";
    }
    EXPECT_TRUE(worst_line);
    const config s = smoke_config();
    const estimate es = estimate_seconds(s, build_schedule(s));
    EXPECT_GT(es.total_s, 0.0);
    EXPECT_LE(es.total_s + 3.0, 12.0);
    EXPECT_LE(s.guard_s, 9.0);
}

TEST(ClockDiag, DefaultSessionMatchesHarness)
{
    const session_config h{};
    const session_config c = default_config().session;
    EXPECT_EQ(c.rounds, h.rounds);
    EXPECT_EQ(c.max_reruns, h.max_reruns);
    EXPECT_EQ(c.th.frequency_tol, h.th.frequency_tol);
    EXPECT_EQ(c.th.sentinel_tol, h.th.sentinel_tol);
    EXPECT_EQ(c.th.max_csw, h.th.max_csw);
    EXPECT_EQ(c.th.max_host_load, h.th.max_host_load);
    EXPECT_EQ(c.round_pause_s, h.round_pause_s);
    EXPECT_EQ(c.load_window_s, h.load_window_s);
    EXPECT_EQ(c.batch_pause_s, h.batch_pause_s);
    EXPECT_EQ(c.probe_pause_s, h.probe_pause_s);
    EXPECT_EQ(c.probe_min_ns, h.probe_min_ns);
    const config d = as_run_config();
    EXPECT_EQ(d.seed, kDefaultSeed);
    EXPECT_EQ(d.ref_batches, 31);
    ASSERT_FALSE(d.conds.empty());
    EXPECT_EQ(d.conds.front().id, "control");
    EXPECT_EQ(d.conds.size(), 6u);
}

TEST(ClockDiag, StdReferenceIsUnpaused)
{
    // The std reference stays as clock-diag-1 took it: no spin per batch or per probe, whatever
    // the session holds, and every other field as the session has it.
    config cfg = as_run_config();
    session_config &in = cfg.session;
    in.batch_pause_s = 0.1;
    in.probe_pause_s = 0.1;
    in.rounds = 7;
    in.max_reruns = 2;
    in.th.frequency_tol = 0.015;
    in.th.sentinel_tol = 0.05;
    in.th.max_csw = 2;
    in.th.max_host_load = 0.4;
    in.round_pause_s = 0.7;
    in.load_window_s = 0.9;
    in.probe_min_ns = 50e3;
    const session_config s = std_ref_session(cfg);
    EXPECT_EQ(s.batch_pause_s, 0.0);
    EXPECT_EQ(s.probe_pause_s, 0.0);
    EXPECT_EQ(s.rounds, in.rounds);
    EXPECT_EQ(s.max_reruns, in.max_reruns);
    EXPECT_EQ(s.th.frequency_tol, in.th.frequency_tol);
    EXPECT_EQ(s.th.sentinel_tol, in.th.sentinel_tol);
    EXPECT_EQ(s.th.max_csw, in.th.max_csw);
    EXPECT_EQ(s.th.max_host_load, in.th.max_host_load);
    EXPECT_EQ(s.round_pause_s, in.round_pause_s);
    EXPECT_EQ(s.load_window_s, in.load_window_s);
    EXPECT_EQ(s.probe_min_ns, in.probe_min_ns);
    const session_config d = std_ref_session(as_run_config());
    EXPECT_EQ(d.batch_pause_s, 0.0);
    EXPECT_EQ(d.probe_pause_s, 0.0);
    // config.tsv records the session's two values.
    const config dc = as_run_config();
    const schedule sc = build_schedule(dc);
    bool batch_line = false, probe_line = false;
    for (const auto &kv : config_lines(dc, sc, estimate_seconds(dc, sc))) {
        if (kv.first == "batch_pause_s") {
            batch_line = kv.second.rfind(fmt(dc.session.batch_pause_s), 0) == 0;
        }
        if (kv.first == "probe_pause_s") {
            probe_line = kv.second.rfind(fmt(dc.session.probe_pause_s), 0) == 0;
        }
    }
    EXPECT_TRUE(batch_line);
    EXPECT_TRUE(probe_line);
}

// ---- 12-18: runners
// -------------------------------------------------------------------------------

std::vector<std::string> only(const std::vector<std::string> &log,
                              const std::set<std::string> &keep)
{
    std::vector<std::string> out;
    for (const auto &s : log) {
        if (keep.count(s.substr(0, s.find(':'))) != 0) {
            out.push_back(s);
        }
    }
    return out;
}

TEST(ClockDiag, RunStepsOrder)
{
    for (placement p : {placement::none, placement::before_make, placement::before_timed}) {
        fake f;
        env e = make_env(f);
        candidate c{"plan", fake_factory(f, "plan", 1000), 3};
        ref::SplitMix64 rng(1);
        f.logging = true;
        const batch_record r = run_steps(e, c, rng, pause_spec{pause_kind::spin, 10, p});
        const std::vector<std::string> core =
            only(f.log, {"make", "run", "time", "release", "spin"});
        std::vector<std::string> want{"make", "run", "time:3", "run", "run", "run", "release"};
        if (p == placement::before_make) {
            want.insert(want.begin(), "spin");
        } else if (p == placement::before_timed) {
            want.insert(want.begin() + 2, "spin");
        }
        EXPECT_EQ(core, want) << name(p);
        EXPECT_EQ(f.log.front(), "energy");
        EXPECT_EQ(f.log.back(), "energy");
        const auto it = std::find(f.log.begin(), f.log.end(), "time:3");
        ASSERT_NE(it, f.log.end());
        const std::size_t i = static_cast<std::size_t>(it - f.log.begin());
        if (p == placement::before_timed) {
            EXPECT_EQ(f.log[i - 1], "now");
            EXPECT_EQ(f.log[i - 2], "spin");
        } else {
            EXPECT_EQ(f.log[i - 1], "run");
        }
        EXPECT_EQ(r.b.m, 3u);
        EXPECT_NEAR(r.build_wall_us, static_cast<double>(r.t_end - r.t0) / 1e3, 1e-9);
        if (p == placement::none) {
            EXPECT_TRUE(std::isnan(r.pause_actual_us));
        } else {
            EXPECT_NEAR(r.pause_actual_us, 10e3, 1.0);
        }
        if (p == placement::before_timed) {
            EXPECT_NEAR(r.untimed_us, 1.0, 1e-9);
            EXPECT_NEAR(r.gap_est_us, 0.0, 1e-9);
        }
        if (p == placement::before_make) {
            EXPECT_GT(r.gap_est_us, 0.0);
        }
    }
    // Kind none places no pause even with a placement.
    fake f;
    env e = make_env(f);
    candidate c{"plan", fake_factory(f, "plan", 1000), 2};
    ref::SplitMix64 rng(1);
    run_steps(e, c, rng, pause_spec{pause_kind::none, 10, placement::before_make});
    EXPECT_EQ(f.spins, 0);
}

TEST(ClockDiag, ReRunsRepeatThePause)
{
    fake f;
    env e = make_env(f);
    // The first two sentinel batches carry a context switch (flag 3).
    f.tweak = [](batch &b, const std::string &id, int k) {
        if (id == "sentinel" && k < 2) {
            b.csw = 1;
        }
    };
    candidate s{"sentinel", fake_factory(f, "sentinel", 1750), 64};
    ref::SplitMix64 rng(3);
    const ref_result r =
        run_proc_reference(e, s, rng, pause_spec{pause_kind::spin, 10, placement::before_timed},
                           as_run_session(), 3, 0.3);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.tries, 5);
    EXPECT_EQ(r.accepted, 3);
    EXPECT_EQ(f.spins, 1 + 5); // the warm spin, then one pause per try, re-runs included
    ASSERT_EQ(r.batches.size(), 5u);
    EXPECT_EQ(r.batches[1].t, 1);
    EXPECT_FALSE(r.batches[0].accepted);
    for (const auto &b : r.batches) {
        EXPECT_NEAR(b.rec.pause_actual_us, 10e3, 1.0);
    }
}

TEST(ClockDiag, ProcReferenceMirrorsPreflight)
{
    fake f;
    f.high_work_ns = 0;
    env e = make_env(f);
    // Rejected tries have a wild frequency and time; the median must ignore them. Flag 2 is not
    // decided: accepted batches run at the low level and stay accepted.
    f.tweak = [](batch &b, const std::string &, int k) {
        if (k % 2 == 0) {
            b.pageouts = 1;
            b.frequency_hz = 1e9;
            b.ticks *= 10;
        }
    };
    candidate s{"sentinel", fake_factory(f, "sentinel", 1000), 64};
    ref::SplitMix64 rng(4);
    const ref_result r = run_proc_reference(e, s, rng, pause_spec{}, as_run_session(), 4, 0.1);
    EXPECT_TRUE(r.ok);
    EXPECT_EQ(r.accepted, 4);
    EXPECT_EQ(r.tries, 8);
    EXPECT_DOUBLE_EQ(r.ref.frequency_hz, f.f_lo);
    EXPECT_NEAR(r.ref.sentinel_ns, 1000.0, 1e-9);
    EXPECT_EQ(r.ref.sentinel_m, 64u);
    EXPECT_NEAR(r.cycles_per_call, f.f_lo * 1000e-9, 1.0);
    // A batch that stays flagged on all four tries fails the reference.
    fake g;
    env eg = make_env(g);
    g.tweak = [](batch &b, const std::string &, int k) {
        if (k >= 2) {
            b.pcycles = b.cycles - 1;
        }
    };
    candidate sg{"sentinel", fake_factory(g, "sentinel", 1000), 64};
    ref::SplitMix64 rng2(4);
    const ref_result bad = run_proc_reference(eg, sg, rng2, pause_spec{}, as_run_session(), 5, 0.1);
    EXPECT_FALSE(bad.ok);
    EXPECT_EQ(bad.tries, 2 + 4);
}

struct sub_fixture {
    fake f;
    env e;
    std::vector<candidate> cands;
    candidate sentinel;
    reference ref{4.4e9 * kLowLevelRatio, 1000.0, 64};
    std::vector<proc_row> proc;
    std::vector<round_row> rounds;
    // The fake stays at the low level, which is the reference's frequency, and times are whole
    // ns, so a sentinel of 1060 ns is exactly 6% off the reference's 1000 ns (flag 6's value in
    // as_run_session() from deviation 4).
    sub_fixture(double sentinel_ns = 1000.0) : e(make_env(f))
    {
        f.high_work_ns = 0;
        cands.push_back(candidate{"plan", fake_factory(f, "plan", 500), 8});
        cands.push_back(candidate{"twin", fake_factory(f, "twin", 500), 8});
        sentinel = candidate{"sentinel", fake_factory(f, "sentinel", sentinel_ns), 64};
    }
    subunit_result run(int rounds_n, const pause_spec &p = {}, double cap_s = kInf)
    {
        ref::SplitMix64 rng(9);
        subunit_spec spec;
        spec.unit = 7;
        spec.cond = "test";
        spec.n = 64;
        spec.rounds = rounds_n;
        spec.cap_s = cap_s;
        spec.pause = p;
        return run_proc_subunit(e, cands, sentinel, ref, ref, as_run_session(), rng, spec, 0, proc,
                                rounds);
    }
};

TEST(ClockDiag, SubunitFlagSix)
{
    {
        sub_fixture x(1060.0); // exactly 6% off: not flagged (strict >)
        const subunit_result r = x.run(2);
        EXPECT_EQ(r.rounds_done, 2);
        EXPECT_EQ(r.round_reruns, 0);
        EXPECT_EQ(r.plan_ns.size(), 2u);
    }
    {
        sub_fixture x(1061.0); // over 6%: every round try carries flag 6 (time)
        const subunit_result r = x.run(1);
        EXPECT_TRUE(r.abandoned);
        EXPECT_EQ(r.rounds_done, 0);
        EXPECT_EQ(r.round_reruns, 3);
        ASSERT_EQ(x.rounds.size(), 4u);
        for (const auto &rr : x.rounds) {
            EXPECT_TRUE(rr.flag6);
            EXPECT_EQ(rr.f6_cause, "time");
        }
    }
    {
        // A sentinel flagged on all four tries raises flag 6 with cause extra.
        sub_fixture x;
        x.f.tweak = [](batch &b, const std::string &id, int) {
            if (id == "sentinel") {
                b.csw = 2;
            }
        };
        const subunit_result r = x.run(1);
        ASSERT_FALSE(x.rounds.empty());
        EXPECT_TRUE(x.rounds[0].flag6);
        EXPECT_EQ(x.rounds[0].f6_cause, "extra");
        EXPECT_TRUE(r.abandoned);
        // As run_length counts: plan and twin were accepted, so nothing is flagged after
        // re-runs; the sentinel that stayed flagged in each of the four round tries is counted
        // apart.
        EXPECT_EQ(r.flagged_after_reruns, 0);
        EXPECT_EQ(r.sentinel_flagged, 4);
    }
    {
        // Flag 6 is judged only on a batch-clean sentinel: a flagged first try that is also off
        // in time does not raise it when the re-run is clean and on time.
        sub_fixture x;
        x.f.tweak = [](batch &b, const std::string &id, int k) {
            if (id == "sentinel" && k == 0) {
                b.csw = 1;
                b.ticks *= 2;
            }
        };
        const subunit_result r = x.run(1);
        EXPECT_EQ(r.rounds_done, 1);
        ASSERT_EQ(x.rounds.size(), 1u);
        EXPECT_FALSE(x.rounds[0].flag6);
        EXPECT_EQ(r.batch_reruns, 1);
        EXPECT_EQ(x.proc[0].f6_cause, "none");
        EXPECT_FALSE(x.proc[0].accepted);
    }
}

TEST(ClockDiag, SubunitRoundRerunsAbandonCap)
{
    {
        // Host load over 0.5 in the first round's window: one round re-run after a spin.
        sub_fixture x;
        x.f.busy_rate = [](int k) { return k <= 2 ? 2.0 : 0.0; };
        const subunit_result r = x.run(2);
        EXPECT_EQ(r.rounds_done, 2);
        EXPECT_EQ(r.round_reruns, 1);
        ASSERT_EQ(x.rounds.size(), 3u);
        EXPECT_TRUE(x.rounds[0].flag4);
        EXPECT_FALSE(x.rounds[1].flag4);
        EXPECT_EQ(x.f.spins, 1 + 1); // the opening window spin and one round pause
        // The kept rounds' rows are marked; the re-run round's are not.
        for (const auto &p : x.proc) {
            EXPECT_EQ(p.round_ok, !(p.round == 0 && p.round_try == 0));
        }
        EXPECT_EQ(r.logical_batches, 3 * 3);
    }
    {
        // A pause of 50 ms before every timed batch: rounds of about 150 ms. A cap of 1.05 s
        // (after the 1 s window spin) censors the sub-unit at the second round's start.
        sub_fixture x;
        const subunit_result r =
            x.run(5, pause_spec{pause_kind::spin, 50, placement::before_timed}, 1.05);
        EXPECT_TRUE(r.censored);
        EXPECT_EQ(r.rounds_done, 1);
        EXPECT_FALSE(r.abandoned);
    }
}

TEST(ClockDiag, WindowStart)
{
    auto to_ns = [](std::uint64_t t) { return static_cast<double>(t); };
    std::vector<load_sample> h{{100, {}}, {200, {}}, {300, {}}, {450, {}}};
    EXPECT_EQ(window_start(h, 400, 300, 100, to_ns), 2);
    EXPECT_EQ(window_start(h, 400, 300, 150, to_ns), 1);
    EXPECT_EQ(window_start(h, 400, 250, 100, to_ns), 1); // 300 is after the round start
    EXPECT_EQ(window_start(h, 400, 300, 301, to_ns), -1);
    EXPECT_EQ(window_start({}, 400, 300, 1, to_ns), -1);
}

TEST(ClockDiag, ProbeRecordedRule)
{
    fake f;
    env e = make_env(f);
    candidate c{"x", fake_factory(f, "x", 30e3), 0};
    ref::SplitMix64 rng(1);
    instance inst = c.make(rng);
    const probe_result p = probe_m_recorded(e, inst, 100e3);
    EXPECT_EQ(p.m, 4u);
    ASSERT_EQ(p.batches.size(), 3u);
    EXPECT_EQ(p.batches[0].m, 1u);
    EXPECT_EQ(p.batches[2].m, 4u);
    candidate big{"y", fake_factory(f, "y", 5e6), 0};
    instance inst2 = big.make(rng);
    EXPECT_EQ(probe_m_recorded(e, inst2, 100e3).m, 1u);
}

// ---- 19-28: traces and statistics
// ------------------------------------------------------------------

config trace_cfg()
{
    config c = as_run_config();
    return c;
}

TEST(ClockDiag, TraceTrialConditioningTailHorizon)
{
    const config cfg = trace_cfg();
    {
        // Low before the pause, high for 5 ms of work after a 100 ms spin.
        fake f;
        env e = make_env(f);
        ref::SplitMix64 rng(2);
        std::vector<trace_row> rows;
        trial_spec spec{11, 1, pause_kind::spin, 100, 1024, 0, 64};
        const trial_row t =
            run_trace_trial(e, fake_factory(f, "w", 1750), rng, spec, f.f_hi, cfg, 0, rows);
        EXPECT_GE(t.cond_ms, 48.0);
        EXPECT_FALSE(t.cond_capped);
        EXPECT_EQ(t.tail_rows, 2);
        EXPECT_EQ(t.pre, pre_state::low);
        EXPECT_NEAR(t.pause_actual_us, 100e3, 50.0);
        EXPECT_GE(t.trace_work_us, 64e3);
        EXPECT_NEAR(t.first_ratio, 1.0, 1e-12);
        EXPECT_EQ(t.first_m, 64u);
        EXPECT_FALSE(t.censored);
        EXPECT_GT(t.onset_work_us, 4e3);
        EXPECT_LT(t.onset_work_us, 6e3);
        int nulls = 0, pauses = 0, tails = 0;
        std::uint64_t last_m = 0;
        bool switched = false;
        for (const auto &r : rows) {
            nulls += (r.part == trace_part::null_pre || r.part == trace_part::null_post) ? 1 : 0;
            pauses += r.part == trace_part::pause ? 1 : 0;
            tails += r.part == trace_part::tail ? 1 : 0;
            if (r.part == trace_part::trace) {
                if (r.work_since_pause_us < 16e3) {
                    EXPECT_EQ(r.b.m, 64u);
                } else {
                    EXPECT_EQ(r.b.m, 64u * 16u);
                    switched = true;
                }
                EXPECT_GE(r.since_pause_us, 0.0);
                last_m = r.b.m;
            }
            if (r.part == trace_part::tail || r.part == trace_part::null_pre) {
                EXPECT_LT(r.since_pause_us, 0.0);
            }
        }
        EXPECT_TRUE(switched);
        EXPECT_EQ(last_m, 1024u);
        EXPECT_EQ(nulls, 4);
        EXPECT_EQ(pauses, 1);
        EXPECT_EQ(tails, 2);
        EXPECT_EQ(t.segments,
                  static_cast<int>(std::count_if(rows.begin(), rows.end(), [](const trace_row &r) {
                      return r.part == trace_part::trace;
                  })));
    }
    {
        // Always high: conditioning runs to its cap.
        fake f;
        f.high_work_ns = 1e15;
        f.work_since_pause = 0;
        env e = make_env(f);
        ref::SplitMix64 rng(2);
        std::vector<trace_row> rows;
        trial_spec spec{12, 1, pause_kind::none, 0, 1024, 0, 64};
        const trial_row t =
            run_trace_trial(e, fake_factory(f, "w", 1750), rng, spec, f.f_hi, cfg, 0, rows);
        EXPECT_TRUE(t.cond_capped);
        EXPECT_GE(t.cond_ms, 150.0);
        EXPECT_GE(t.tail_rows, 2 * 11);
        EXPECT_EQ(t.tail_rows % 2, 0);
        EXPECT_EQ(t.pre, pre_state::high);
        EXPECT_TRUE(std::isnan(t.pause_actual_us) || t.pause_actual_us < 1.0);
        EXPECT_TRUE(t.censored); // never outside 2%
        EXPECT_TRUE(std::isnan(t.onset_us));
    }
    {
        // A sliced spin: slices of 1 ms to 20 ms, then 10 ms, each with an energy read.
        fake f;
        env e = make_env(f);
        ref::SplitMix64 rng(2);
        std::vector<trace_row> rows;
        trial_spec spec{13, 1, pause_kind::spin_sliced, 50, 1024, 0, 64};
        run_trace_trial(e, fake_factory(f, "w", 1750), rng, spec, f.f_hi, cfg, 0, rows);
        int slices = 0;
        for (const auto &r : rows) {
            if (r.part == trace_part::slice) {
                ++slices;
                EXPECT_FALSE(std::isnan(r.energy_nj));
            }
        }
        EXPECT_EQ(slices, 20 + 3);
    }
    {
        // m = 1 workload: one call per segment; call 0 and call 1 recorded.
        fake f;
        env e = make_env(f);
        ref::SplitMix64 rng(2);
        std::vector<trace_row> rows;
        trial_spec spec{14, 1, pause_kind::spin, 10, 1048576, 0, 1};
        const trial_row t =
            run_trace_trial(e, fake_factory(f, "big", 4e6), rng, spec, f.f_hi, cfg, 0, rows);
        for (const auto &r : rows) {
            if (r.part == trace_part::trace || r.part == trace_part::tail) {
                EXPECT_EQ(r.b.m, 1u);
            }
        }
        // High for 5 ms of work: call 0 (4 ms) is high, call 1 ends at 8 ms and reads low.
        EXPECT_NEAR(t.call0_ratio, 1.0, 1e-12);
        EXPECT_NEAR(t.call1_ratio, kLowLevelRatio, 1e-12);
        EXPECT_NEAR(t.call0_high_ms_est, 4.0, 1e-9);
        EXPECT_EQ(t.segments, 16);
    }
}

TEST(ClockDiag, SegmentRule)
{
    EXPECT_EQ(segment_m(64, 0), 64u);
    EXPECT_EQ(segment_m(64, 15.99), 64u);
    EXPECT_EQ(segment_m(64, 16), 1024u);
    EXPECT_EQ(segment_m(1, 40), 1u);
    EXPECT_EQ(segment_m(~std::uint64_t{0} / 4, 20), ~std::uint64_t{0});
    EXPECT_EQ(segment_m(4, 3, 2, 8), 32u);
    EXPECT_DOUBLE_EQ(slice_ms(0, 50), 1.0);
    EXPECT_DOUBLE_EQ(slice_ms(19, 31), 1.0);
    EXPECT_DOUBLE_EQ(slice_ms(20, 30), 10.0);
    EXPECT_DOUBLE_EQ(slice_ms(40, 4), 4.0);
    EXPECT_DOUBLE_EQ(slice_ms(0, 0.5), 0.5);
}

TEST(ClockDiag, TimeBins)
{
    EXPECT_EQ(time_bin(0), 0);
    EXPECT_EQ(time_bin(0.2499), 0);
    EXPECT_EQ(time_bin(0.25), 1);
    EXPECT_EQ(time_bin(3.9), 4);
    EXPECT_EQ(time_bin(16), 7);
    EXPECT_EQ(time_bin(63.9), 8);
    EXPECT_EQ(time_bin(64), 9);
    EXPECT_EQ(time_bin(1e9), 9);
    EXPECT_EQ(time_bin(-0.001), -1);
    EXPECT_EQ(time_bin(kNaN), -1);
    EXPECT_EQ(band(64), 0);
    EXPECT_EQ(band(255), 0);
    EXPECT_EQ(band(256), 1);
    EXPECT_EQ(band(2016), 1);
    EXPECT_EQ(band(16384), 2);
    EXPECT_EQ(band(54880), 2);
    EXPECT_EQ(band(65536), 3);
    EXPECT_EQ(band(1048576), 3);
}

TEST(ClockDiag, WithinMatchesBatchFlags)
{
    const reference ref{4.415e9, 1750, 64};
    const thresholds th;
    for (double r = 0.95; r < 1.05; r += 0.0005) {
        batch b;
        b.m = 64;
        b.cycles = b.pcycles = 1000;
        b.frequency_hz = ref.frequency_hz * r;
        const bool flagged = (batch_flags(b, ref, th) & kFlagFrequency) != 0;
        EXPECT_EQ(within(b.frequency_hz, ref.frequency_hz, th.frequency_tol), !flagged) << r;
    }
    // Exactly on the tolerance (tol * r rounds to a whole number here): within, not off.
    EXPECT_TRUE(within(102, 100, 0.02));
    EXPECT_FALSE(within(102.01, 100, 0.02));
    EXPECT_FALSE(sentinel_off(103, 100, 0.03));
    EXPECT_TRUE(sentinel_off(103.01, 100, 0.03));
    EXPECT_TRUE(sentinel_off(96.99, 100, 0.03));
}

TEST(ClockDiag, Wilson)
{
    EXPECT_NEAR(wilson(30, 30).lo, 0.8865, 5e-5);
    EXPECT_NEAR(wilson(30, 30).hi, 1.0, 1e-12);
    EXPECT_NEAR(wilson(18, 18).lo, 0.8241, 5e-5);
    EXPECT_NEAR(wilson(24, 25).lo, 0.8046, 5e-5);
    EXPECT_NEAR(wilson(8, 10).lo, 0.4902, 5e-5);
    EXPECT_NEAR(wilson(8, 10).hi, 0.9433, 5e-5);
    EXPECT_NEAR(wilson(0, 10).lo, 0.0, 1e-12);
    EXPECT_TRUE(std::isnan(wilson(0, 0).lo));
    EXPECT_TRUE(std::isnan(wilson(0, 0).hi));
}

TEST(ClockDiag, ClusterShare)
{
    // 10 clusters of 10, each all 1 or all 0: deff near the cluster size.
    std::vector<int> v;
    std::vector<std::uint64_t> c;
    for (std::uint64_t k = 0; k < 10; ++k) {
        for (int i = 0; i < 10; ++i) {
            v.push_back(k % 2 == 0 ? 1 : 0);
            c.push_back(k);
        }
    }
    const share_stat hom = cluster_share(v, c, 2000, 1);
    EXPECT_DOUBLE_EQ(hom.p, 0.5);
    EXPECT_EQ(hom.clusters, 10);
    EXPECT_GT(hom.deff, 5.0);
    EXPECT_LE(hom.n_eff, 10.0 + 1e-9);
    EXPECT_LT(hom.eff.lo, hom.naive.lo);
    // Alternating within every cluster: no cluster effect.
    std::vector<int> w;
    for (std::size_t i = 0; i < v.size(); ++i) {
        w.push_back(static_cast<int>(i % 2));
    }
    const share_stat ind = cluster_share(w, c, 2000, 1);
    EXPECT_LT(ind.deff, 1.5);
    EXPECT_NEAR(ind.n_eff, 10.0, 1e-9); // still capped at the cluster count
    // Deterministic.
    const share_stat again = cluster_share(v, c, 2000, 1);
    EXPECT_EQ(again.cluster.lo, hom.cluster.lo);
    EXPECT_EQ(again.cluster.hi, hom.cluster.hi);
    EXPECT_LE(hom.cluster.lo, 0.5);
    EXPECT_GE(hom.cluster.hi, 0.5);
    // p = 1: deff from the fallback, n_eff capped at the clusters.
    std::vector<int> ones(30, 1);
    std::vector<std::uint64_t> cl;
    for (std::uint64_t i = 0; i < 30; ++i) {
        cl.push_back(i / 3);
    }
    const share_stat one = cluster_share(ones, cl, 2000, 1, 1.4);
    EXPECT_DOUBLE_EQ(one.p, 1.0);
    EXPECT_TRUE(one.deff_pooled);
    EXPECT_NEAR(one.deff, 1.4, 1e-12);
    EXPECT_NEAR(one.n_eff, 10.0, 1e-9);
    EXPECT_NEAR(one.eff.lo, wilson(10, 10).lo, 1e-12);
    const share_stat low = cluster_share(ones, cl, 2000, 1, 0.5);
    EXPECT_NEAR(low.deff, 1.0, 1e-12); // never below 1
    const share_stat empty = cluster_share({}, {}, 2000, 1);
    EXPECT_TRUE(std::isnan(empty.p));
    EXPECT_EQ(empty.n, 0);
}

TEST(ClockDiag, Onset2)
{
    EXPECT_EQ(onset2({false, true, false, true, true, false}), 3);
    EXPECT_EQ(onset2({true, true}), 0);
    EXPECT_EQ(onset2({false, true, false, true}), -1);
    EXPECT_EQ(onset2({}), -1);
    EXPECT_EQ(onset2({true}), -1);
}

trial_row first_trial(double ms, bool high, pre_state pre, long block)
{
    trial_row t;
    t.phase = 1;
    t.kind = ms == 0 ? pause_kind::none : pause_kind::spin;
    t.pause_ms = ms;
    t.n = 1024;
    t.pre = pre;
    t.block = block;
    t.first_ratio = high ? 1.0 : kLowLevelRatio;
    return t;
}

TEST(ClockDiag, ShortestReliable)
{
    // Non-monotone: 10 passes, 20 fails, 50 and up pass, so the answer is 50.
    std::vector<pick_cell> cells{{0, 0.2, 0.1, 30},   {10, 1.0, 0.9, 30},    {20, 0.9, 0.7, 30},
                                 {50, 1.0, 0.88, 30}, {100, 0.97, 0.85, 30}, {200, 1.0, 0.88, 30}};
    EXPECT_DOUBLE_EQ(shortest_reliable(cells, 0.95, 0.80), 50.0);
    std::reverse(cells.begin(), cells.end());
    EXPECT_DOUBLE_EQ(shortest_reliable(cells, 0.95, 0.80), 50.0);
    cells.push_back({1000, 0.9, 0.8, 30}); // the longest fails: none qualifies
    EXPECT_TRUE(std::isnan(shortest_reliable(cells, 0.95, 0.80)));
    EXPECT_TRUE(std::isnan(shortest_reliable({}, 0.95, 0.80)));
    // The pick reads pre-low trials only: high-pre-state trials that read high anyway do not
    // count.
    std::vector<trial_row> trials;
    for (int i = 0; i < 30; ++i) {
        trials.push_back(first_trial(10, i < 10, i < 10 ? pre_state::high : pre_state::low, i));
        trials.push_back(first_trial(100, true, pre_state::low, i));
    }
    const std::vector<pick_cell> all = pick_cells(trials, 1024, false, 0.02, 500, 1);
    const std::vector<pick_cell> lowonly = pick_cells(trials, 1024, true, 0.02, 500, 1);
    ASSERT_EQ(all.size(), 2u);
    ASSERT_EQ(lowonly.size(), 2u);
    for (const auto &pc : lowonly) {
        if (pc.ms == 10) {
            EXPECT_DOUBLE_EQ(pc.p, 0.0);
            EXPECT_DOUBLE_EQ(pc.n, 20.0);
        }
    }
    for (const auto &pc : all) {
        if (pc.ms == 10) {
            EXPECT_NEAR(pc.p, 10.0 / 30.0, 1e-12);
        }
    }
    EXPECT_DOUBLE_EQ(shortest_reliable(lowonly, 0.95, 0.80), 100.0);
}

TEST(ClockDiag, TwoLevel)
{
    const double hi = 4.4e9, lo = 4.4e9 * kLowLevelRatio;
    EXPECT_DOUBLE_EQ(high_ms_two_level(10, hi, hi, lo), 10.0);
    EXPECT_DOUBLE_EQ(high_ms_two_level(10, lo, hi, lo), 0.0);
    EXPECT_NEAR(high_ms_two_level(10, 0.5 * (hi + lo), hi, lo), 5.0, 1e-9);
    EXPECT_DOUBLE_EQ(high_ms_two_level(10, 1.1 * hi, hi, lo), 10.0);
    EXPECT_DOUBLE_EQ(high_ms_two_level(10, 0.5 * lo, hi, lo), 0.0);
    EXPECT_TRUE(std::isnan(high_ms_two_level(10, kNaN, hi, lo)));
}

TEST(ClockDiag, LogRatio)
{
    EXPECT_NEAR(log_ratio_of_medians({2, 2, 2}, {1, 1, 1}), std::log(2.0), 1e-12);
    EXPECT_NEAR(log_ratio_of_medians({1, 3, 2}, {2}), 0.0, 1e-12);
    EXPECT_TRUE(std::isnan(log_ratio_of_medians({}, {1})));
    EXPECT_TRUE(std::isnan(log_ratio_of_medians({1}, {})));
    EXPECT_DOUBLE_EQ(quantile_nr({5, 1, 4, 2, 3}, 0.5), 3.0);
    EXPECT_DOUBLE_EQ(quantile_nr({5, 1, 4, 2, 3}, 0.99), 5.0);
    EXPECT_DOUBLE_EQ(quantile_nr({5, 1, 4, 2, 3}, 0.2), 1.0);
    EXPECT_DOUBLE_EQ(quantile_nr({5, 1, 4, 2, 3}, 0.21), 2.0);
    EXPECT_TRUE(std::isnan(quantile_nr({}, 0.5)));
}

// ---- 29-36: summaries, formatters, session
// ----------------------------------------------------------

proc_row prow(const std::string &cond, std::uint64_t n, const std::string &id, int bt,
              double fr_ref, double fr_std, bool accepted, std::uint64_t unit, int logical)
{
    proc_row p;
    p.unit = unit;
    p.cond = cond;
    p.where = placement::before_make;
    p.pause_ms = 10;
    p.n = n;
    p.band = band(n);
    p.id = id;
    p.batch_try = bt;
    p.logical = logical;
    p.f_ratio_ref = fr_ref;
    p.f_ratio_std = fr_std;
    p.ns_ratio_ref = 1.0;
    p.ns_ratio_std = 1.0;
    p.accepted = accepted;
    p.round_ok = true;
    p.rec.b.m = 8;
    p.rec.b.ticks = 8000;
    p.rec.b.frequency_hz = 4.4e9 * fr_ref;
    p.rec.build_wall_us = 20e3;
    if (!within(fr_ref, 1.0, 0.02)) {
        p.flags_ref |= kFlagFrequency;
    }
    if (!within(fr_std, 1.0, 0.02)) {
        p.flags_std |= kFlagFrequency;
    }
    return p;
}

const summary_row *find_row(const std::vector<summary_row> &rows, const std::string &table,
                            const std::string &cond, const std::string &normaliser, double thr,
                            const std::string &stat, int band_ = -1, const std::string &id = "NA")
{
    for (const auto &r : rows) {
        if (r.key.table == table && r.key.cond == cond && r.key.normaliser == normaliser &&
            (std::isnan(thr) ? std::isnan(r.key.threshold) : r.key.threshold == thr) &&
            r.stat == stat && r.key.band == band_ && r.key.id == id && r.key.n == 0) {
            return &r;
        }
    }
    return nullptr;
}

TEST(ClockDiag, ProcSummaryUsesOwnRef)
{
    config cfg = as_run_config();
    cfg.bootstrap_reps = 200;
    session_data d;
    // Every first try within 2% of its own ref and 5% off std_open.
    for (std::uint64_t u = 0; u < 3; ++u) {
        for (int i = 0; i < 10; ++i) {
            d.proc.push_back(
                prow("p10_make", 64, i % 2 == 0 ? "plan" : "twin", 0, 1.0, 0.95, true, u, i));
        }
    }
    std::vector<summary_row> rows;
    summarise_proc(cfg, d, rows);
    const summary_row *own = find_row(rows, "proc_first_try", "p10_make", "ref", 0.02, "flag2");
    const summary_row *std = find_row(rows, "proc_first_try", "p10_make", "std", 0.02, "flag2");
    ASSERT_NE(own, nullptr);
    ASSERT_NE(std, nullptr);
    EXPECT_DOUBLE_EQ(own->value, 0.0);
    EXPECT_DOUBLE_EQ(std->value, 1.0);
    EXPECT_EQ(own->s.clusters, 3);
    EXPECT_DOUBLE_EQ(own->count, 30.0);
    const summary_row *wider = find_row(rows, "proc_first_try", "p10_make", "std", 0.06, "flag2");
    ASSERT_NE(wider, nullptr);
    EXPECT_DOUBLE_EQ(wider->value, 0.0);
}

TEST(ClockDiag, VoidBLogical)
{
    std::vector<logical_batch> lbs(4);
    lbs[0].accepted = true;
    lbs[1].accepted = true;
    lbs[2].accepted = false;
    lbs[3].accepted = true;
    EXPECT_DOUBLE_EQ(void_b(lbs), 0.25);
    EXPECT_TRUE(std::isnan(void_b({})));
    // In the session data, logical batches are one per (unit, logical), re-runs folded in.
    config cfg = as_run_config();
    cfg.bootstrap_reps = 100;
    session_data d;
    d.proc.push_back(prow("control", 64, "plan", 0, 0.9, 0.9, false, 1, 0));
    d.proc.push_back(prow("control", 64, "plan", 1, 1.0, 1.0, true, 1, 0));
    d.proc.push_back(prow("control", 64, "twin", 0, 0.9, 0.9, false, 1, 1));
    for (int t = 1; t < 4; ++t) {
        d.proc.push_back(prow("control", 64, "twin", t, 0.9, 0.9, false, 1, 1));
    }
    std::vector<summary_row> rows;
    summarise_proc(cfg, d, rows);
    const summary_row *vb = find_row(rows, "proc_void_b", "control", "NA", kNaN, "void_b");
    ASSERT_NE(vb, nullptr);
    EXPECT_DOUBLE_EQ(vb->value, 0.5);
    EXPECT_DOUBLE_EQ(vb->count, 2.0);
    const summary_row *rescue = find_row(rows, "proc_rescue", "control", "NA", kNaN, "rescue");
    ASSERT_NE(rescue, nullptr);
    EXPECT_DOUBLE_EQ(rescue->value, 0.5);
}

TEST(ClockDiag, ReplayLooser)
{
    logical_batch lb;
    lb.tries = {{0.97, kFlagFrequency},
                {0.976, kFlagFrequency},
                {0.96, kFlagFrequency},
                {0.95, kFlagFrequency}};
    lb.accepted = false;
    EXPECT_EQ(replay_after_reruns(lb, 0.02), 1);
    EXPECT_EQ(replay_after_reruns(lb, 0.03), 0);
    EXPECT_EQ(replay_after_reruns(lb, 0.025), 0);
    EXPECT_EQ(replay_after_reruns(lb, 0.015), -1);
    // Another flag on a try is not rescued by a looser flag 2.
    logical_batch other;
    other.tries = {{0.97, kFlagFrequency | kFlagContext},
                   {0.961, kFlagFrequency},
                   {0.961, kFlagFrequency},
                   {0.961, kFlagFrequency}};
    EXPECT_EQ(replay_after_reruns(other, 0.03), 1);
    EXPECT_EQ(replay_after_reruns(other, 0.04), 0);
    logical_batch ok;
    ok.tries = {{1.0, 0}};
    ok.accepted = true;
    EXPECT_EQ(replay_after_reruns(ok, 0.02), 0);
    EXPECT_EQ(replay_after_reruns(ok, 0.08), 0);
}

TEST(ClockDiag, AddedCost)
{
    EXPECT_EQ(kAaBatches, 69u * 31u * 3u);
    EXPECT_NEAR(added_seconds(50), 320.85, 1e-9);
    EXPECT_NEAR(added_seconds(10), 64.17, 1e-9);
    EXPECT_NEAR(added_seconds(1000) / 3600, 1.7825, 1e-4);
    EXPECT_NEAR(added_seconds(10, 100), 1.0, 1e-12);
}

std::size_t tabs(const std::string &s)
{
    return static_cast<std::size_t>(std::count(s.begin(), s.end(), '\t'));
}

TEST(ClockDiag, FormattersMatchHeaders)
{
    const std::vector<std::pair<std::string, std::string>> pairs{
        {proc_row::header(), proc_row{}.format()},
        {round_row::header(), round_row{}.format()},
        {trace_row::header(), trace_row{}.format()},
        {trial_row::header(), trial_row{}.format()},
        {ref_row::header(), ref_row{}.format()},
        {subunit_row::header(), subunit_row{}.format()},
        {context_row::header(), context_row{}.format()},
        {summary_row::header(), summary_row{}.format()},
    };
    for (const auto &p : pairs) {
        EXPECT_GT(tabs(p.first), 5u) << p.first;
        EXPECT_EQ(tabs(p.first), tabs(p.second)) << p.first;
        EXPECT_EQ(p.first.find("NA"), std::string::npos) << p.first;
        EXPECT_EQ(p.second.find('\n'), std::string::npos);
    }
    EXPECT_EQ(trial_row::header().substr(0, 11), "unit\tphase\t");
    EXPECT_NE(subunit_row::header().find("\tflagged_after_reruns\tsentinel_flagged\t"),
              std::string::npos);
    EXPECT_NE(context_row::header().find("instant_amperage_ma"), std::string::npos);
    EXPECT_EQ(fmt(kNaN), "NA");
    EXPECT_EQ(fmt(1.5, 2), "1.50");
    // Every config line is key<TAB>value with a non-empty key.
    const config cfg = as_run_config();
    const schedule s = build_schedule(cfg);
    const auto lines = config_lines(cfg, s, estimate_seconds(cfg, s));
    EXPECT_GT(lines.size(), 20u);
    for (const auto &kv : lines) {
        EXPECT_FALSE(kv.first.empty());
        EXPECT_EQ(kv.first.find('\t'), std::string::npos);
        EXPECT_EQ(kv.second.find('\n'), std::string::npos);
    }
}

TEST(ClockDiag, Lag1)
{
    const lag1_result r = lag1_shares({true, true, false, false, true, false});
    EXPECT_EQ(r.n_after_flag, 3);
    EXPECT_EQ(r.n_after_clean, 2);
    EXPECT_NEAR(r.after_flag, 1.0 / 3.0, 1e-12);
    EXPECT_NEAR(r.after_clean, 0.5, 1e-12);
    const lag1_result e = lag1_shares({});
    EXPECT_TRUE(std::isnan(e.after_flag));
}

TEST(ClockDiag, PreState)
{
    EXPECT_EQ(classify_pre({0.94, 0.93}, {false, false}), pre_state::low);
    EXPECT_EQ(classify_pre({1.0, 0.99}, {false, false}), pre_state::high);
    EXPECT_EQ(classify_pre({1.0, 0.93}, {false, false}), pre_state::mid);
    EXPECT_EQ(classify_pre({0.96, 0.96}, {false, false}), pre_state::mid);
    EXPECT_EQ(classify_pre({0.94, 0.93}, {false, true}), pre_state::offp);
    // Only the last two tail batches count.
    EXPECT_EQ(classify_pre({1.0, 1.0, 0.92, 0.93}, {true, false, false, false}), pre_state::low);
    EXPECT_EQ(classify_pre({0.92}, {false}), pre_state::mid);
}

TEST(ClockDiag, GuardStillRunsClosing)
{
    // A tiny session on two synthetic train lengths. R0 and R1 take about 0.5 s of fake time and
    // phase 1 about 1.5 s (four trials with a 200 ms spin), so a guard of 1 s fires during phase
    // 1: phase 2 is skipped, and R2 and the final context sample still run.
    const length_table t = synthetic("64\tpow2\ttrain\t6\n1024\tpow2\ttrain\t10\n");
    config cfg = smoke_config();
    cfg.spin_traces = {{pause_kind::none, 0, 1024, 4}, {pause_kind::spin, 200, 1024, 4}};
    cfg.sliced_traces.clear();
    cfg.sleep_traces = {{pause_kind::sleep, 2, 1024, 2}};
    cfg.anchor_traces.clear();
    cfg.conds = {cond_spec{"control", placement::none, pause_kind::none, 0, {64}},
                 cond_spec{"p10_make", placement::before_make, pause_kind::spin, 10, {64}}};
    cfg.guard_s = 1.0;
    cfg.bootstrap_reps = 100;
    const schedule s = build_schedule(cfg);
    fake f;
    env e = make_env(f);
    const std::uint64_t t0 = f.t;
    const train_check tc = check_train_only(t, timed_lengths(cfg));
    ASSERT_TRUE(tc.ok) << tc.why;
    const registry reg(tc, [&](std::uint64_t n) {
        return fake_factory(f, n == kSentinelN ? "sentinel" : "w", n == kSentinelN ? 1750 : 200);
    });
    int std_calls = 0, flushes = 0;
    session_hooks h;
    h.std_ref = [&](candidate &c, ref::SplitMix64 &, int count, double warm_s) {
        ++std_calls;
        e.spin(warm_s);
        if (c.m == 0) {
            c.m = 64;
        }
        sentinel_preflight sp;
        sp.ok = true;
        sp.ref = reference{f.f_lo, 1750, c.m};
        for (int i = 0; i < count; ++i) {
            batch b;
            b.m = c.m;
            b.cycles = b.pcycles = 500000;
            b.frequency_hz = f.f_lo;
            b.ticks = 112000;
            sp.batches.push_back(b);
        }
        return sp;
    };
    h.context = [](context_row &r) { r.load1 = 1.0; };
    h.flush = [&](const session_data &) { ++flushes; };
    h.say = [](const std::string &) {};
    session_data d;
    const session_result r = run_session(e, cfg, s, reg, h, t0, d);
    EXPECT_EQ(r.exit, 0);
    EXPECT_TRUE(r.stopped_early);
    EXPECT_TRUE(d.stopped_early);
    EXPECT_EQ(std_calls, 2); // std_open and std_close
    EXPECT_LT(d.phase1_units_done, s.phase1.size());
    EXPECT_EQ(d.phase2_units_done, 0u);
    bool close_std = false, close_ref = false;
    for (const auto &rs : d.ref_summaries) {
        close_std = close_std || (rs.phase == "close" && rs.id == "std");
        close_ref = close_ref || (rs.phase == "close" && rs.id == "p10_make");
    }
    EXPECT_TRUE(close_std);
    EXPECT_TRUE(close_ref);
    ASSERT_FALSE(d.context.empty());
    EXPECT_EQ(d.context.front().phase, "S");
    EXPECT_EQ(d.context.back().phase, "E");
    for (const auto &tr : d.trials) {
        EXPECT_EQ(tr.phase, 1);
    }
    EXPECT_GT(flushes, 0);
    // The summaries and the digest run on the partial data.
    const std::vector<summary_row> rows = summarise(cfg, d);
    EXPECT_FALSE(rows.empty());
    const std::vector<std::string> dg = digest(cfg, d, rows);
    bool caveat = false;
    for (const auto &line : dg) {
        caveat = caveat || line.find("diagnostic only, no pass/fail, no coverage verdict") !=
                               std::string::npos;
    }
    EXPECT_TRUE(caveat);
    // An R0 failure exits 1 before any data.
    session_hooks h2 = h;
    h2.std_ref = [](candidate &, ref::SplitMix64 &, int, double) { return sentinel_preflight{}; };
    session_data d2;
    const session_result r2 = run_session(e, cfg, s, reg, h2, f.t, d2);
    EXPECT_EQ(r2.exit, 1);
    EXPECT_TRUE(d2.trials.empty());
    EXPECT_TRUE(d2.proc.empty());
}

// ---- 37-41: the session wiring, the trace's time axis, the trace summaries, releases
// ------------------------------------------------------------------------------------

TEST(ClockDiag, SubunitJudgesAgainstItsOwnRef)
{
    // The sub-unit is judged against judge_ref; std_ref feeds the flags_std columns only. The
    // fake runs at the low level, which is the fixture's judge frequency, and every sentinel
    // takes 1000 ns.
    auto run = [](sub_fixture &x, const reference &judge, const reference &std_ref) {
        ref::SplitMix64 rng(9);
        subunit_spec spec;
        spec.unit = 7;
        spec.cond = "test";
        spec.n = 64;
        spec.rounds = 2;
        return run_proc_subunit(x.e, x.cands, x.sentinel, judge, std_ref, as_run_session(), rng,
                                spec, 0, x.proc, x.rounds);
    };
    {
        // On judge_ref in time and frequency; 9% off std_ref in both.
        sub_fixture x;
        const reference std_ref{4.4e9, 1100.0, 64};
        const subunit_result r = run(x, x.ref, std_ref);
        EXPECT_EQ(r.rounds_done, 2);
        EXPECT_EQ(r.round_reruns, 0);
        EXPECT_EQ(r.batch_reruns, 0);
        ASSERT_EQ(x.rounds.size(), 2u);
        for (const auto &rr : x.rounds) {
            EXPECT_TRUE(rr.round_ok);
            EXPECT_FALSE(rr.flag6);
        }
        ASSERT_EQ(x.proc.size(), 6u);
        for (const auto &p : x.proc) {
            EXPECT_EQ(p.flags_ref, 0u) << p.id;
            EXPECT_TRUE(p.accepted);
            EXPECT_NE(p.flags_std & kFlagFrequency, 0u) << p.id;
            EXPECT_DOUBLE_EQ(p.f_ratio_ref, 1.0);
            EXPECT_NEAR(p.f_ratio_std, kLowLevelRatio, 1e-12);
            if (p.id == "sentinel") {
                EXPECT_DOUBLE_EQ(p.ns_ratio_ref, 1.0);
                EXPECT_NEAR(p.ns_ratio_std, 1000.0 / 1100.0, 1e-12);
            }
        }
    }
    {
        // The same frequency, 10% off std_ref in time: flag 6 against std only.
        sub_fixture x;
        const reference std_ref{x.ref.frequency_hz, 1100.0, 64};
        const subunit_result r = run(x, x.ref, std_ref);
        EXPECT_EQ(r.rounds_done, 2);
        EXPECT_EQ(r.round_reruns, 0);
        for (const auto &p : x.proc) {
            EXPECT_EQ(p.flags_ref, 0u) << p.id;
            if (p.id == "sentinel") {
                EXPECT_NE(p.flags_std & kFlagSentinel, 0u);
                EXPECT_EQ(p.f6_cause, "none");
            } else {
                EXPECT_EQ(p.flags_std, 0u);
            }
        }
    }
    {
        // 10% off judge_ref in time and on std_ref: every round try carries flag 6 (time) and the
        // sub-unit is abandoned, though the sentinel matches std_ref.
        sub_fixture x;
        const reference judge{x.ref.frequency_hz, 1100.0, 64};
        const subunit_result r = run(x, judge, x.ref);
        EXPECT_TRUE(r.abandoned);
        EXPECT_EQ(r.rounds_done, 0);
        ASSERT_EQ(x.rounds.size(), 4u);
        for (const auto &rr : x.rounds) {
            EXPECT_TRUE(rr.flag6);
            EXPECT_EQ(rr.f6_cause, "time");
        }
        for (const auto &p : x.proc) {
            if (p.id == "sentinel") {
                EXPECT_NE(p.flags_ref & kFlagSentinel, 0u);
                EXPECT_EQ(p.flags_std & kFlagSentinel, 0u);
            }
        }
    }
}

// A small session on the fake with a control and one pause condition on length 64: one trace
// trial, two sub-units, the references; no guard stop.
struct small_session {
    fake f;
    env e;
    config cfg;
    int std_calls = 0;
    small_session() : e(make_env(f))
    {
        cfg = smoke_config();
        cfg.spin_traces = {{pause_kind::none, 0, 1024, 1}};
        cfg.sliced_traces.clear();
        cfg.sleep_traces.clear();
        cfg.anchor_traces = {{pause_kind::none, 0, 1024, 1}};
        cfg.conds = {cond_spec{"control", placement::none, pause_kind::none, 0, {64}},
                     cond_spec{"p10_make", placement::before_make, pause_kind::spin, 10, {64}}};
        cfg.subunit_rounds = {2};
        cfg.guard_s = 1e9;
        cfg.bootstrap_reps = 100;
    }
    session_result run(session_data &d)
    {
        const length_table t = synthetic("64\tpow2\ttrain\t6\n1024\tpow2\ttrain\t10\n");
        const schedule s = build_schedule(cfg);
        const train_check tc = check_train_only(t, timed_lengths(cfg));
        EXPECT_TRUE(tc.ok) << tc.why;
        const registry reg(tc, [this](std::uint64_t n) {
            return fake_factory(f, n == kSentinelN ? "sentinel" : "w",
                                n == kSentinelN ? 1750 : 200);
        });
        session_hooks h;
        // std_open and std_close as fcp_aa takes them: the low level, and no instance made.
        h.std_ref = [this](candidate &c, ref::SplitMix64 &, int count, double warm_s) {
            ++std_calls;
            e.spin(warm_s);
            if (c.m == 0) {
                c.m = 64;
            }
            sentinel_preflight sp;
            sp.ok = true;
            sp.ref = reference{f.f_lo, 1750, c.m};
            for (int i = 0; i < count; ++i) {
                batch b;
                b.m = c.m;
                b.cycles = b.pcycles = 500000;
                b.frequency_hz = f.f_lo;
                b.ticks = 112000;
                sp.batches.push_back(b);
            }
            return sp;
        };
        h.context = [](context_row &r) { r.load1 = 1.0; };
        h.say = [](const std::string &) {};
        return run_session(e, cfg, s, reg, h, f.t, d);
    }
};

TEST(ClockDiag, SessionWiresPausesAndRefs)
{
    small_session ss;
    session_data d;
    const session_result r = ss.run(d);
    ASSERT_EQ(r.exit, 0);
    EXPECT_FALSE(r.stopped_early);
    EXPECT_EQ(ss.std_calls, 2);
    // Every R1 and R2 batch of p10_make is built with its pause before make; R1's median of the
    // accepted batches becomes the condition's judge.
    std::vector<double> f_open, ns_open;
    int open_rows = 0, close_rows = 0;
    for (const auto &rr : d.refs) {
        if (rr.ref != "p10_make") {
            continue;
        }
        (rr.phase == "open" ? open_rows : close_rows) += 1;
        EXPECT_TRUE(rr.stamps);
        EXPECT_EQ(rr.where, placement::before_make);
        EXPECT_EQ(rr.kind, pause_kind::spin);
        EXPECT_NEAR(rr.rec.pause_actual_us, 10e3, 1.0) << rr.phase;
        if (rr.phase == "open" && rr.accepted) {
            f_open.push_back(rr.rec.b.frequency_hz);
            ns_open.push_back(rr.ns_per_call);
        }
    }
    EXPECT_EQ(open_rows, ss.cfg.ref_batches);
    EXPECT_EQ(close_rows, ss.cfg.ref_batches);
    ASSERT_FALSE(f_open.empty());
    ASSERT_EQ(d.cond_refs.size(), 2u);
    EXPECT_DOUBLE_EQ(d.cond_refs[1].frequency_hz, median(f_open));
    EXPECT_DOUBLE_EQ(d.cond_refs[1].sentinel_ns, median(ns_open));
    // After a 10 ms spin the fake runs high, so the condition's judge is not std_open.
    EXPECT_DOUBLE_EQ(d.cond_refs[1].frequency_hz, ss.f.f_hi);
    EXPECT_DOUBLE_EQ(d.std_open.frequency_hz, ss.f.f_lo);
    EXPECT_DOUBLE_EQ(d.cond_refs[0].frequency_hz, d.std_open.frequency_hz);
    int p10 = 0, control = 0;
    for (const auto &p : d.proc) {
        if (p.cond == "p10_make") {
            ++p10;
            EXPECT_EQ(p.where, placement::before_make);
            EXPECT_DOUBLE_EQ(p.pause_ms, 10.0);
            EXPECT_NEAR(p.rec.pause_actual_us, 10e3, 1.0);
            EXPECT_DOUBLE_EQ(p.f_ratio_ref, p.rec.b.frequency_hz / d.cond_refs[1].frequency_hz);
            EXPECT_DOUBLE_EQ(p.f_ratio_std, p.rec.b.frequency_hz / d.std_open.frequency_hz);
            EXPECT_EQ(p.flags_ref, 0u) << p.id; // judged against its own reference: all clean
            if (p.id == "sentinel") {
                EXPECT_DOUBLE_EQ(p.ns_ratio_ref, p.ns_per_call / d.cond_refs[1].sentinel_ns);
            }
        } else if (p.cond == "control") {
            ++control;
            EXPECT_EQ(p.where, placement::none);
            EXPECT_TRUE(std::isnan(p.rec.pause_actual_us));
            EXPECT_DOUBLE_EQ(p.f_ratio_ref, p.f_ratio_std);
        }
    }
    EXPECT_GT(p10, 0);
    EXPECT_GT(control, 0);
}

TEST(ClockDiag, TraceTimeSincePause)
{
    // The fake's clock moves only with calls, spins and sleeps, so the time since the pause is
    // exact: 0 at the first segment, then the work done before each segment.
    const config cfg = trace_cfg();
    fake f;
    env e = make_env(f);
    ref::SplitMix64 rng(2);
    std::vector<trace_row> rows;
    trial_spec spec{11, 1, pause_kind::spin, 100, 1024, 0, 64};
    const trial_row t =
        run_trace_trial(e, fake_factory(f, "w", 1750), rng, spec, f.f_hi, cfg, 0, rows);
    const trace_row *pause = nullptr;
    std::vector<const trace_row *> trace;
    for (const auto &r : rows) {
        if (r.part == trace_part::pause) {
            pause = &r;
        } else if (r.part == trace_part::trace) {
            trace.push_back(&r);
        }
    }
    ASSERT_NE(pause, nullptr);
    ASSERT_GE(trace.size(), 2u);
    EXPECT_NEAR(pause->wall_us, 100e3, 1e-6);
    EXPECT_NEAR(pause->since_pause_us, -100e3, 1e-6); // it starts 100 ms before the pause ends
    EXPECT_NEAR(trace[0]->since_pause_us, 0.0, 1e-9);
    for (const trace_row *r : trace) {
        EXPECT_NEAR(r->since_pause_us, r->work_since_pause_us, 1e-6);
        EXPECT_NEAR(r->wall_us, static_cast<double>(r->b.ticks) / 1e3, 1e-6);
    }
    for (const auto &r : rows) {
        if (r.part == trace_part::tail) {
            EXPECT_LE(r.since_pause_us, -100e3);
        }
    }
    EXPECT_FALSE(t.censored);
    EXPECT_NEAR(t.onset_us, t.onset_work_us, 1e-6);
    EXPECT_GT(t.onset_us, 4e3);
    EXPECT_LT(t.onset_us, 6e3);
}

const summary_row *find_trace_row(const std::vector<summary_row> &rows, const std::string &table,
                                  const std::string &stat, std::uint64_t n, double pause_ms,
                                  const std::string &pre = "NA", const std::string &id = "NA")
{
    for (const auto &r : rows) {
        if (r.key.table == table && r.stat == stat && r.key.n == n &&
            (std::isnan(pause_ms) ? std::isnan(r.key.pause_ms) : r.key.pause_ms == pause_ms) &&
            r.key.pre == pre && r.key.id == id) {
            return &r;
        }
    }
    return nullptr;
}

trace_row seg_row(std::uint64_t unit, int seg, double since_us, double work_us, double f,
                  std::uint64_t m)
{
    trace_row r;
    r.unit = unit;
    r.part = trace_part::trace;
    r.seg = seg;
    r.since_pause_us = since_us;
    r.work_since_pause_us = work_us;
    r.b.m = m;
    r.b.frequency_hz = f;
    r.b.cycles = r.b.pcycles = 1000;
    r.b.instructions = 2000;
    r.b.counters_ok = true;
    r.ns_per_call = 1750;
    return r;
}

TEST(ClockDiag, SummariseTracesPinsNumbers)
{
    config cfg = as_run_config();
    cfg.bootstrap_reps = 0;
    const double f_ref = 4.4e9;
    {
        // The pick reads pre-low trials only. Pre-low: P 0 and 10 read low, P 20 reads high in
        // 25 of 30, P 50 and 100 in all 30, so the pick is 50 ms. 200 high-pre-state trials at P
        // 20 that read high would move it to 20 ms; the labelled all-trials line shows that.
        session_data d;
        d.std_open = reference{f_ref, 1750, 64};
        long blk = 0;
        auto add = [&](double ms, bool high, pre_state pre) {
            trial_row t = first_trial(ms, high, pre, blk++);
            t.unit = static_cast<std::uint64_t>(d.trials.size());
            d.trials.push_back(t);
        };
        for (double ms : {0.0, 10.0, 20.0, 50.0, 100.0}) {
            for (int i = 0; i < 30; ++i) {
                add(ms, ms >= 50 || (ms == 20 && i < 25), pre_state::low);
            }
        }
        for (int i = 0; i < 200; ++i) {
            add(20, true, pre_state::high);
        }
        std::vector<summary_row> rows;
        summarise_traces(cfg, d, rows);
        const summary_row *pick =
            find_trace_row(rows, "pick", "pick_ms", 1024, kNaN, "low", "pick");
        const summary_row *all =
            find_trace_row(rows, "pick", "pick_ms", 1024, kNaN, "all", "labelled");
        ASSERT_NE(pick, nullptr);
        ASSERT_NE(all, nullptr);
        EXPECT_DOUBLE_EQ(pick->value, 50.0);
        EXPECT_DOUBLE_EQ(all->value, 20.0);
        const std::vector<std::string> dg = digest(cfg, d, rows);
        bool pick_line = false;
        for (const auto &line : dg) {
            pick_line = pick_line || (line.rfind("Q1 pick", 0) == 0 &&
                                      line.find("): 50 ms") != std::string::npos);
        }
        EXPECT_TRUE(pick_line);
    }
    {
        // Bins by wall time since the pause and by work done differ: the second segment starts
        // 3 ms after the pause but after 0.3 ms of work.
        session_data d;
        d.std_open = reference{f_ref, 1750, 64};
        trial_row t = first_trial(10, true, pre_state::low, 0);
        t.unit = 5;
        t.m_probe = 64;
        d.trials.push_back(t);
        d.trace.push_back(seg_row(5, 0, 100, 0, f_ref, 64));
        d.trace.push_back(seg_row(5, 1, 3000, 300, f_ref, 64));
        std::vector<summary_row> rows;
        summarise_traces(cfg, d, rows);
        auto bin_count = [&](const char *basis, double lo) {
            for (const auto &r : rows) {
                if (r.key.table == "bins" && r.stat == "within" && r.key.pre == "all" &&
                    r.key.bin_basis == basis && r.key.bin_lo_ms == lo && r.key.n == 1024) {
                    return r.count;
                }
            }
            return 0.0;
        };
        EXPECT_DOUBLE_EQ(bin_count("wall", 0), 1.0);
        EXPECT_DOUBLE_EQ(bin_count("wall", 2), 1.0);
        EXPECT_DOUBLE_EQ(bin_count("wall", 0.25), 0.0);
        EXPECT_DOUBLE_EQ(bin_count("work", 0), 1.0);
        EXPECT_DOUBLE_EQ(bin_count("work", 0.25), 1.0);
        EXPECT_DOUBLE_EQ(bin_count("work", 2), 0.0);
    }
    {
        // f_hi_emp 3% above f_ref: a first batch at 1.03 f_ref is within 2% of f_hi_emp only.
        session_data d;
        d.std_open = reference{f_ref, 1750, 64};
        for (int i = 0; i < 3; ++i) {
            trial_row t = first_trial(500, true, pre_state::low, i);
            t.unit = static_cast<std::uint64_t>(i);
            t.first_ratio = 1.03;
            d.trials.push_back(t);
        }
        EXPECT_NEAR(f_hi_emp(cfg, d), 1.03 * f_ref, 1.0);
        std::vector<summary_row> rows;
        summarise_traces(cfg, d, rows);
        auto within_share = [&](const char *norm) {
            for (const auto &r : rows) {
                if (r.key.table == "first_batch" && r.stat == "within" && r.key.pre == "all" &&
                    r.key.normaliser == norm && r.key.threshold == 0.02 && r.key.pause_ms == 500) {
                    return r.value;
                }
            }
            return kNaN;
        };
        EXPECT_DOUBLE_EQ(within_share("f_ref"), 0.0);
        EXPECT_DOUBLE_EQ(within_share("f_hi_emp"), 1.0);
    }
    {
        // Q2's call index: one m = 1 trial whose calls read 1.00, 0.99, 0.98 and 0.97 of f_ref.
        session_data d;
        d.std_open = reference{f_ref, 1750, 64};
        trial_row t = first_trial(10, true, pre_state::low, 0);
        t.n = 1048576;
        t.m_probe = 1;
        t.unit = 9;
        d.trials.push_back(t);
        const double ratios[] = {1.0, 0.99, 0.98, 0.97};
        for (int c = 0; c < 4; ++c) {
            d.trace.push_back(seg_row(9, c, 12.6e3 * c, 12.6e3 * c, ratios[c] * f_ref, 1));
        }
        std::vector<summary_row> rows;
        summarise_traces(cfg, d, rows);
        for (int c = 0; c < 4; ++c) {
            const summary_row *r = find_trace_row(rows, "call_index", "ratio_median", 1048576, 10,
                                                  "NA", "call" + std::to_string(c));
            ASSERT_NE(r, nullptr) << c;
            EXPECT_NEAR(r->value, ratios[c], 1e-12) << c;
        }
    }
}

TEST(ClockDiag, EveryInstanceIsReleased)
{
    const config cfg = trace_cfg();
    for (pause_kind k :
         {pause_kind::none, pause_kind::spin, pause_kind::sleep, pause_kind::spin_sliced}) {
        fake f;
        env e = make_env(f);
        ref::SplitMix64 rng(2);
        std::vector<trace_row> rows;
        trial_spec spec{11, 1, k, k == pause_kind::none ? 0.0 : 20.0, 1024, 0, 64};
        run_trace_trial(e, fake_factory(f, "w", 1750), rng, spec, f.f_hi, cfg, 0, rows);
        EXPECT_EQ(f.makes, 1) << name(k);
        EXPECT_EQ(f.releases, 1) << name(k);
    }
    {
        fake f;
        env e = make_env(f);
        ref::SplitMix64 rng(2);
        f.high_work_ns = 0; // never within 2% of f_hi: the reset runs to its cap
        const reset_result r = adaptive_reset(e, fake_factory(f, "s", 1750), rng, 64, f.f_hi,
                                              reset_params{0.05, 0.05, 0.3, 0.02});
        EXPECT_FALSE(r.ok);
        EXPECT_EQ(f.makes, 1);
        EXPECT_EQ(f.releases, 1);
    }
    {
        sub_fixture x;
        x.f.busy_rate = [](int k) { return k <= 2 ? 2.0 : 0.0; }; // one round re-run
        x.run(2);
        EXPECT_GT(x.f.makes, 6);
        EXPECT_EQ(x.f.makes, x.f.releases);
    }
    {
        fake f;
        env e = make_env(f);
        candidate s{"sentinel", fake_factory(f, "sentinel", 1000), 64};
        ref::SplitMix64 rng(4);
        run_proc_reference(e, s, rng, pause_spec{pause_kind::spin, 10, placement::before_make},
                           as_run_session(), 5, 0.1);
        EXPECT_EQ(f.makes, 5);
        EXPECT_EQ(f.releases, 5);
    }
    {
        small_session ss;
        session_data d;
        ASSERT_EQ(ss.run(d).exit, 0);
        EXPECT_GT(ss.f.makes, 20);
        EXPECT_EQ(ss.f.makes, ss.f.releases);
    }
}

// ---- 42-48: review fixes: the pick's reachable cells, cautions, cadence, sliced counts, output
// files and the start line
// ------------------------------------------------------------------------------------------------

bool has_line(const std::vector<std::string> &lines, const std::string &needle)
{
    return std::any_of(lines.begin(), lines.end(),
                       [&](const std::string &l) { return l.find(needle) != std::string::npos; });
}

const std::string *line_with(const std::vector<std::string> &lines, const std::string &a,
                             const std::string &b)
{
    for (const auto &l : lines) {
        if (l.find(a) != std::string::npos && l.find(b) != std::string::npos) {
            return &l;
        }
    }
    return nullptr;
}

TEST(ClockDiag, PickFloorShowsCellsThatCannotPass)
{
    EXPECT_NEAR(best_lo(pick_cell{10, 1.0, kNaN, 30, 30, 1}), wilson(30, 30).lo, 1e-12);
    EXPECT_NEAR(best_lo(pick_cell{10, 0.2, kNaN, 18, 9, 2}), wilson(9, 9).lo, 1e-12);
    EXPECT_NEAR(best_lo(pick_cell{10, 1.0, kNaN, 18}), wilson(18, 18).lo, 1e-12); // n_eff NaN: n
    // 16 is the smallest whole n_eff whose perfect share clears 0.80.
    EXPECT_LT(best_lo(pick_cell{0, 1, kNaN, 15, 15}), 0.80);
    EXPECT_GE(best_lo(pick_cell{0, 1, kNaN, 16, 16}), 0.80);
    std::vector<pick_cell> cells{{0, 0, 0, 30, 30},
                                 {10, 1, 0.7, 12, 12},
                                 {20, 1, 0.6, 6, 6},
                                 {50, 1, 0.7, 12, 12},
                                 {100, 1, 0.82, 18, 18}};
    EXPECT_DOUBLE_EQ(pick_floor(cells, 0.80), 100.0);
    cells.push_back({200, 1, 0.6, 6, 6}); // the longest cannot pass: no floor
    EXPECT_TRUE(std::isnan(pick_floor(cells, 0.80)));
    EXPECT_TRUE(std::isnan(pick_floor({}, 0.80)));

    // Perfect data: every paused first batch high, every P = 0 batch low, each trial in its own
    // block (so no cell's deff exceeds 1).
    auto perfect = [](const config &cfg) {
        session_data d;
        d.std_open = reference{4.4e9, 1750, 64};
        long blk = 0;
        for (const trace_cell &c : cfg.spin_traces) {
            for (int r = 0; r < c.reps; ++r) {
                trial_row t = first_trial(c.ms, c.ms > 0, pre_state::low, blk++);
                t.n = c.n;
                t.unit = static_cast<std::uint64_t>(d.trials.size());
                d.trials.push_back(t);
            }
        }
        return d;
    };

    // At the default rep counts (24 trials per pause for 16384 and band 3) every workload's pick
    // can reach the bound, so perfect data gives each the same floor as 1024.
    {
        config cfg = as_run_config();
        cfg.bootstrap_reps = 0;
        const session_data d = perfect(cfg);
        const std::vector<pick_cell> c16 = pick_cells(d.trials, 16384, true, 0.02, 0, 1);
        ASSERT_EQ(c16.size(), 10u);
        for (const auto &c : c16) {
            EXPECT_NEAR(c.n_eff, 24.0, 1e-9);
            EXPECT_NEAR(c.deff, 1.0, 1e-9);
        }
        const double p1024 =
            pick_floor(pick_cells(d.trials, 1024, true, 0.02, 0, 1), cfg.pick_min_lo);
        EXPECT_DOUBLE_EQ(p1024, 0.0);
        EXPECT_DOUBLE_EQ(pick_floor(c16, cfg.pick_min_lo), p1024);
        EXPECT_DOUBLE_EQ(
            pick_floor(pick_cells(d.trials, 1048576, true, 0.02, 0, 1), cfg.pick_min_lo), p1024);

        std::vector<summary_row> rows;
        summarise_traces(cfg, d, rows);
        const summary_row *f1024 =
            find_trace_row(rows, "pick", "pick_floor_ms", 1024, kNaN, "low", "pick");
        const summary_row *f16 =
            find_trace_row(rows, "pick", "pick_floor_ms", 16384, kNaN, "low", "labelled");
        const summary_row *fb3 =
            find_trace_row(rows, "band3_pick", "pick_floor_ms", 1048576, kNaN, "low", "labelled");
        ASSERT_NE(f1024, nullptr);
        ASSERT_NE(f16, nullptr);
        ASSERT_NE(fb3, nullptr);
        EXPECT_DOUBLE_EQ(f1024->value, 0.0);
        EXPECT_DOUBLE_EQ(f16->value, f1024->value);
        EXPECT_DOUBLE_EQ(fb3->value, f1024->value);
        const summary_row *deff =
            find_trace_row(rows, "pick", "deff_median", 1024, kNaN, "low", "pick");
        ASSERT_NE(deff, nullptr);
        EXPECT_NEAR(deff->value, 1.0, 1e-9);

        const std::vector<std::string> dg = digest(cfg, d, rows);
        const std::string *main = line_with(dg, "Q1 pick", "): 2 ms");
        ASSERT_NE(main, nullptr);
        EXPECT_NE(main->find("median cell deff 1.00"), std::string::npos) << *main;
        EXPECT_NE(main->find("every cell can reach the bound"), std::string::npos) << *main;
        const std::string *l16 = line_with(dg, "labelled: workload 16384, pre-low", ":");
        ASSERT_NE(l16, nullptr);
        EXPECT_EQ(l16->find("whatever the data"), std::string::npos) << *l16;
        const std::string *b3 =
            line_with(dg, "band-3 pick, labelled: workload 1048576, pre-low", ":");
        ASSERT_NE(b3, nullptr);
        EXPECT_EQ(b3->find("whatever the data"), std::string::npos) << *b3;
    }

    // With too few trials (8 per pause for 16384; 6, 12 or 18 for band 3) the digest says so.
    {
        config cfg = as_run_config();
        cfg.bootstrap_reps = 0;
        for (trace_cell &c : cfg.spin_traces) {
            if (c.n == 16384) {
                c.reps = 8;
            } else if (c.n == 663552 || c.n == 1048576) {
                c.reps = (c.ms == 0 || c.ms == 2 || c.ms == 5 || c.ms == 20) ? 6
                         : (c.ms == 10 || c.ms == 50)                        ? 12
                                                                             : 18;
            }
        }
        const session_data d = perfect(cfg);
        const std::vector<pick_cell> c16 = pick_cells(d.trials, 16384, true, 0.02, 0, 1);
        ASSERT_EQ(c16.size(), 10u);
        for (const auto &c : c16) {
            EXPECT_NEAR(c.n_eff, 8.0, 1e-9);
        }
        EXPECT_TRUE(std::isnan(pick_floor(c16, cfg.pick_min_lo)));
        EXPECT_DOUBLE_EQ(
            pick_floor(pick_cells(d.trials, 1048576, true, 0.02, 0, 1), cfg.pick_min_lo), 100.0);

        std::vector<summary_row> rows;
        summarise_traces(cfg, d, rows);
        const summary_row *f16 =
            find_trace_row(rows, "pick", "pick_floor_ms", 16384, kNaN, "low", "labelled");
        const summary_row *fb3 =
            find_trace_row(rows, "band3_pick", "pick_floor_ms", 1048576, kNaN, "low", "labelled");
        ASSERT_NE(f16, nullptr);
        ASSERT_NE(fb3, nullptr);
        EXPECT_TRUE(std::isnan(f16->value));
        EXPECT_DOUBLE_EQ(fb3->value, 100.0);

        const std::vector<std::string> dg = digest(cfg, d, rows);
        const std::string *l16 = line_with(dg, "labelled: workload 16384, pre-low", ":");
        ASSERT_NE(l16, nullptr);
        EXPECT_NE(l16->find("no pick is possible here whatever the data"), std::string::npos)
            << *l16;
        const std::string *b3 =
            line_with(dg, "band-3 pick, labelled: workload 1048576, pre-low", ":");
        ASSERT_NE(b3, nullptr);
        EXPECT_NE(b3->find("100 ms"), std::string::npos) << *b3;
        EXPECT_NE(b3->find("cannot be below 100 ms whatever the data"), std::string::npos) << *b3;
    }
}

ref_row std_batch(double f)
{
    ref_row r;
    r.ref = "std";
    r.phase = "open";
    r.rec.b.m = 64;
    r.rec.b.frequency_hz = f;
    r.accepted = true;
    return r;
}

TEST(ClockDiag, DigestCautionsWhenRefMayBeLow)
{
    config cfg = as_run_config();
    cfg.bootstrap_reps = 0;
    const double hi = 4.415e9, lo = 4.043e9;
    auto session = [&](double f_ref, int std_low, int std_high, pre_state pre, double first) {
        session_data d;
        d.std_open = reference{f_ref, 1750, 64};
        for (int i = 0; i < std_low; ++i) {
            d.refs.push_back(std_batch(lo));
        }
        for (int i = 0; i < std_high; ++i) {
            d.refs.push_back(std_batch(hi));
        }
        for (int i = 0; i < 30; ++i) {
            trial_row t = first_trial(1000, true, pre, i);
            t.first_ratio = first;
            t.unit = static_cast<std::uint64_t>(i);
            d.trials.push_back(t);
        }
        return d;
    };
    {
        // std_open on the low level: every tail batch reads within 2% of it, so no trial is
        // pre-low and f_hi_emp is NA.
        const session_data d = session(lo, 31, 0, pre_state::high, hi / lo);
        const std::vector<std::string> dg = digest(cfg, d, summarise(cfg, d));
        EXPECT_TRUE(has_line(dg, "CAUTION: f_hi_emp is NA"));
        EXPECT_TRUE(has_line(dg, "CAUTION: only 0.000 of the phase-1 trials were pre-low"));
    }
    {
        // std_open split between the levels, its median on the low one.
        const session_data d = session(lo, 16, 15, pre_state::low, hi / lo);
        std::vector<summary_row> rows = summarise(cfg, d);
        const summary_row *p90 = find_trace_row(rows, "normalisers", "std_open_p90_hz", 0, kNaN);
        ASSERT_NE(p90, nullptr);
        EXPECT_DOUBLE_EQ(p90->value, hi);
        const std::vector<std::string> dg = digest(cfg, d, rows);
        EXPECT_TRUE(has_line(dg, "CAUTION: f_ref is below 0.98 of the 90th percentile"));
        EXPECT_TRUE(has_line(dg, "CAUTION: f_ref is more than 1% off f_hi_emp"));
    }
    {
        // A session as A/A runs 3-5 had it: no caution about f_ref.
        const session_data d = session(hi, 0, 31, pre_state::low, 1.0);
        const std::vector<std::string> dg = digest(cfg, d, summarise(cfg, d));
        for (const char *c :
             {"CAUTION: f_hi_emp", "were pre-low", "CAUTION: f_ref is below", "1% off"}) {
            EXPECT_FALSE(has_line(dg, c)) << c;
        }
    }
}

TEST(ClockDiag, ProcCadenceSubsets)
{
    // Three sub-units of three rounds of sentinel, plan and twin; every first try is flagged
    // except in round 0 of parts 1 and 2, which follow their sub-unit's opening spin, and part
    // 0's round 1 has one round re-run (after a spin, as in fcp_aa). fcp_aa opens a length once,
    // so its cadence leaves out only round 0 try 0 of parts 1 and 2.
    config cfg = as_run_config();
    cfg.bootstrap_reps = 0;
    session_data d;
    auto add = [&](int part, int round, int rt) {
        const double fr = (part > 0 && round == 0) ? 1.0 : 0.9;
        int k = 0;
        for (const char *id : {"sentinel", "plan", "twin"}) {
            proc_row p = prow("p10_make", 64, id, 0, fr, fr, fr == 1.0,
                              static_cast<std::uint64_t>(part), (round * 2 + rt) * 3 + k++);
            p.part = part;
            p.round = round;
            p.round_try = rt;
            d.proc.push_back(p);
        }
    };
    for (int part = 0; part < 3; ++part) {
        for (int round = 0; round < 3; ++round) {
            add(part, round, 0);
        }
    }
    add(0, 1, 1);
    std::vector<summary_row> rows;
    summarise_proc(cfg, d, rows);
    auto share = [&](const std::string &id) {
        return find_row(rows, "proc_round_pos", "p10_make", "ref", 0.02, "flag2", -1, id);
    };
    const summary_row *first = share("first_round");
    const summary_row *later = share("later_rounds");
    const summary_row *no_spin = share("no_spin");
    const summary_row *aa = share("aa_cadence");
    ASSERT_NE(first, nullptr);
    ASSERT_NE(later, nullptr);
    ASSERT_NE(no_spin, nullptr);
    ASSERT_NE(aa, nullptr);
    EXPECT_DOUBLE_EQ(first->count, 9.0);
    EXPECT_NEAR(first->value, 1.0 / 3.0, 1e-12);
    EXPECT_DOUBLE_EQ(later->count, 21.0);
    EXPECT_DOUBLE_EQ(no_spin->count, 18.0);
    EXPECT_DOUBLE_EQ(no_spin->value, 1.0);
    EXPECT_DOUBLE_EQ(aa->count, 24.0);
    EXPECT_DOUBLE_EQ(aa->value, 1.0);
    const std::vector<std::string> dg = digest(cfg, d, rows);
    const std::string *cad = line_with(dg, "cadence:", "fcp_aa opens a length once");
    ASSERT_NE(cad, nullptr);
    EXPECT_NE(cad->find("as fcp_aa would see it 1.000 (24/24)"), std::string::npos) << *cad;
    EXPECT_NE(cad->find("no spin just before 1.000 (18/18)"), std::string::npos) << *cad;
}

TEST(ClockDiag, SlicedSpinCountsOnlyTrialsThatEndWithin)
{
    // Three sliced 10 ms spins of ten 1 ms slices, low for the first 3 ms. Two stay within 2%
    // from 3 ms on; the third reads low again in its last slice.
    config cfg = as_run_config();
    cfg.bootstrap_reps = 0;
    const double f = 4.4e9;
    session_data d;
    d.std_open = reference{f, 1750, 64};
    for (std::uint64_t u = 0; u < 3; ++u) {
        trial_row t;
        t.unit = u;
        t.phase = 1;
        t.kind = pause_kind::spin_sliced;
        t.pause_ms = 10;
        t.n = 1024;
        t.pre = pre_state::low;
        t.block = static_cast<long>(u);
        d.trials.push_back(t);
        for (int i = 0; i < 10; ++i) {
            trace_row r;
            r.unit = u;
            r.part = trace_part::slice;
            r.seg = i;
            r.b.m = 1;
            r.b.frequency_hz = (i < 3 || (u == 1 && i == 9)) ? 0.9 * f : f;
            r.wall_us = 1000;
            r.energy_nj = 1e6;
            d.trace.push_back(r);
        }
    }
    std::vector<summary_row> rows;
    summarise_traces(cfg, d, rows);
    const summary_row *stays =
        find_trace_row(rows, "slices", "stays_within_from_ms_median", 1024, 10);
    const summary_row *ends = find_trace_row(rows, "slices", "ends_within", 1024, 10);
    ASSERT_NE(stays, nullptr);
    ASSERT_NE(ends, nullptr);
    EXPECT_DOUBLE_EQ(stays->value, 3.0);
    EXPECT_DOUBLE_EQ(stays->count, 2.0);
    EXPECT_NEAR(ends->value, 2.0 / 3.0, 1e-12);
    EXPECT_DOUBLE_EQ(ends->count, 3.0);
    const std::vector<std::string> dg = digest(cfg, d, rows);
    EXPECT_TRUE(has_line(dg, "sliced spin 10 ms: within 2% from 3.0 ms on (median of the 2 of 3 "
                             "trials that end within 2%)"));
}

// A FILE that keeps what it is given in memory, up to cap bytes; past that a write fails with
// ENOSPC, as on a full disk.
struct mem_sink {
    std::string data;
    std::size_t cap = 0;
};

int mem_write(void *cookie, const char *buf, int n)
{
    auto *m = static_cast<mem_sink *>(cookie);
    if (m->data.size() + static_cast<std::size_t>(n) > m->cap) {
        errno = ENOSPC;
        return -1;
    }
    m->data.append(buf, static_cast<std::size_t>(n));
    return n;
}

int mem_close(void *)
{
    return 0;
}

std::FILE *open_sink(mem_sink &m)
{
    return funopen(&m, nullptr, mem_write, nullptr, mem_close);
}

TEST(ClockDiag, TsvFileReportsWriteFailures)
{
    const std::vector<round_row> rows(50);
    {
        mem_sink m{"", 1 << 20};
        tsv_file f(open_sink(m), "rounds.tsv");
        EXPECT_TRUE(f.line(round_row::header()));
        EXPECT_TRUE(f.rows(rows));
        EXPECT_TRUE(f.rows(rows)); // nothing new
        EXPECT_TRUE(f.close());
        EXPECT_TRUE(f.ok());
        EXPECT_EQ(f.error(), 0);
        EXPECT_EQ(std::count(m.data.begin(), m.data.end(), '\n'), 51);
        EXPECT_EQ(f.name(), "rounds.tsv");
    }
    {
        // Room for the header and a few rows: the flush after the rows fails.
        mem_sink m{"", 400};
        tsv_file f(open_sink(m), "rounds.tsv");
        f.line(round_row::header());
        EXPECT_FALSE(f.rows(rows));
        EXPECT_FALSE(f.ok());
        EXPECT_EQ(f.error(), ENOSPC);
        EXPECT_FALSE(f.line("more")); // skipped once failed
        EXPECT_FALSE(f.close());
        EXPECT_LE(m.data.size(), 400u);
    }
    {
        // A failure only at close, when the buffered tail is written, is reported too.
        mem_sink m{"", 100};
        tsv_file f(open_sink(m), "config.tsv");
        EXPECT_TRUE(f.line(std::string(150, 'x')));
        EXPECT_FALSE(f.close());
        EXPECT_FALSE(f.ok());
        EXPECT_EQ(f.error(), ENOSPC);
        EXPECT_FALSE(f.close()); // idempotent
    }
    EXPECT_EQ(final_exit(0, false), 0);
    EXPECT_EQ(final_exit(0, true), 3);
    EXPECT_EQ(final_exit(1, true), 1);
    EXPECT_EQ(final_exit(2, false), 2);
}

TEST(ClockDiag, StartLineIsWhole)
{
    for (const config &cfg : {as_run_config(), smoke_config()}) {
        const schedule s = build_schedule(cfg);
        const estimate est = estimate_seconds(cfg, s);
        const std::string sha(64, 'a');
        const std::string line = start_line(cfg, timed_lengths(cfg), sha, est);
        EXPECT_NE(line.find(" lengths table " + sha + " "), std::string::npos) << line;
        for (std::uint64_t n : timed_lengths(cfg)) {
            EXPECT_NE(line.find(std::to_string(n) + ":train"), std::string::npos) << n;
        }
        EXPECT_NE(line.find("estimate " + fmt(est.total_s, 0) + " s"), std::string::npos) << line;
        EXPECT_NE(line.find("worst case " + fmt(est.worst_s, 0) + " s"), std::string::npos) << line;
        ASSERT_GE(line.size(), 4u);
        EXPECT_EQ(line.substr(line.size() - 4), "min)") << line;
    }
}

} // namespace
} // namespace fcp::bench::clockdiag
