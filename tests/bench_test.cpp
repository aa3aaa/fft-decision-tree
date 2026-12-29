// The harness pieces that time nothing: the length policy, the flags, the median and the
// shuffle, fcp_aa's values, and the runners' order of steps through bench_env fakes. The one
// timing test spins a busy loop, not a transform. The plan_factory and plan_file_factory tests
// build instances and never run them.
#include "aa_config.hpp"
#include "fcp/fcp.h"
#include "fcp/planner.hpp"
#include "harness.hpp"
#include "lengths.hpp"
#include "plan_instance.hpp"
#include "power.hpp"
#include "sysprobe.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fcp::bench {
namespace {

TEST(Lengths, BuiltinTableParsesWithThePreregisteredCounts)
{
    const length_table &t = length_table::builtin();
    ASSERT_TRUE(t.ok());
    EXPECT_EQ(t.count(split::train), 160u);
    EXPECT_EQ(t.count(split::test_a), 158u);
    EXPECT_EQ(t.count(split::test_b), 80u);
    EXPECT_EQ(t.count(split::stress), 8u);
    EXPECT_EQ(builtin_lengths_sha256(),
              "0e59170134deb2c12654d35cb18490f7be23629dfbde216e5bb08552694e81c3");
}

TEST(Lengths, DevModeRefusesEveryTestLength)
{
    const length_table &t = length_table::builtin();
    int refused = 0;
    for (std::uint64_t n = 1; n <= (1u << 20); ++n) {
        split s = t.of(n);
        bool test = s == split::test_a || s == split::test_b;
        EXPECT_EQ(t.dev_may_time(n), !test) << n;
        refused += test ? 1 : 0;
    }
    EXPECT_EQ(refused, 158 + 80);
}

TEST(Lengths, KnownRows)
{
    const length_table &t = length_table::builtin();
    EXPECT_EQ(t.of(8), split::test_b); // the one test length a codelet covers whole
    EXPECT_EQ(t.of(9), split::test_a);
    EXPECT_EQ(t.of(10), split::train);
    EXPECT_EQ(t.of(4097), split::stress);
    EXPECT_EQ(t.of(7), split::unlisted);
    EXPECT_TRUE(t.dev_may_time(10));
    EXPECT_TRUE(t.dev_may_time(4097));
    EXPECT_FALSE(t.dev_may_time(8));
}

TEST(Lengths, MalformedTablesRefuseEverything)
{
    const std::string good = "# comment\nn\tclass\tsplit\toctave\n10\tsmooth\ttrain\t3\n";
    ASSERT_TRUE(length_table::parse(good).ok());
    EXPECT_TRUE(length_table::parse(good).dev_may_time(10));
    const std::string bad[] = {
        "",
        "# only a comment\n",
        "n\tclass\tsplit\toctave\n",                                             // no rows
        "n\tclass\tsplit\n10\tsmooth\ttrain\n",                                  // wrong header
        "n\tclass\tsplit\toctave\n10\tsmooth\ttrain\t3",                         // no final LF
        "n\tclass\tsplit\toctave\n10\tsmooth\ttrain\t3\r\n",                     // CRLF
        "n\tclass\tsplit\toctave\n10\tsmooth\ttraining\t3\n",                    // unknown split
        "n\tclass\tsplit\toctave\n10\tsmooth\ttrain\t3\n10\tsmooth\ttestA\t3\n", // repeated N
        "n\tclass\tsplit\toctave\n10\tsmooth\ttrain\t3\textra\n",                // extra field
        "n\tclass\tsplit\toctave\n0\tsmooth\ttrain\t3\n",                        // N = 0
        "n\tclass\tsplit\toctave\n-3\tsmooth\ttrain\t3\n",                       // not a number
        "n\tclass\tsplit\toctave\n10\t\ttrain\t3\n",                             // empty class
    };
    for (const auto &s : bad) {
        length_table t = length_table::parse(s);
        EXPECT_FALSE(t.ok()) << s;
        EXPECT_FALSE(t.dev_may_time(10)) << s;
        EXPECT_FALSE(t.dev_may_time(7)) << s;
    }
}

TEST(Harness, MedianOfOddAndEven)
{
    EXPECT_EQ(median({3, 1, 2}), 2);
    EXPECT_EQ(median({4, 1, 3, 2}), 2.5);
    EXPECT_EQ(median({}), 0);
}

TEST(Harness, ShuffleIsAPermutationAndSeeded)
{
    std::vector<int> a(31), b(31);
    for (int i = 0; i < 31; ++i) {
        a[static_cast<std::size_t>(i)] = b[static_cast<std::size_t>(i)] = i;
    }
    ref::SplitMix64 r1(0x4643505345535331ULL + 1), r2(0x4643505345535331ULL + 1);
    shuffle(a, r1);
    shuffle(b, r2);
    EXPECT_EQ(a, b);
    std::vector<int> sorted = a;
    std::sort(sorted.begin(), sorted.end());
    for (int i = 0; i < 31; ++i) {
        EXPECT_EQ(sorted[static_cast<std::size_t>(i)], i);
    }
}

TEST(Harness, BatchFlags)
{
    thresholds th;
    reference ref{4.4e9, 1000.0, 64};
    batch b;
    b.m = 64;
    b.cycles = b.pcycles = 1000;
    b.frequency_hz = 4.4e9;
    EXPECT_EQ(batch_flags(b, ref, th), 0u);
    batch off = b;
    off.pcycles = 999;
    EXPECT_EQ(batch_flags(off, ref, th), unsigned{kFlagOffPCore});
    batch slow = b;
    slow.frequency_hz = 4.4e9 * 0.899;
    EXPECT_EQ(batch_flags(slow, ref, th), unsigned{kFlagFrequency});
    batch fast = b;
    fast.frequency_hz = 4.4e9 * 1.101;
    EXPECT_EQ(batch_flags(fast, ref, th), unsigned{kFlagFrequency});
    batch near = b;
    near.frequency_hz = 4.4e9 * 0.901;
    EXPECT_EQ(batch_flags(near, ref, th), 0u);
    // The P-core's lower clock level, 0.916 to 0.921 of the reference in Stage B's run 1, is kept.
    batch low = b;
    low.frequency_hz = 4.4e9 * 0.916;
    EXPECT_EQ(batch_flags(low, ref, th), 0u);
    batch csw = b;
    csw.csw = 1;
    EXPECT_EQ(batch_flags(csw, ref, th), unsigned{kFlagContext});
    batch po = b;
    po.pageouts = 2;
    EXPECT_EQ(batch_flags(po, ref, th), unsigned{kFlagPageout});
    // A batch whose counters could not be read cannot show it ran on the P-cores: flag 1, never
    // silently clean.
    batch unread = b;
    unread.counters_ok = false;
    EXPECT_NE(batch_flags(unread, ref, th) & kFlagOffPCore, 0u);
}

TEST(Harness, HostLoadSubtractsTheBenchThread)
{
    cpu_ticks a{0, 0, 10, 0, true};
    // 1 s on 10 CPUs is 1000 ticks. A bench thread busy all window is 1e9 ns, 100 ticks.
    EXPECT_DOUBLE_EQ(host_load(a, cpu_ticks{100, 1000, 10, 1000000000, true}), 0.0);
    EXPECT_DOUBLE_EQ(host_load(a, cpu_ticks{150, 1000, 10, 1000000000, true}), 0.5);
    EXPECT_DOUBLE_EQ(host_load(a, cpu_ticks{350, 1000, 10, 1000000000, true}), 2.5);
    // A bench thread that slept (the 1 s pause before a re-run) is not subtracted.
    EXPECT_DOUBLE_EQ(host_load(a, cpu_ticks{30, 1000, 10, 0, true}), 0.3);
    EXPECT_DOUBLE_EQ(host_load(a, cpu_ticks{50, 1000, 10, 1000000000, true}), 0.0);
}

TEST(Harness, HostLoadFailsClosed)
{
    const double h = thresholds{}.max_host_load;
    cpu_ticks a{0, 0, 10, 0, true};
    // A failed read, no CPUs, or no tick in the window: the load is unknown, so it counts as
    // above any threshold, never as zero.
    EXPECT_GT(host_load(a, cpu_ticks{100, 1000, 10, 0, false}), h);
    EXPECT_GT(host_load(cpu_ticks{0, 0, 10, 0, false}, cpu_ticks{100, 1000, 10, 0, true}), h);
    EXPECT_GT(host_load(a, cpu_ticks{100, 1000, 0, 0, true}), h);
    EXPECT_GT(host_load(a, cpu_ticks{0, 0, 10, 0, true}), h);
}

void spin(void *ctx)
{
    auto *x = static_cast<volatile double *>(ctx);
    double v = *x;
    for (int i = 0; i < 200; ++i) {
        v = v * 1.0000001 + 1e-9;
    }
    *x = v;
}

TEST(Harness, ProbeFindsThePowerOfTwoBatch)
{
    volatile double x = 1.0;
    instance inst{spin, const_cast<double *>(&x), {}};
    // The probe stops at the first batch that takes long enough, so an interruption can make it
    // stop early. One try of five has to be free of that; a probe that stops too early fails them
    // all.
    double best_ns = 0;
    for (int i = 0; i < 5 && best_ns < 0.5 * 100e3; ++i) {
        std::uint64_t m = probe_m(inst, 100e3);
        ASSERT_NE(m, 0u);
        EXPECT_EQ(m & (m - 1), 0u);
        best_ns = std::max(best_ns, ticks_to_ns(time_batch(inst, m).ticks));
    }
    EXPECT_GE(best_ns, 0.5 * 100e3); // generous: CI machines vary
}

} // namespace
} // namespace fcp::bench

TEST(Harness, AaSummary)
{
    using fcp::bench::summarise_aa;
    // No lengths, or too few resamples: never a pass.
    EXPECT_FALSE(summarise_aa({}, 1, 0.01).pass);
    EXPECT_FALSE(summarise_aa({0.0, 0.0}, 1, 0.01, 39).pass);
    // Identical twins: a zero interval passes.
    const auto zero = summarise_aa(std::vector<double>(30, 0.0), 1, 0.01);
    EXPECT_TRUE(zero.pass);
    EXPECT_EQ(zero.lo, 0.0);
    EXPECT_EQ(zero.hi, 0.0);
    // A constant 2% bias fails a 1% bound however tight the interval.
    const auto biased = summarise_aa(std::vector<double>(30, 0.02), 1, 0.01);
    EXPECT_FALSE(biased.pass);
    EXPECT_DOUBLE_EQ(biased.mean, 0.02);
    // Symmetric noise of +-0.004: mean 0, mean |a| 0.004, interval inside +-0.01, and the same
    // numbers again from the same seed.
    std::vector<double> noise;
    for (int i = 0; i < 40; ++i) {
        noise.push_back(i % 2 == 0 ? 0.004 : -0.004);
    }
    const auto s1 = summarise_aa(noise, 7, 0.01);
    const auto s2 = summarise_aa(noise, 7, 0.01);
    EXPECT_TRUE(s1.pass);
    EXPECT_NEAR(s1.mean, 0.0, 1e-15);
    EXPECT_DOUBLE_EQ(s1.mean_abs, 0.004);
    EXPECT_DOUBLE_EQ(s1.max_abs, 0.004);
    EXPECT_LT(s1.lo, 0.0);
    EXPECT_GT(s1.hi, 0.0);
    EXPECT_EQ(s1.lo, s2.lo);
    EXPECT_EQ(s1.hi, s2.hi);
    // One large outlier among zeros widens the interval past the bound.
    std::vector<double> outlier(20, 0.0);
    outlier[3] = 0.5;
    EXPECT_FALSE(summarise_aa(outlier, 1, 0.01).pass);
    // The plan and its twin are exchangeable, so the signed mean is near zero however noisy the
    // harness is. Twins 2% apart on every length (mean |a| 0.02) put the signed interval well
    // inside +-0.01, and the check must still fail: it gates on the interval of mean |a| too.
    std::vector<double> wide;
    for (int i = 0; i < 70; ++i) {
        wide.push_back(i % 2 == 0 ? 0.02 : -0.02);
    }
    const auto w = summarise_aa(wide, 7, 0.01);
    EXPECT_GE(w.lo, -0.01);
    EXPECT_LE(w.hi, 0.01);
    EXPECT_DOUBLE_EQ(w.abs_lo, 0.02);
    EXPECT_DOUBLE_EQ(w.abs_hi, 0.02);
    EXPECT_FALSE(w.pass);
    // The +-0.004 noise above: mean |a| 0.004, inside the bound.
    EXPECT_DOUBLE_EQ(s1.abs_hi, 0.004);
}

TEST(Harness, AaCoverage)
{
    using fcp::bench::aa_coverage;
    std::vector<std::uint64_t> requested;
    for (std::uint64_t n = 8; n < 8 + 40; ++n) {
        requested.push_back(n); // band [8, 2^8)
    }
    for (std::uint64_t n = 256; n < 256 + 40; ++n) {
        requested.push_back(n); // band [2^8, 2^12)
    }
    EXPECT_TRUE(aa_coverage(requested, requested).ok);
    // Two survivors out of 80: far too few, whatever their a_N.
    EXPECT_FALSE(aa_coverage(requested, {8, 256}).ok);
    // 8 of 80 missing (10%) is allowed; 9 is not.
    std::vector<std::uint64_t> p8(requested.begin() + 4, requested.end() - 4);
    EXPECT_TRUE(aa_coverage(requested, p8).ok);
    std::vector<std::uint64_t> p9(requested.begin() + 5, requested.end() - 4);
    EXPECT_FALSE(aa_coverage(requested, p9).ok);
    // Over 25% of one band missing fails although only 2 of 84 (2.4%) are missing overall.
    std::vector<std::uint64_t> req3 = requested;
    req3.insert(req3.end(), {4096, 5000, 6000, 7000});
    std::vector<std::uint64_t> pres3 = requested;
    pres3.insert(pres3.end(), {4096, 5000});
    EXPECT_FALSE(aa_coverage(req3, pres3).ok);
    // Fewer than 20 present fails even with nothing missing.
    std::vector<std::uint64_t> few(requested.begin(), requested.begin() + 19);
    EXPECT_FALSE(aa_coverage(few, few).ok);
}

// ---- Deviation 4: the runners through bench_env fakes; nothing here is timed ------------------

namespace fcp::bench {
namespace {

// Ticks of the Mac's timebase for a time in seconds. ticks_to_ns is not injected, so the fake
// clock counts in that timebase, and this inverts it.
std::uint64_t ticks_for(double s)
{
    return static_cast<std::uint64_t>(std::llround(s * 1e9 / ticks_to_ns(1)));
}

std::string spin_event(double s)
{
    char buf[40];
    std::snprintf(buf, sizeof buf, "spin %g", s);
    return buf;
}

struct recorder;

struct fake_ctx {
    recorder *r = nullptr;
    std::string id;
};

// Logs every event in order: "make <id>", "run <id>" (each untimed call), "spin <s>",
// "time <id> <m>" and "release <id>", and the reads "now" and "cpu", which events() leaves out.
// The clock moves only with spins, timed batches and, when run_ticks is set, untimed calls, and
// so does the bench thread's CPU time; the other cores are busy at 0.1 core, so host load stays
// near 0.1, below h.
struct recorder {
    std::vector<std::string> log;
    std::uint64_t t0 = ticks_for(1000.0);
    std::uint64_t t = t0;
    double thread_ns = 0;
    std::uint64_t run_ticks = 0; // what each untimed call takes
    std::map<std::string, double> call_ns{{"sentinel", 1000}, {"plan", 2000}, {"twin", 2000}};
    std::map<std::string, int> time_calls;
    // Edits a scripted batch, which starts clean at 4.4 GHz: the candidate, its time-call index
    // (from 0, probes included) and the batch.
    std::function<void(const std::string &, int, batch &)> script;
    std::string layout; // every instance's
    std::vector<std::unique_ptr<fake_ctx>> ctxs;

    void advance(std::uint64_t ticks)
    {
        t += ticks;
        thread_ns += ticks_to_ns(ticks);
    }
    std::vector<std::string> events() const
    {
        std::vector<std::string> out;
        for (const auto &x : log) {
            if (x != "now" && x != "cpu") {
                out.push_back(x);
            }
        }
        return out;
    }
};

void fake_run(void *ctx)
{
    auto *c = static_cast<fake_ctx *>(ctx);
    c->r->log.push_back("run " + c->id);
    c->r->advance(c->r->run_ticks);
}

factory fake_factory(recorder &r, const std::string &id)
{
    return [&r, id](ref::SplitMix64 &) {
        r.log.push_back("make " + id);
        r.ctxs.push_back(std::make_unique<fake_ctx>(fake_ctx{&r, id}));
        instance inst;
        inst.run = fake_run;
        inst.ctx = r.ctxs.back().get();
        recorder *rp = &r;
        inst.release = [rp, id] { rp->log.push_back("release " + id); };
        inst.layout = r.layout;
        return inst;
    };
}

bench_env fake_env(recorder &r)
{
    bench_env e;
    e.time = [&r](const instance &inst, std::uint64_t m) {
        const auto *c = static_cast<const fake_ctx *>(inst.ctx);
        r.log.push_back("time " + c->id + " " + std::to_string(m));
        batch b;
        b.m = m;
        const double ns = r.call_ns.at(c->id) * static_cast<double>(m);
        b.ticks = ticks_for(ns * 1e-9);
        b.frequency_hz = 4.4e9;
        b.cycles = b.pcycles = static_cast<std::uint64_t>(std::llround(4.4 * ns));
        b.instructions = 2 * b.cycles;
        int &k = r.time_calls[c->id];
        if (r.script) {
            r.script(c->id, k, b);
        }
        ++k;
        r.advance(b.ticks);
        return b;
    };
    e.spin = [&r](double s) {
        r.log.push_back(spin_event(s));
        r.advance(ticks_for(s));
    };
    e.now = [&r] {
        r.log.push_back("now");
        return r.t;
    };
    e.cpu = [&r] {
        r.log.push_back("cpu");
        const double elapsed_ns = ticks_to_ns(r.t - r.t0);
        cpu_ticks c;
        c.ncpu = 10;
        c.total = static_cast<std::uint64_t>(10 * elapsed_ns / 1e7);
        c.busy = static_cast<std::uint64_t>((r.thread_ns + 0.1 * elapsed_ns) / 1e7);
        c.thread_ns = static_cast<std::uint64_t>(r.thread_ns);
        c.ok = true;
        return c;
    };
    return e;
}

void set_ns_per_call(batch &b, double ns)
{
    b.ticks = ticks_for(ns * static_cast<double>(b.m) * 1e-9);
}

// The sentinel's reference: 1000 ns per call at 4.4 GHz, m 128.
const reference kRef{4.4e9, 1000.0, 128};

// One length with the sentinel, a plan and a twin, all probed already, and one round.
struct length_fixture {
    recorder r;
    bench_env e;
    candidate sentinel;
    std::vector<candidate> cands;
    std::vector<ledger_row> rows;
    session_config cfg;

    length_fixture()
        : e(fake_env(r)), sentinel{"sentinel", fake_factory(r, "sentinel"), 128},
          cands{{"plan", fake_factory(r, "plan"), 64}, {"twin", fake_factory(r, "twin"), 64}}
    {
        cfg.rounds = 1;
    }
    length_fixture(const length_fixture &) = delete;
    length_fixture &operator=(const length_fixture &) = delete;

    length_result run()
    {
        ref::SplitMix64 rng(7);
        return run_length(
            64, cands, sentinel, kRef, cfg, rng,
            [this](const ledger_row &row) { rows.push_back(row); }, e);
    }
};

std::size_t index_of(const std::vector<std::string> &ev, const std::string &s)
{
    return static_cast<std::size_t>(std::find(ev.begin(), ev.end(), s) - ev.begin());
}

// The events from index i on, at most n of them.
std::vector<std::string> window(const std::vector<std::string> &ev, std::size_t i, std::size_t n)
{
    std::vector<std::string> out;
    for (std::size_t k = i; k < ev.size() && k < i + n; ++k) {
        out.push_back(ev[k]);
    }
    return out;
}

long count_of(const std::vector<std::string> &ev, const std::string &s)
{
    return static_cast<long>(std::count(ev.begin(), ev.end(), s));
}

long count_prefix(const std::vector<std::string> &ev, const std::string &prefix)
{
    return static_cast<long>(std::count_if(
        ev.begin(), ev.end(), [&](const std::string &x) { return x.rfind(prefix, 0) == 0; }));
}

// make, run, spin <pause> (when above 0), time 1, 2, ... up to m, release.
std::vector<std::string> probe_events(const std::string &id, double pause, std::uint64_t m)
{
    std::vector<std::string> out{"make " + id, "run " + id};
    if (pause > 0) {
        out.push_back(spin_event(pause));
    }
    for (std::uint64_t k = 1; k <= m; k <<= 1) {
        out.push_back("time " + id + " " + std::to_string(k));
    }
    out.push_back("release " + id);
    return out;
}

TEST(Harness, BatchSpinsBetweenUntimedCallAndTimedBatch)
{
    recorder r;
    const bench_env e = fake_env(r);
    const candidate c{"plan", fake_factory(r, "plan"), 8};
    ref::SplitMix64 rng(1);
    const batch b = build_and_time(c, rng, session_config{}, e);
    EXPECT_EQ(b.m, 8u);
    EXPECT_EQ(r.events(), (std::vector<std::string>{"make plan", "run plan", "spin 0.1",
                                                    "time plan 8", "release plan"}));
    // Nothing lies between the spin and the timed calls but at most one clock read.
    const std::size_t s = index_of(r.log, "spin 0.1");
    const std::size_t t = index_of(r.log, "time plan 8");
    ASSERT_LT(s, t);
    EXPECT_LE(t - s - 1, 1u);
    for (std::size_t i = s + 1; i < t; ++i) {
        EXPECT_EQ(r.log[i], "now");
    }
}

TEST(Harness, EveryBatchOfARoundIsPaused)
{
    {
        length_fixture x;
        x.run();
        const auto ev = x.r.events();
        EXPECT_EQ(count_of(ev, "spin 0.1"), 3);
        EXPECT_EQ(count_prefix(ev, "time "), 3);
        for (std::size_t i = 0; i < ev.size(); ++i) {
            if (ev[i] == "spin 0.1") {
                ASSERT_LT(i + 1, ev.size());
                EXPECT_EQ(ev[i + 1].rfind("time ", 0), 0u) << i;
            }
        }
    }
    // A forced batch re-run (flag 3): its own make, untimed call and spin before its timed batch.
    length_fixture x;
    x.r.script = [](const std::string &id, int k, batch &b) {
        if (id == "plan" && k == 0) {
            b.csw = 1;
        }
    };
    const length_result res = x.run();
    EXPECT_EQ(res.batch_reruns, 1);
    const auto ev = x.r.events();
    EXPECT_EQ(count_of(ev, "spin 0.1"), 4);
    EXPECT_EQ(window(ev, index_of(ev, "time plan 64"), 6),
              (std::vector<std::string>{"time plan 64", "release plan", "make plan", "run plan",
                                        "spin 0.1", "time plan 64"}));
}

// Deviation 12's rule (session_config::stop_missing), which fcp_slot alone turns on.
TEST(Harness, AMissingCandidateLeavesTheRoundsThatFollow)
{
    auto timed = [](const length_fixture &x, const std::string &id) {
        return std::count_if(x.rows.begin(), x.rows.end(),
                             [&](const ledger_row &r) { return r.id == id && r.round >= 0; });
    };
    // The plan's second round is flagged four times (its batches 1 to 4).
    auto second_round = [](const std::string &id, int k, batch &b) {
        b.csw = id == "plan" && k >= 1 && k <= 4 ? 1 : b.csw;
    };
    length_fixture off;
    off.cfg.rounds = 5;
    off.r.script = second_round;
    const length_result a = off.run();
    EXPECT_EQ(timed(off, "plan"), 1 + 4 + 3); // as prereg §3 has it: timed in every round
    EXPECT_EQ(a.logical_batches, 5 * 3);
    EXPECT_EQ(a.batches_not_run, 0);
    length_fixture on;
    on.cfg.rounds = 5;
    on.cfg.stop_missing = true;
    on.r.script = second_round;
    const length_result b = on.run();
    EXPECT_EQ(timed(on, "plan"), 1 + 4);
    EXPECT_EQ(timed(on, "twin"), 5);
    EXPECT_EQ(timed(on, "sentinel"), 5);
    EXPECT_EQ(b.logical_batches, 5 * 3 - 3);
    EXPECT_EQ(b.batches_not_run, 3);
    // The same cells are missing either way.
    for (const length_result *r : {&a, &b}) {
        EXPECT_TRUE(r->cells[0].missing);
        EXPECT_FALSE(r->cells[1].missing);
        EXPECT_EQ(r->cells[1].ns.size(), 5u);
        EXPECT_EQ(r->flagged_after_reruns, 1);
        EXPECT_FALSE(r->all_missing);
    }
    EXPECT_EQ(b.cells[0].ns.size(), 1u);
}

TEST(Harness, ARoundThatIsNotKeptStopsNoCandidate)
{
    length_fixture x;
    x.cfg.rounds = 2;
    x.cfg.stop_missing = true;
    x.r.script = [](const std::string &id, int k, batch &b) {
        if (id == "sentinel" && k == 0) {
            set_ns_per_call(b, 1110); // flag 6: round 0's first try is run again whole
        }
        b.csw = id == "plan" && k <= 3 ? 1 : b.csw; // the plan stays flagged in that try
    };
    const length_result res = x.run();
    EXPECT_EQ(res.round_reruns, 1);
    EXPECT_EQ(res.batches_not_run, 0);
    EXPECT_EQ(res.logical_batches, 3 * 3);
    EXPECT_FALSE(res.cells[0].missing);
    EXPECT_EQ(res.cells[0].ns.size(), 2u);
}

TEST(Harness, ALengthEndsOnceEveryCandidateIsMissing)
{
    length_fixture x;
    x.cfg.rounds = 4;
    x.cfg.stop_missing = true;
    x.r.script = [](const std::string &id, int, batch &b) { b.csw = id == "sentinel" ? 0 : 1; };
    const length_result res = x.run();
    EXPECT_FALSE(res.all_missing); // no round was lost: nothing to time again
    EXPECT_TRUE(res.cells[0].missing && res.cells[1].missing);
    EXPECT_EQ(res.logical_batches, 3);
    EXPECT_EQ(res.batches_not_run, 3 * 2);
    EXPECT_EQ(count_of(x.r.events(), "make sentinel"), 1);
}

TEST(Harness, RoundRerunSpinsThenPausesEachBatch)
{
    length_fixture x;
    x.cfg.rounds = 2;
    x.cfg.load_window_s = 1.5; // so that spin 1.5 opens the length and spin 1 is the round pause
    x.r.script = [](const std::string &id, int k, batch &b) {
        if (id == "sentinel" && k == 0) {
            set_ns_per_call(b, 1110); // clean, 11% off: flag 6
        }
    };
    const length_result res = x.run();
    EXPECT_EQ(res.round_reruns, 1);
    const auto ev = x.r.events();
    ASSERT_FALSE(ev.empty());
    EXPECT_EQ(ev.front(), "spin 1.5");
    EXPECT_EQ(count_of(ev, "spin 1.5"), 1);
    EXPECT_EQ(count_of(ev, "spin 1"), 1);
    EXPECT_EQ(window(ev, index_of(ev, "spin 1"), 5),
              (std::vector<std::string>{"spin 1", "make sentinel", "run sentinel", "spin 0.1",
                                        "time sentinel 128"}));
}

TEST(Harness, PreflightReferenceUsesThePausedProcedure)
{
    {
        // The probe with its one spin, then 31 batches with one spin each, and no spin of 0.3 s:
        // that one stays in fcp_aa.
        recorder r;
        const bench_env e = fake_env(r);
        candidate s{"sentinel", fake_factory(r, "sentinel"), 0};
        ref::SplitMix64 rng(3);
        const sentinel_preflight sp = run_sentinel_preflight(s, rng, session_config{}, e);
        ASSERT_TRUE(sp.ok);
        EXPECT_EQ(sp.ref.sentinel_m, 128u);
        std::vector<std::string> want = probe_events("sentinel", 0.1, 128);
        for (int i = 0; i < 31; ++i) {
            want.insert(want.end(), {"make sentinel", "run sentinel", "spin 0.1",
                                     "time sentinel 128", "release sentinel"});
        }
        EXPECT_EQ(r.events(), want);
        EXPECT_EQ(count_of(r.events(), "spin 0.3"), 0);
    }
    // The medians come from the accepted batches. Flags 1, 3 and 5 re-run a batch; flag 2 does
    // not, as there is no reference yet. Every try has its own spin.
    recorder r;
    r.script = [](const std::string &, int k, batch &b) {
        set_ns_per_call(b, 1000 + k);
        b.frequency_hz = 4.4e9 + k * 1e6;
        if (k == 3) {
            b.csw = 1;
        }
        if (k == 6) {
            b.pcycles = b.cycles - 1;
        }
        if (k == 9) {
            b.pageouts = 1;
        }
        if (k == 12) {
            b.frequency_hz = 0.9 * 4.4e9;
        }
    };
    const bench_env e = fake_env(r);
    candidate s{"sentinel", fake_factory(r, "sentinel"), 128};
    ref::SplitMix64 rng(3);
    const sentinel_preflight sp = run_sentinel_preflight(s, rng, session_config{}, e);
    ASSERT_TRUE(sp.ok);
    ASSERT_EQ(sp.batches.size(), 34u);
    EXPECT_EQ(sp.batches[3].flags, unsigned{kFlagContext});
    EXPECT_EQ(sp.batches[6].flags, unsigned{kFlagOffPCore});
    EXPECT_EQ(sp.batches[9].flags, unsigned{kFlagPageout});
    EXPECT_EQ(sp.batches[12].flags, 0u);
    std::vector<double> f, ns;
    for (int k = 0; k < 34; ++k) {
        if (k == 3 || k == 6 || k == 9) {
            continue;
        }
        batch b;
        b.m = 128;
        set_ns_per_call(b, 1000 + k);
        ns.push_back(b.ns_per_call());
        f.push_back(k == 12 ? 0.9 * 4.4e9 : 4.4e9 + k * 1e6);
    }
    EXPECT_DOUBLE_EQ(sp.ref.sentinel_ns, median(ns));
    EXPECT_DOUBLE_EQ(sp.ref.frequency_hz, median(f));
    EXPECT_EQ(count_of(r.events(), "spin 0.1"), 34);
}

TEST(Harness, ProbeSpinsOnceBeforeItsDoublings)
{
    recorder r;
    const bench_env e = fake_env(r);
    const candidate c{"sentinel", fake_factory(r, "sentinel"), 0};
    ref::SplitMix64 rng(5);
    EXPECT_EQ(probe_after_pause(c, rng, session_config{}, e), 128u);
    EXPECT_EQ(r.events(), probe_events("sentinel", 0.1, 128));
    // m is the first power of two whose batch reaches probe_min_ns: 64 calls of 1000 ns take
    // exactly 64000 ns.
    session_config cfg;
    cfg.probe_min_ns = 64000;
    EXPECT_EQ(probe_after_pause(c, rng, cfg, e), 64u);
    cfg.probe_min_ns = 64000.5;
    EXPECT_EQ(probe_after_pause(c, rng, cfg, e), 128u);
}

TEST(Harness, ZeroPausesKeepTheOldOrder)
{
    session_config cfg;
    cfg.batch_pause_s = 0;
    cfg.probe_pause_s = 0;
    {
        recorder r;
        const bench_env e = fake_env(r);
        candidate s{"sentinel", fake_factory(r, "sentinel"), 0};
        ref::SplitMix64 rng(3);
        const sentinel_preflight sp = run_sentinel_preflight(s, rng, cfg, e, 3);
        ASSERT_TRUE(sp.ok);
        std::vector<std::string> want = probe_events("sentinel", 0, 128);
        for (int i = 0; i < 3; ++i) {
            want.insert(want.end(),
                        {"make sentinel", "run sentinel", "time sentinel 128", "release sentinel"});
        }
        EXPECT_EQ(r.events(), want);
    }
    // run_length with both candidates probed in it: the only spin opens the length, and every
    // build is make, run, its timed calls, release.
    length_fixture x;
    x.cfg = cfg;
    x.cfg.rounds = 1;
    for (auto &c : x.cands) {
        c.m = 0;
    }
    x.run();
    const auto ev = x.r.events();
    std::vector<std::string> spins;
    for (const auto &v : ev) {
        if (v.rfind("spin ", 0) == 0) {
            spins.push_back(v);
        }
    }
    EXPECT_EQ(spins, std::vector<std::string>{"spin 1"});
    EXPECT_EQ(count_prefix(ev, "make "), 5); // two probes and three batches
    for (std::size_t i = 0; i < ev.size(); ++i) {
        if (ev[i].rfind("make ", 0) != 0) {
            continue;
        }
        const std::string id = ev[i].substr(5);
        ASSERT_LT(i + 3, ev.size());
        EXPECT_EQ(ev[i + 1], "run " + id);
        std::size_t j = i + 2;
        EXPECT_EQ(ev[j].rfind("time " + id + " ", 0), 0u) << ev[j];
        while (j < ev.size() && ev[j].rfind("time " + id + " ", 0) == 0) {
            ++j;
        }
        ASSERT_LT(j, ev.size());
        EXPECT_EQ(ev[j], "release " + id);
    }
}

TEST(Harness, ThresholdsAndPausesInForce)
{
    const thresholds th{};
    EXPECT_EQ(th.frequency_tol, 0.10);
    EXPECT_EQ(th.sentinel_tol, 0.10);
    EXPECT_EQ(th.max_csw, 0u);
    EXPECT_EQ(th.max_host_load, 0.5);
    const session_config s{};
    EXPECT_EQ(s.batch_pause_s, 0.1);
    EXPECT_EQ(s.probe_pause_s, 0.1);
    EXPECT_EQ(s.probe_min_ns, 100000.0);
    EXPECT_EQ(s.round_pause_s, 1.0);
    EXPECT_EQ(s.load_window_s, 1.0);
    EXPECT_EQ(s.rounds, 31);
    EXPECT_EQ(s.max_reruns, 3);
}

TEST(Harness, Flag6BoundaryIsStrict)
{
    // Values exact in binary: 6% of 1000 is 60, and 1060 - 1000 and 1000 - 940 are 60.
    EXPECT_FALSE(sentinel_off(1060, 1000, 0.06));
    EXPECT_FALSE(sentinel_off(940, 1000, 0.06));
    EXPECT_TRUE(sentinel_off(std::nextafter(1060.0, 2000.0), 1000, 0.06));
    EXPECT_TRUE(sentinel_off(std::nextafter(940.0, 0.0), 1000, 0.06));
    // Through run_length with the default thresholds: a clean sentinel 9% off keeps its round,
    // one 11% off re-runs it.
    for (const double off : {1.09, 0.91, 1.11, 0.89}) {
        length_fixture x;
        x.r.script = [off](const std::string &id, int k, batch &b) {
            if (id == "sentinel" && k == 0) {
                set_ns_per_call(b, 1000 * off);
            }
        };
        const length_result res = x.run();
        const bool far = std::fabs(off - 1) > 0.10;
        EXPECT_EQ(res.round_reruns, far ? 1 : 0) << off;
        ASSERT_FALSE(x.rows.empty());
        EXPECT_EQ(x.rows.front().id, "sentinel");
        EXPECT_EQ((x.rows.front().b.flags & kFlagSentinel) != 0, far) << off;
        EXPECT_FALSE(res.cells[0].missing) << off;
    }
}

TEST(Harness, SentinelStillFlaggedRaisesRoundFlag6)
{
    // Flag 3 on all four tries of round 0's first sentinel: no clean time to judge, so the round
    // carries flag 6 and is re-run. It costs no cell.
    length_fixture x;
    x.r.script = [](const std::string &id, int k, batch &b) {
        if (id == "sentinel" && k < 4) {
            b.csw = 1;
        }
    };
    const length_result res = x.run();
    EXPECT_EQ(res.round_reruns, 1);
    EXPECT_EQ(res.batch_reruns, 3);
    EXPECT_FALSE(res.all_missing);
    for (const auto &c : res.cells) {
        EXPECT_FALSE(c.missing) << c.id;
        EXPECT_EQ(c.ns.size(), 1u) << c.id;
    }
    const ledger_row *last_sentinel = nullptr;
    const ledger_row *marker = nullptr;
    for (const auto &row : x.rows) {
        if (row.round_try != 0) {
            continue;
        }
        if (row.id == "sentinel") {
            last_sentinel = &row;
        } else if (row.id == "round") {
            marker = &row;
        }
    }
    ASSERT_NE(last_sentinel, nullptr);
    EXPECT_EQ(last_sentinel->batch_try, 3);
    EXPECT_FALSE(last_sentinel->accepted);
    EXPECT_NE(last_sentinel->b.flags & kFlagContext, 0u);
    ASSERT_NE(marker, nullptr);
    EXPECT_NE(marker->b.flags & kFlagSentinel, 0u);
}

TEST(Harness, VoidBCountsLogicalBatchesWithTheSentinel)
{
    {
        // One round re-run on flag 6 (the sentinel clean but 11% off, so not flagged) and the plan
        // still flagged after its re-runs in the first try: 2 round tries x 3 logical batches.
        length_fixture x;
        x.r.script = [](const std::string &id, int k, batch &b) {
            if (id == "sentinel" && k == 0) {
                set_ns_per_call(b, 1110);
            }
            if (id == "plan" && k < 4) {
                b.csw = 1;
            }
        };
        const length_result res = x.run();
        EXPECT_EQ(res.round_reruns, 1);
        EXPECT_EQ(res.logical_batches, 6);
        EXPECT_EQ(res.flagged_after_reruns, 1);
        EXPECT_EQ(res.sentinel_flagged_after_reruns, 0);
    }
    // The sentinel still flagged on all four tries of round 0's first try.
    length_fixture x;
    x.r.script = [](const std::string &id, int k, batch &b) {
        if (id == "sentinel" && k < 4) {
            b.csw = 1;
        }
    };
    const length_result res = x.run();
    EXPECT_EQ(res.round_reruns, 1);
    EXPECT_EQ(res.logical_batches, 6);
    EXPECT_EQ(res.flagged_after_reruns, 0);
    EXPECT_EQ(res.sentinel_flagged_after_reruns, 1);
}

TEST(Aa, ValuesInForce)
{
    aa::run_settings run;
    run.max_load15 = 1.5;
    run.lengths = 69;
    run.lengths_sha256 = std::string(builtin_lengths_sha256());
    const aa::key_values want{
        {"frequency_tol", "0.1"},
        {"sentinel_tol", "0.1"},
        {"max_csw", "0"},
        {"max_host_load", "0.5"},
        {"rounds", "31"},
        {"max_reruns", "3"},
        {"batch_pause_s", "0.1"},
        {"batch_pause_kind", "spin"},
        {"batch_pause_place", "untimed_then_pause_then_timed"},
        {"probe_pause_s", "0.1"},
        {"probe_pause_place", "once_before_first_doubling"},
        {"probe_min_ns", "100000"},
        {"round_pause_s", "1 (spin)"},
        {"load_window_s", "1 (spin opens each length)"},
        {"ref_batches", "31"},
        {"ref_warm_s", "0.3"},
        {"ref_frequency_guard", "4.415e9 0.01"},
        {"sentinel_n", "1024"},
        {"flag6_extra_trigger", "1"},
        {"void_b", "logical_batches_with_sentinel"},
        {"seed", "0x4643504141545731"},
        {"bootstrap_seed", "0x4643504141425331"},
        {"bootstrap_reps", "10000"},
        {"bound", "0.01"},
        {"coverage_min_present", "20"},
        {"coverage_max_missing", "0.10"},
        {"coverage_max_band_missing", "0.25"},
        {"bands", "8,256,4096,65536,1048576"},
        {"max_load15", "1.5"},
        {"lengths", "69"},
        {"lengths_sha256", "0e59170134deb2c12654d35cb18490f7be23629dfbde216e5bb08552694e81c3"},
        {"battery_gate",
         "AC Power, ExternalConnected 1, InstantAmperage 0 to 100 mA, FullyCharged 1 or IsCharging "
         "0, InstantAmperage or ExternalConnected unread fails, FullyCharged and IsCharging both "
         "unread fails, adapter watts recorded not checked"},
        {"battery_during", "ExternalConnected 1 and InstantAmperage -100 to 100 mA, read before "
                           "each length and at the end, one per UpdateTime, listed with no "
                           "threshold"},
        {"deviation", "5"},
    };
    EXPECT_EQ(aa::values_in_force(session_config{}, run), want);
    // The stdout line: "values ", then "key value" pairs separated by "; ", on one line.
    const std::string line = aa::values_line(want);
    EXPECT_EQ(line.rfind("values frequency_tol 0.1; sentinel_tol 0.1; max_csw 0; ", 0), 0u) << line;
    EXPECT_NE(line.find("; round_pause_s 1 (spin); load_window_s 1 (spin opens each length); "),
              std::string::npos)
        << line;
    EXPECT_GE(line.size(), 13u);
    EXPECT_EQ(line.substr(line.size() < 13 ? 0 : line.size() - 13), "; deviation 5");
    // No value holds the line's separator, so the line splits back into the values.
    for (const auto &kv : want) {
        EXPECT_EQ(kv.second.find("; "), std::string::npos) << kv.first;
    }
    EXPECT_EQ(line.find('\n'), std::string::npos);
    EXPECT_EQ(line.find('\t'), std::string::npos);
}

TEST(Aa, ReferenceFrequencyGuard)
{
    EXPECT_EQ(aa::kRefFrequencyHz, 4.415e9);
    EXPECT_EQ(aa::kRefFrequencyTol, 0.01);
    EXPECT_TRUE(aa::ref_frequency_ok(4.415e9));
    EXPECT_FALSE(aa::ref_frequency_ok(4.415e9 * 0.989));
    EXPECT_TRUE(aa::ref_frequency_ok(4.415e9 * 0.991));
    EXPECT_FALSE(aa::ref_frequency_ok(4.415e9 * 1.011));
    EXPECT_TRUE(aa::ref_frequency_ok(4.415e9 * 1.009));
    // A reference at the low P-core level, or with no frequency, never passes.
    EXPECT_FALSE(aa::ref_frequency_ok(4.043e9));
    EXPECT_FALSE(aa::ref_frequency_ok(0));
    EXPECT_FALSE(aa::ref_frequency_ok(std::nan("")));
}

// ---- The ledger's pause_us and layout columns -------------------------------------------------

// A spin that takes 37 ticks (about 1.5 us on the Mac) more than it was asked for, and untimed
// calls of 1000 ticks each: a pause_us that matches the clock's spin then matches neither a value
// taken from the session nor a clock bracket that also holds make or the untimed call.
constexpr std::uint64_t kSpinExtraTicks = 37;
constexpr std::uint64_t kRunTicks = 1000;

void slow_spin(recorder &r, bench_env &e)
{
    r.run_ticks = kRunTicks;
    e.spin = [&r](double s) {
        r.log.push_back(spin_event(s));
        r.advance(ticks_for(s) + kSpinExtraTicks);
    };
}

double spun_us(double s)
{
    return ticks_to_ns(ticks_for(s) + kSpinExtraTicks) / 1e3;
}

TEST(Harness, PauseUsIsTheMeasuredSpin)
{
    recorder r;
    bench_env e = fake_env(r);
    slow_spin(r, e);
    const candidate c{"plan", fake_factory(r, "plan"), 8};
    ref::SplitMix64 rng(1);
    session_config cfg;
    for (const double s : {0.1, 0.25}) {
        cfg.batch_pause_s = s;
        const double got = build_and_time(c, rng, cfg, e).pause_us;
        EXPECT_DOUBLE_EQ(got, spun_us(s)) << s;
        EXPECT_NE(got, s * 1e6) << s;
    }
    cfg.batch_pause_s = 0;
    EXPECT_EQ(build_and_time(c, rng, cfg, e).pause_us, 0.0);
    // Every batch row of the ledger carries it, and a round's marker row has 0.
    length_fixture x;
    slow_spin(x.r, x.e);
    x.r.script = [](const std::string &id, int k, batch &b) {
        if (id == "sentinel" && k == 0) {
            set_ns_per_call(b, 1110);
        }
    };
    x.run();
    ASSERT_FALSE(x.rows.empty());
    for (const auto &row : x.rows) {
        if (row.id == "round") {
            EXPECT_EQ(row.b.pause_us, 0.0);
        } else {
            EXPECT_DOUBLE_EQ(row.b.pause_us, spun_us(0.1)) << row.id;
        }
    }
}

TEST(Harness, BatchCarriesItsLayout)
{
    recorder r;
    r.layout = "arena@0x1000;in_re@0x2000+s3";
    const bench_env e = fake_env(r);
    const candidate c{"plan", fake_factory(r, "plan"), 8};
    ref::SplitMix64 rng(1);
    EXPECT_EQ(build_and_time(c, rng, session_config{}, e).layout, r.layout);
    length_fixture x;
    x.r.layout = "fake@0x40";
    x.r.script = [](const std::string &id, int k, batch &b) {
        if (id == "sentinel" && k == 0) {
            set_ns_per_call(b, 1110);
        }
    };
    x.run();
    ASSERT_FALSE(x.rows.empty());
    for (const auto &row : x.rows) {
        EXPECT_EQ(row.b.layout, row.id == "round" ? "" : "fake@0x40") << row.id;
    }
}

TEST(Harness, LayoutTextFormat)
{
    // name@0x<base in hex>, then +s<slot> for a placed buffer, with ';' between allocations.
    const std::vector<alloc_record> a{
        {"arena", reinterpret_cast<const void *>(std::uintptr_t{0x10040}), -1},
        {"in_re", reinterpret_cast<const void *>(std::uintptr_t{0x2a080}), 3},
        {"w_im", reinterpret_cast<const void *>(std::uintptr_t{0x3000}), 31},
    };
    EXPECT_EQ(layout_text(a), "arena@0x10040;in_re@0x2a080+s3;w_im@0x3000+s31");
    EXPECT_EQ(layout_text({}), "");
}

// The plan's work buffer length, from the blob as plan_factory loads it.
std::uint64_t work_elems(const std::vector<std::uint8_t> &blob)
{
    const std::uint64_t size = fcp_arena_size(blob.size());
    void *arena = std::aligned_alloc(FCP_ARENA_ALIGN, static_cast<std::size_t>(size));
    const fcp_plan *plan = nullptr;
    EXPECT_EQ(fcp_load(blob.size(), blob.data(), size, arena, &plan), FCP_OK);
    const std::uint64_t w = plan != nullptr ? fcp_plan_work_elems(plan) : 0;
    std::free(arena);
    return w;
}

std::shared_ptr<const std::vector<std::uint8_t>> blob_of(std::uint64_t n)
{
    return std::make_shared<const std::vector<std::uint8_t>>(planner::plan_blob(n, false, false));
}

TEST(Harness, PlanFactoryDrawsAsBefore)
{
    // make() draws one below(kOffsetSlots) per placed buffer, four, or six with work buffers, and
    // nothing else: recording the layout changes no draw. The plan of 16 has no work buffers and
    // the others have them; both kinds must be seen, so the four-draw case stays covered.
    const std::uint64_t ns[] = {16, 64, 168, 1024, 16384};
    bool saw_work = false, saw_none = false;
    for (std::uint64_t n : ns) {
        const auto blob = blob_of(n);
        const bool work = work_elems(*blob) != 0;
        (work ? saw_work : saw_none) = true;
        const int draws = work ? 6 : 4;
        ref::SplitMix64 rng(0x5EED + n), fresh(0x5EED + n);
        instance inst = plan_factory(blob)(rng);
        inst.release();
        for (int i = 0; i < draws; ++i) {
            fresh.below(kOffsetSlots);
        }
        EXPECT_EQ(rng.next(), fresh.next()) << n;
    }
    EXPECT_TRUE(saw_work);
    EXPECT_TRUE(saw_none);
}

struct layout_entry {
    std::string name;
    std::uint64_t base = 0;
    int slot = -1;
};

std::vector<layout_entry> parse_layout(const std::string &s)
{
    std::vector<layout_entry> out;
    std::size_t i = 0;
    while (i < s.size()) {
        std::size_t j = s.find(';', i);
        if (j == std::string::npos) {
            j = s.size();
        }
        const std::string tok = s.substr(i, j - i);
        i = j + 1;
        layout_entry ent;
        const std::size_t at = tok.find("@0x");
        if (at == std::string::npos) {
            ent.name = tok;
            out.push_back(ent);
            continue;
        }
        ent.name = tok.substr(0, at);
        const std::size_t plus = tok.find("+s", at);
        const std::string hex =
            tok.substr(at + 3, plus == std::string::npos ? std::string::npos : plus - at - 3);
        ent.base = std::strtoull(hex.c_str(), nullptr, 16);
        if (plus != std::string::npos) {
            ent.slot = std::atoi(tok.c_str() + plus + 2);
        }
        out.push_back(ent);
    }
    return out;
}

TEST(Harness, PlanFactoryLayoutNamesEveryAllocation)
{
    // As above, 16 has no work buffers, so its layout has five entries; both kinds must be seen.
    const std::uint64_t ns[] = {16, 64, 1024, 16384};
    bool saw_work = false, saw_none = false;
    for (std::uint64_t n : ns) {
        const auto blob = blob_of(n);
        const bool work = work_elems(*blob) != 0;
        (work ? saw_work : saw_none) = true;
        ref::SplitMix64 rng(0xA11C + n), fresh(0xA11C + n);
        instance inst = plan_factory(blob)(rng);
        const std::string text = inst.layout;
        inst.release();
        std::vector<std::string> names{"arena", "in_re", "in_im", "out_re", "out_im"};
        if (work) {
            names.insert(names.end(), {"w_re", "w_im"});
        }
        const std::vector<layout_entry> got = parse_layout(text);
        ASSERT_EQ(got.size(), names.size()) << n << ": " << text;
        for (std::size_t i = 0; i < names.size(); ++i) {
            EXPECT_EQ(got[i].name, names[i]) << n << ": " << text;
            EXPECT_NE(got[i].base, 0u) << n << ": " << text;
            if (i == 0) {
                EXPECT_EQ(got[i].slot, -1) << n << ": " << text;
                EXPECT_EQ(got[i].base % FCP_ARENA_ALIGN, 0u) << n << ": " << text;
            } else {
                // The slots are the draws, in order.
                EXPECT_EQ(got[i].slot, static_cast<int>(fresh.below(kOffsetSlots)))
                    << n << ": " << text;
                EXPECT_EQ(got[i].base % 128, 0u) << n << ": " << text;
            }
        }
    }
    EXPECT_TRUE(saw_work);
    EXPECT_TRUE(saw_none);
}

// ---- M4: the probe in the ledger, and blobs read from a file before each batch -----------------

TEST(Harness, ProbeBatchesGoToTheSink)
{
    recorder r;
    r.layout = "fake@0x40";
    const bench_env e = fake_env(r);
    const candidate c{"sentinel", fake_factory(r, "sentinel"), 0};
    ref::SplitMix64 rng(5);
    std::vector<std::pair<int, batch>> got;
    const std::uint64_t m = probe_after_pause(
        c, rng, session_config{}, e, [&](int d, const batch &b) { got.emplace_back(d, b); });
    // 1000 ns per call: m = 128, so eight doublings, m = 1, 2, ..., 128.
    EXPECT_EQ(m, 128u);
    ASSERT_EQ(got.size(), 8u);
    for (std::size_t i = 0; i < got.size(); ++i) {
        EXPECT_EQ(got[i].first, static_cast<int>(i));
        EXPECT_EQ(got[i].second.m, std::uint64_t{1} << i);
        EXPECT_EQ(got[i].second.layout, "fake@0x40");
        // The spin before the first doubling, as the clock measured it; none before the others.
        EXPECT_DOUBLE_EQ(got[i].second.pause_us, i == 0 ? ticks_to_ns(ticks_for(0.1)) / 1e3 : 0.0);
    }
    // The sink changes nothing the probe does.
    EXPECT_EQ(r.events(), probe_events("sentinel", 0.1, 128));
    const ledger_row row = probe_row(1024, "plan", 3, got[3].second);
    EXPECT_EQ(row.n, 1024u);
    EXPECT_EQ(row.round, kProbeRound);
    EXPECT_EQ(row.round_try, 0);
    EXPECT_EQ(row.id, "plan");
    EXPECT_EQ(row.batch_try, 3);
    EXPECT_EQ(row.b.m, 8u);
    EXPECT_FALSE(row.accepted);
}

TEST(Harness, RunLengthLedgersTheProbesItRuns)
{
    length_fixture x;
    for (auto &c : x.cands) {
        c.m = 0;
    }
    x.run();
    // 2000 ns per call: m = 64, seven doublings each, the plan's before the twin's, before round 1.
    ASSERT_GE(x.rows.size(), 14u);
    for (std::size_t i = 0; i < 14; ++i) {
        const ledger_row &row = x.rows[i];
        EXPECT_EQ(row.round, kProbeRound) << i;
        EXPECT_EQ(row.id, i < 7 ? "plan" : "twin") << i;
        EXPECT_EQ(row.batch_try, static_cast<int>(i % 7)) << i;
        EXPECT_EQ(row.b.m, std::uint64_t{1} << (i % 7)) << i;
        EXPECT_EQ(row.n, 64u) << i;
        EXPECT_FALSE(row.accepted) << i;
    }
    for (std::size_t i = 14; i < x.rows.size(); ++i) {
        EXPECT_NE(x.rows[i].round, kProbeRound) << i;
    }
    // Candidates probed already add no rows.
    length_fixture y;
    y.run();
    for (const auto &row : y.rows) {
        EXPECT_NE(row.round, kProbeRound);
    }
}

// Overwrites path with these bytes (write_blob_file never overwrites).
void overwrite(const std::string &path, const std::vector<std::uint8_t> &bytes)
{
    std::FILE *f = std::fopen(path.c_str(), "wb");
    ASSERT_NE(f, nullptr);
    ASSERT_EQ(std::fwrite(bytes.data(), 1, bytes.size(), f), bytes.size());
    ASSERT_EQ(std::fclose(f), 0);
}

TEST(Harness, PlanFileFactoryReadsTheFileForEveryInstance)
{
    const auto blob = blob_of(64);
    blob_dir dir;
    const std::string path = dir.write("64.blob", *blob);
    const factory f = plan_file_factory(path, blob->size());
    // It draws what plan_factory draws, and its layout names the same allocations.
    ref::SplitMix64 a(0xF11E), b(0xF11E);
    instance from_file = f(a);
    instance from_memory = plan_factory(blob)(b);
    EXPECT_EQ(a.next(), b.next());
    EXPECT_EQ(parse_layout(from_file.layout).size(), parse_layout(from_memory.layout).size());
    from_file.release();
    from_memory.release();
    // Each make() reads the file again: one byte more or less, and it refuses.
    std::vector<std::uint8_t> longer = *blob;
    longer.push_back(0);
    overwrite(path, longer);
    EXPECT_THROW(f(a), std::runtime_error);
    overwrite(path, std::vector<std::uint8_t>(blob->begin(), blob->end() - 1));
    EXPECT_THROW(f(a), std::runtime_error);
    // The right bytes again, and it loads.
    overwrite(path, *blob);
    instance again = f(a);
    EXPECT_FALSE(again.layout.empty());
    again.release();
    // A file that is not there.
    EXPECT_THROW(plan_file_factory(dir.path() + "/missing.blob", blob->size())(a),
                 std::runtime_error);
}

TEST(Harness, BlobFilesAreNeverOverwrittenAndGoWithTheirDirectory)
{
    const auto blob = blob_of(16);
    std::string path, dir_path;
    {
        blob_dir dir;
        dir_path = dir.path();
        EXPECT_NE(dir_path.find("fcp-blobs-"), std::string::npos);
        path = dir.write("16.blob", *blob);
        EXPECT_EQ(path, dir_path + "/16.blob");
        EXPECT_THROW(dir.write("16.blob", std::vector<std::uint8_t>{1, 2, 3}), std::runtime_error);
        EXPECT_THROW(write_blob_file(dir_path, "16.blob", *blob), std::runtime_error);
        // The refused writes left the file as it was.
        instance inst =
            plan_file_factory(path, blob->size())(*std::make_unique<ref::SplitMix64>(1));
        inst.release();
    }
    EXPECT_EQ(std::fopen(path.c_str(), "rb"), nullptr);
    EXPECT_EQ(std::fopen(dir_path.c_str(), "rb"), nullptr);
}

TEST(Harness, ATransientFileGoesWithTheLastCopyOfItsFactory)
{
    namespace fs = std::filesystem;
    const auto blob = blob_of(64);
    ref::SplitMix64 rng(5);
    std::string dir_path;
    {
        const blob_dir dir;
        dir_path = dir.path();
        const fs::path file = fs::path(dir_path) / "p1.blob";
        factory kept;
        {
            const factory f = dir.transient("p1.blob", *blob);
            EXPECT_EQ(fs::file_size(file), blob->size());
            EXPECT_THROW(dir.transient("p1.blob", *blob), std::runtime_error);
            EXPECT_TRUE(fs::exists(file)); // the refused one left it alone
            kept = f;
        }
        // Every make() reads the file, whichever copy of the factory it is called on.
        for (int i = 0; i < 2; ++i) {
            instance inst = kept(rng);
            EXPECT_FALSE(inst.layout.empty());
            inst.release();
        }
        EXPECT_TRUE(fs::exists(file));
        kept = nullptr;
        EXPECT_FALSE(fs::exists(file));
        EXPECT_TRUE(fs::is_empty(dir_path));
    }
    EXPECT_FALSE(fs::exists(dir_path));
}

} // namespace
} // namespace fcp::bench

namespace fcp::bench {

// ---- Deviation 5's battery rule (bench/power.hpp) -------------------------------------------

namespace {

// A full battery on external power, holding at 0 mA, on a 35 W adapter.
power_sample idle_battery(double ia_ma = 0, double update_time = 1000)
{
    power_sample p;
    p.instant_amperage_ma = ia_ma;
    p.external_connected = 1;
    p.fully_charged = 1;
    p.is_charging = 0;
    p.current_capacity = 100;
    p.adapter_watts_ips = 35;
    p.update_time = update_time;
    return p;
}

power_row before_length(int pos, std::uint64_t n, const power_sample &p)
{
    power_row r;
    r.sample = pos;
    r.kind = "length_start";
    r.pos = pos;
    r.n = n;
    r.p = p;
    return r;
}

power_row final_read(const power_sample &p)
{
    power_row r;
    r.kind = "final";
    r.p = p;
    return r;
}

} // namespace

TEST(BatteryRule, IdleGateAcceptsAFullOrHoldingBattery)
{
    EXPECT_TRUE(battery_idle(idle_battery()).ok);
    // Holding below full: not charging, at a few mA.
    power_sample holding = idle_battery(40);
    holding.fully_charged = 0;
    holding.current_capacity = 80;
    EXPECT_TRUE(battery_idle(holding).ok);
    // Full, with IsCharging still set: FullyCharged is enough.
    power_sample full = idle_battery(0);
    full.is_charging = 1;
    EXPECT_TRUE(battery_idle(full).ok);
    // The adapter's watts are recorded, not checked: 17 W and an unread wattage pass alike.
    power_sample w17 = idle_battery();
    w17.adapter_watts_ips = 17;
    EXPECT_TRUE(battery_idle(w17).ok);
    power_sample wna = idle_battery();
    wna.adapter_watts_ips = kUnread;
    EXPECT_TRUE(battery_idle(wna).ok);
    EXPECT_EQ(battery_idle(idle_battery()).name, "battery_idle");
}

TEST(BatteryRule, IdleGateBoundsAreInclusive)
{
    EXPECT_TRUE(battery_idle(idle_battery(0)).ok);
    EXPECT_TRUE(battery_idle(idle_battery(100)).ok);
    EXPECT_FALSE(battery_idle(idle_battery(101)).ok);
    EXPECT_FALSE(battery_idle(idle_battery(-1)).ok);
    battery_rule_values v;
    v.gate_max_ma = 50;
    EXPECT_FALSE(battery_idle(idle_battery(60), v).ok);
}

TEST(BatteryRule, IdleGateRefusesChargingDrainingOffPowerAndUnread)
{
    // m1-aa-6's preflight: charging at +2495 mA.
    power_sample charging = idle_battery(2495);
    charging.fully_charged = 0;
    charging.is_charging = 1;
    EXPECT_FALSE(battery_idle(charging).ok);
    // A trickle while still charging.
    power_sample trickle = idle_battery(50);
    trickle.fully_charged = 0;
    trickle.is_charging = 1;
    EXPECT_FALSE(battery_idle(trickle).ok);
    // Draining on AC, as a weak adapter can.
    EXPECT_FALSE(battery_idle(idle_battery(-207)).ok);
    power_sample off = idle_battery();
    off.external_connected = 0;
    EXPECT_FALSE(battery_idle(off).ok);
    // Unread fields fail: a Mac with no battery reads every field unread.
    EXPECT_FALSE(battery_idle(power_sample{}).ok);
    power_sample no_ia = idle_battery();
    no_ia.instant_amperage_ma = kUnread;
    EXPECT_FALSE(battery_idle(no_ia).ok);
    power_sample no_ext = idle_battery();
    no_ext.external_connected = kUnread;
    EXPECT_FALSE(battery_idle(no_ext).ok);
    power_sample no_state = idle_battery();
    no_state.fully_charged = kUnread;
    no_state.is_charging = kUnread;
    EXPECT_FALSE(battery_idle(no_state).ok);
    // One of FullyCharged and IsCharging is enough, as in clock-diag-2's idle gate: FullyCharged
    // unread with IsCharging 0 passes, and IsCharging unread with FullyCharged 1 passes.
    power_sample no_full = idle_battery();
    no_full.fully_charged = kUnread;
    EXPECT_TRUE(battery_idle(no_full).ok);
    power_sample no_charging = idle_battery();
    no_charging.is_charging = kUnread;
    EXPECT_TRUE(battery_idle(no_charging).ok);
    no_charging.fully_charged = 0;
    EXPECT_FALSE(battery_idle(no_charging).ok);
}

TEST(BatteryRule, IdleGateDetailShowsTheFieldsAndTheWatts)
{
    EXPECT_EQ(battery_idle(idle_battery()).detail,
              "InstantAmperage 0 mA, ExternalConnected 1, FullyCharged 1, IsCharging 0, "
              "CurrentCapacity 100, adapter 35 W");
    EXPECT_EQ(battery_idle(power_sample{}).detail,
              "InstantAmperage NA mA, ExternalConnected NA, FullyCharged NA, IsCharging NA, "
              "CurrentCapacity NA, adapter NA W");
}

TEST(BatteryRule, InConditionIsTheBandOnExternalPower)
{
    EXPECT_TRUE(battery_in_condition(idle_battery(0)));
    EXPECT_TRUE(battery_in_condition(idle_battery(-100)));
    EXPECT_TRUE(battery_in_condition(idle_battery(100)));
    EXPECT_FALSE(battery_in_condition(idle_battery(-101)));
    EXPECT_FALSE(battery_in_condition(idle_battery(101)));
    // During a session the charge state is not part of it: a top-up at +60 mA is in condition.
    power_sample topup = idle_battery(60);
    topup.fully_charged = 0;
    topup.is_charging = 1;
    EXPECT_TRUE(battery_in_condition(topup));
    power_sample off = idle_battery();
    off.external_connected = 0;
    EXPECT_FALSE(battery_in_condition(off));
    power_sample no_ia = idle_battery();
    no_ia.instant_amperage_ma = kUnread;
    EXPECT_FALSE(battery_in_condition(no_ia));
    power_sample no_ext = idle_battery();
    no_ext.external_connected = kUnread;
    EXPECT_FALSE(battery_in_condition(no_ext));
    // The watts are not part of it.
    power_sample w17 = idle_battery();
    w17.adapter_watts_ips = 17;
    EXPECT_TRUE(battery_in_condition(w17));
}

TEST(BatteryRule, ReportCountsDistinctUpdatesAndTheFirstReadDecides)
{
    // Five reads: updates 1000 (twice), 2000 (twice, the first out of condition), and one read
    // with no UpdateTime, which counts on its own.
    power_sample unread_time = idle_battery(0, kUnread);
    const std::vector<power_row> reads{
        before_length(1, 10584, idle_battery(0, 1000)),
        before_length(2, 1024, idle_battery(500, 1000)), // same update: the first read decided
        before_length(3, 25, idle_battery(-300, 2000)),
        before_length(4, 1344, idle_battery(0, 2000)),
        final_read(unread_time),
    };
    const battery_report r = summarise_battery(idle_battery(), reads);
    EXPECT_EQ(r.reads, 5);
    EXPECT_EQ(r.updates, 3);
    EXPECT_EQ(r.updates_in, 2);
    EXPECT_DOUBLE_EQ(r.share_in, 2.0 / 3.0);
    // Every read out of condition is listed, the second read of an update included.
    EXPECT_EQ(r.out_of_condition,
              (std::vector<std::string>{
                  "battery out of condition before n 1024 (length 2): InstantAmperage 500 mA, "
                  "ExternalConnected 1",
                  "battery out of condition before n 25 (length 3): InstantAmperage -300 mA, "
                  "ExternalConnected 1",
              }));
    EXPECT_TRUE(r.watts_changes.empty());
}

TEST(BatteryRule, ReportListsWattsChangesFromTheGateOn)
{
    power_sample w17 = idle_battery(0, 3000);
    w17.adapter_watts_ips = 17;
    power_sample wna = idle_battery(0, 4000);
    wna.adapter_watts_ips = kUnread;
    power_sample off = idle_battery(0, 5000);
    off.external_connected = 0;
    off.adapter_watts_ips = kUnread;
    const std::vector<power_row> reads{
        before_length(1, 10584, idle_battery(0, 1000)),
        before_length(2, 1024, w17),
        before_length(3, 25, w17),
        before_length(4, 1344, wna),
        final_read(off),
    };
    power_sample gate = idle_battery(0, 900);
    const battery_report r = summarise_battery(gate, reads);
    EXPECT_EQ(r.watts_changes, (std::vector<std::string>{
                                   "adapter watts changed before n 1024 (length 2): 35 W to 17 W",
                                   "adapter watts changed before n 1344 (length 4): 17 W to NA",
                               }));
    EXPECT_EQ(r.out_of_condition,
              (std::vector<std::string>{
                  "battery out of condition after the last length: InstantAmperage 0 mA, "
                  "ExternalConnected 0",
              }));
    // A gate on 17 W makes the first read on 35 W a change.
    gate.adapter_watts_ips = 17;
    EXPECT_EQ(summarise_battery(gate, {before_length(1, 10584, idle_battery())}).watts_changes,
              (std::vector<std::string>{
                  "adapter watts changed before n 10584 (length 1): 17 W to 35 W",
              }));
}

TEST(BatteryRule, ReportLines)
{
    const std::vector<power_row> reads{
        before_length(1, 10584, idle_battery(0, 1000)),
        before_length(2, 1024, idle_battery(2000, 2000)),
        final_read(idle_battery(0, 3000)),
    };
    EXPECT_EQ(battery_report_lines(summarise_battery(idle_battery(), reads)),
              (std::vector<std::string>{
                  "battery: 3 reads, 3 distinct updates, 2 in condition, share 0.6667 "
                  "(information; no threshold applies)",
                  "battery out of condition before n 1024 (length 2): InstantAmperage 2000 mA, "
                  "ExternalConnected 1",
              }));
    EXPECT_EQ(battery_report_lines(summarise_battery(idle_battery(), {})),
              (std::vector<std::string>{
                  "battery: 0 reads, 0 distinct updates, 0 in condition, share NA "
                  "(information; no threshold applies)",
              }));
}

// Entry 17: the reads during a part. Those out of condition one after another are one line.
TEST(BatteryRule, ReportFoldsAStretchOfReadsDuringAPart)
{
    auto during = [](double h, const power_sample &p) {
        power_row r = before_length(1, 966056, p);
        r.kind = "during";
        r.t_us = h * 3.6e9;
        return r;
    };
    auto off = [](double ia_ma, double update_time) {
        power_sample p = idle_battery(ia_ma, update_time);
        p.external_connected = 0;
        p.adapter_watts_ips = kUnread;
        return p;
    };
    const std::vector<power_row> reads{
        before_length(1, 966056, idle_battery(0, 1000)),
        during(1.0, idle_battery(0, 2000)),
        during(2.75, off(-700, 3000)),
        during(2.77, off(-1900, 4000)),
        during(8.5, idle_battery(2234, 5000)), // back on the charger, and charging
        during(9.0, idle_battery(0, 6000)),
        during(9.5, idle_battery(-300, 7000)),
        during(10.0, idle_battery(0, 8000)),
        during(16.3, off(-500, 9000)),
        final_read(off(-500, 9000)),
    };
    const battery_report r = summarise_battery(idle_battery(), reads);
    EXPECT_EQ(r.reads, 10);
    EXPECT_EQ(r.updates, 9);
    EXPECT_EQ(r.updates_in, 4);
    EXPECT_EQ(r.out_of_condition,
              (std::vector<std::string>{
                  "battery out of condition from 2.75 h to 8.50 h into the attempt, 3 reads: "
                  "InstantAmperage -1900 to 2234 mA, ExternalConnected 0 to 1",
                  "battery out of condition 9.50 h into the attempt: InstantAmperage -300 mA, "
                  "ExternalConnected 1",
                  "battery out of condition 16.30 h into the attempt: InstantAmperage -500 mA, "
                  "ExternalConnected 0",
                  "battery out of condition after the last length: InstantAmperage -500 mA, "
                  "ExternalConnected 0",
              }));
    EXPECT_EQ(r.watts_changes, (std::vector<std::string>{
                                   "adapter watts changed 2.75 h into the attempt: 35 W to NA",
                                   "adapter watts changed 8.50 h into the attempt: NA to 35 W",
                                   "adapter watts changed 16.30 h into the attempt: 35 W to NA",
                               }));
    // A stretch still open at the end, with reads that failed.
    const battery_report u =
        summarise_battery(idle_battery(), {during(1.0, power_sample{}), during(1.5, off(-40, 1)),
                                           during(2.0, power_sample{})});
    EXPECT_EQ(u.out_of_condition,
              (std::vector<std::string>{
                  "battery out of condition from 1.00 h to 2.00 h into the attempt, 3 reads: "
                  "InstantAmperage -40 or NA mA, ExternalConnected 0 or NA",
              }));
    const battery_report none = summarise_battery(idle_battery(), {during(1.0, power_sample{})});
    EXPECT_EQ(none.out_of_condition,
              (std::vector<std::string>{
                  "battery out of condition 1.00 h into the attempt: InstantAmperage NA mA, "
                  "ExternalConnected NA",
              }));
}

// The time asleep only grows with sleep: two readings a moment apart agree to well under 1 ms.
TEST(Clock, TheTimeAsleepStandsStillWhileTheMacIsAwake)
{
    const double a = ticks_to_ns(asleep_ticks()), b = ticks_to_ns(asleep_ticks());
    EXPECT_NEAR(a, b, 1e6);
}

// The load check judges the reading a tool took as it started, so that the tool's own work before
// the preflight (four minutes of checking plans, for Stage B's list) cannot refuse its start.
TEST(Preflight, TheLoadIsJudgedAsTheToolStarted)
{
    const load_reading low{1.2, 1.3, 1.43, true}, high{2.0, 1.7, 1.55, true}, none;
    const check c = load_check(low, high, 1.5);
    EXPECT_TRUE(c.ok);
    EXPECT_EQ(c.name, "load_average");
    EXPECT_EQ(c.detail, "1/5/15 min 1.20 1.30 1.43 as the tool started (15-min limit 1.50); "
                        "2.00 1.70 1.55 now");
    EXPECT_FALSE(load_check(high, low, 1.5).ok); // a Mac that was busy is not let in later
    EXPECT_TRUE(load_check(low, none, 1.5).ok);
    // A tool that took no reading is judged on the preflight's, as before.
    EXPECT_TRUE(load_check(none, low, 1.5).ok);
    EXPECT_FALSE(load_check(none, high, 1.5).ok);
    EXPECT_EQ(load_check(none, high, 1.5).detail, "1/5/15 min 2.00 1.70 1.55 (15-min limit 1.50)");
    EXPECT_FALSE(load_check({1, 1, 1.5, true}, low, 1.5).ok); // below the limit, not at it
    EXPECT_FALSE(load_check(none, none, 1.5).ok);
    EXPECT_TRUE(read_load().ok);
}

} // namespace fcp::bench
