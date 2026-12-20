// B3m's and B4's in-context timer (bench/in_context.hpp), on a fake clock: nothing here is timed.
// The timed batches go through bench_env fakes; the plans' untimed calls run in the core, or on
// fakes. B3m and B4 plan train lengths only (docs/prereg.md section 2), the length table picks
// them, and every test length here is one only as a radix, a node or a header the timer must not
// time.
#include "in_context.hpp"

#include "b1prime_dp.hpp"
#include "b3m.hpp"
#include "b4.hpp"
#include "explain.hpp"
#include "features.hpp"
#include "node_ops.hpp"
#include "plan_instance.hpp"

#include "fcp/planner/counts.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace fcp::bench::in_context {
namespace {

namespace pm = planner::model;

std::uint64_t ticks_for(double s)
{
    return static_cast<std::uint64_t>(std::llround(s * 1e9 / ticks_to_ns(1)));
}

struct recorder;

struct fake_ctx {
    recorder *r = nullptr;
    std::string id;
    std::shared_ptr<instance> inner; // a real plan's instance, which the untimed calls run
};

// Logs "make <id>", "run <id>" (an untimed call), "spin <s>", "time <id> <m>" and
// "release <id>"; the clock moves with spins and timed batches. A batch starts clean at 4.4 GHz,
// call_ns per call; script edits it, given the candidate and its time-call index (from 0, probes
// included).
struct recorder {
    std::vector<std::string> log;
    std::uint64_t t = ticks_for(1000.0);
    std::map<std::string, double> call_ns;
    double default_ns = 2000;
    std::map<std::string, int> time_calls;
    std::function<void(const std::string &, int, batch &)> script;
    std::vector<std::unique_ptr<fake_ctx>> ctxs;
    int times = 0;

    std::size_t count(const std::string &prefix) const
    {
        std::size_t k = 0;
        for (const auto &x : log) {
            k += x.rfind(prefix, 0) == 0 ? 1 : 0;
        }
        return k;
    }
};

void fake_run(void *ctx)
{
    auto *c = static_cast<fake_ctx *>(ctx);
    c->r->log.push_back("run " + c->id);
    if (c->inner) {
        c->inner->run(c->inner->ctx);
    }
}

// real, when set, makes the instance whose untimed calls run; the timed batches stay fake.
factory fake_factory(recorder &r, const std::string &id, factory real = {})
{
    return [&r, id, real](ref::SplitMix64 &rng) {
        r.log.push_back("make " + id);
        r.ctxs.push_back(std::make_unique<fake_ctx>(fake_ctx{&r, id, nullptr}));
        fake_ctx *c = r.ctxs.back().get();
        if (real) {
            c->inner = std::make_shared<instance>(real(rng));
        }
        instance inst;
        inst.run = fake_run;
        inst.ctx = c;
        recorder *rp = &r;
        inst.release = [rp, id, c] {
            if (c->inner && c->inner->release) {
                c->inner->release();
            }
            rp->log.push_back("release " + id);
        };
        return inst;
    };
}

bench_env fake_env(recorder &r)
{
    bench_env e;
    e.time = [&r](const instance &inst, std::uint64_t m) {
        const auto *c = static_cast<const fake_ctx *>(inst.ctx);
        r.log.push_back("time " + c->id + " " + std::to_string(m));
        ++r.times;
        batch b;
        b.m = m;
        const auto it = r.call_ns.find(c->id);
        const double ns =
            (it == r.call_ns.end() ? r.default_ns : it->second) * static_cast<double>(m);
        b.ticks = ticks_for(ns * 1e-9);
        b.frequency_hz = 4.4e9;
        b.cycles = b.pcycles = static_cast<std::uint64_t>(std::llround(4.4 * ns));
        b.instructions = 2 * b.cycles;
        int &k = r.time_calls[c->id];
        if (r.script) {
            r.script(c->id, k, b);
        }
        ++k;
        r.t += b.ticks;
        return b;
    };
    e.spin = [&r](double s) {
        r.log.push_back("spin " + std::to_string(s));
        r.t += ticks_for(s);
    };
    e.now = [&r] { return r.t; };
    e.cpu = [] {
        ADD_FAILURE() << "the in-context timer reads no host load";
        return cpu_ticks{};
    };
    return e;
}

const reference kRef{4.4e9, 1000.0, 128};

std::vector<std::string> events_of(const recorder &r)
{
    return r.log;
}

const length_table &table()
{
    return length_table::builtin();
}

// The train lengths in [lo, hi], ascending.
std::vector<std::uint64_t> train(std::uint64_t lo, std::uint64_t hi)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t n = lo; n <= hi; ++n) {
        if (table().of(n) == split::train) {
            out.push_back(n);
        }
    }
    return out;
}

// ---- One plan -----------------------------------------------------------------------------------

TEST(InContext, TheTimeIsTheMiddleOfThreeTheMeanOfTwoOrTheOne)
{
    EXPECT_EQ(combine({}), std::nullopt);
    EXPECT_EQ(combine({7.0}), 7.0);
    EXPECT_EQ(combine({7.0, 4.0}), 5.5);
    EXPECT_EQ(combine({9.0, 3.0, 4.0}), 4.0);
    EXPECT_THROW(combine({1.0, 2.0, 3.0, 4.0}), std::invalid_argument);
}

TEST(InContext, PiecesAndPlansWholeTakeFlagsOneTwoThreeAndFive)
{
    // Entry 15: pieces take flag 2 as well.
    const unsigned all{kFlagOffPCore | kFlagFrequency | kFlagContext | kFlagPageout};
    EXPECT_EQ(flags_of(procedure::piece), all);
    EXPECT_EQ(flags_of(procedure::whole), all);
}

TEST(InContext, APieceAtTheLowClockIsNotFlaggedAndOneUnderItIs)
{
    // The low clock level is 0.916 of the reference (deviation 4), inside flag 2's 10%. Batch 0
    // runs there and stands. Batch 1 runs at 0.89 of it and is re-run at once; its re-run stands.
    // Batch 2 runs at 0.5 of it, as in E0's rehearsal at 404213, four times: it is left out.
    recorder r;
    r.script = [](const std::string &, int k, batch &b) {
        if (k == 7) {
            b.frequency_hz = 0.916 * 4.4e9;
        } else if (k == 8) {
            b.frequency_hz = 0.89 * 4.4e9;
        } else if (k >= 10 && k <= 13) {
            b.frequency_hz = 0.5 * 4.4e9;
        }
    };
    ref::SplitMix64 rng(1);
    const timing t = time_plan({"p", fake_factory(r, "p"), 0}, procedure::piece, rng,
                               timer_config{}, kRef, fake_env(r));
    ASSERT_EQ(t.tries.size(), 7u);
    EXPECT_EQ(t.tries[0].b.flags, 0u);
    EXPECT_EQ(t.tries[1].index, 1);
    EXPECT_EQ(t.tries[1].b.flags, unsigned{kFlagFrequency});
    EXPECT_EQ(t.tries[2].index, 1);
    EXPECT_EQ(t.tries[2].attempt, 1);
    EXPECT_EQ(t.tries[2].b.flags, 0u);
    for (std::size_t a = 0; a < 4; ++a) {
        EXPECT_EQ(t.tries[3 + a].index, 2);
        EXPECT_EQ(t.tries[3 + a].attempt, static_cast<int>(a));
        EXPECT_EQ(t.tries[3 + a].b.flags, unsigned{kFlagFrequency});
    }
    ASSERT_TRUE(t.ns.has_value());
    EXPECT_NEAR(*t.ns, 2000.0, 1e-6); // the mean of the two left
}

TEST(InContext, APieceIsAProbeAndThreeBatchesEachAfterAnUntimedCallWithNoSpin)
{
    recorder r;
    ref::SplitMix64 rng(1);
    const timing t = time_plan({"p", fake_factory(r, "p"), 0}, procedure::piece, rng,
                               timer_config{}, kRef, fake_env(r));
    // 2000 ns a call: 64 calls is the first power of two to reach 100 us.
    EXPECT_EQ(t.m, 64u);
    EXPECT_EQ(t.probe_doublings, 7);
    std::vector<std::string> want{"make p", "run p"};
    for (int m = 1; m <= 64; m *= 2) {
        want.push_back("time p " + std::to_string(m));
    }
    want.push_back("release p");
    for (int i = 0; i < 3; ++i) {
        for (const char *x : {"make p", "run p", "time p 64", "release p"}) {
            want.push_back(x);
        }
    }
    EXPECT_EQ(events_of(r), want);
    ASSERT_EQ(t.tries.size(), 3u);
    for (std::size_t i = 0; i < 3; ++i) {
        EXPECT_EQ(t.tries[i].index, static_cast<int>(i));
        EXPECT_EQ(t.tries[i].attempt, 0);
        EXPECT_EQ(t.tries[i].b.flags, 0u);
        EXPECT_FALSE(t.tries[i].rehearsed);
    }
    ASSERT_TRUE(t.ns.has_value());
    EXPECT_NEAR(*t.ns, 2000.0, 1e-6);
    EXPECT_FALSE(t.rehearsed);
}

TEST(InContext, APlanWholeHasEntryFoursSpins)
{
    recorder r;
    ref::SplitMix64 rng(1);
    timer_config cfg;
    cfg.pause_s = 0.1;
    const timing t =
        time_plan({"w", fake_factory(r, "w"), 0}, procedure::whole, rng, cfg, kRef, fake_env(r));
    EXPECT_EQ(r.count("spin"), 4u); // one in the probe, one before each batch
    ASSERT_TRUE(t.ns.has_value());
    // The spin comes after the untimed call and right before the timed calls.
    for (std::size_t i = 0; i + 1 < r.log.size(); ++i) {
        if (r.log[i].rfind("spin", 0) == 0) {
            EXPECT_EQ(r.log[i - 1], "run w");
            EXPECT_EQ(r.log[i + 1].rfind("time w", 0), 0u);
        }
    }
}

TEST(InContext, AFlaggedBatchIsReRunAtOnceUpToThreeTimesAndLeftOutIfStillFlagged)
{
    recorder r;
    r.call_ns["p"] = 2000;
    // Time calls 0 to 6 are the probe's. Batch 0: its first try switches context (flag 3), its
    // re-run is clean at 3000 ns. Batch 1: four tries, each paging out (flag 5). Batch 2: its first
    // try is off the reference clock (flag 2), which a piece takes since entry 15; its re-run is
    // clean.
    r.script = [](const std::string &, int k, batch &b) {
        if (k == 7) {
            b.csw = 1;
        } else if (k == 8) {
            b.ticks = ticks_for(3000e-9 * static_cast<double>(b.m));
        } else if (k >= 9 && k <= 12) {
            b.pageouts = 1;
        } else if (k == 13) {
            b.frequency_hz = 3.0e9;
        }
    };
    ref::SplitMix64 rng(1);
    const timing t = time_plan({"p", fake_factory(r, "p"), 0}, procedure::piece, rng,
                               timer_config{}, kRef, fake_env(r));
    ASSERT_EQ(t.tries.size(), 8u);
    EXPECT_EQ(t.tries[0].b.flags, unsigned{kFlagContext});
    EXPECT_EQ(t.tries[1].attempt, 1);
    EXPECT_EQ(t.tries[1].b.flags, 0u);
    for (std::size_t a = 0; a < 4; ++a) {
        EXPECT_EQ(t.tries[2 + a].index, 1);
        EXPECT_EQ(t.tries[2 + a].attempt, static_cast<int>(a));
        EXPECT_EQ(t.tries[2 + a].b.flags, unsigned{kFlagPageout});
    }
    EXPECT_EQ(t.tries[6].index, 2);
    EXPECT_EQ(t.tries[6].b.flags, unsigned{kFlagFrequency});
    EXPECT_EQ(t.tries[7].index, 2);
    EXPECT_EQ(t.tries[7].attempt, 1);
    EXPECT_EQ(t.tries[7].b.flags, 0u);
    // Each re-run is a fresh build with its own untimed call.
    EXPECT_EQ(r.count("make p"), 1u + 8u);
    EXPECT_EQ(r.count("run p"), 1u + 8u);
    ASSERT_TRUE(t.ns.has_value());
    EXPECT_NEAR(*t.ns, 2500.0, 1e-6); // the mean of the two left: 3000 and 2000

    // The same clock-off batch is a flag for a plan timed whole too, so B4 re-runs it.
    recorder w;
    w.script = [](const std::string &, int k, batch &b) {
        if (k == 7) {
            b.frequency_hz = 3.0e9;
        }
    };
    ref::SplitMix64 rng2(1);
    timer_config cfg;
    cfg.pause_s = 0;
    const timing tw =
        time_plan({"w", fake_factory(w, "w"), 0}, procedure::whole, rng2, cfg, kRef, fake_env(w));
    ASSERT_EQ(tw.tries.size(), 4u);
    EXPECT_EQ(tw.tries[0].b.flags, unsigned{kFlagFrequency});
}

TEST(InContext, WithNoBatchLeftOrNoProbeThereIsNoTime)
{
    recorder r;
    r.script = [](const std::string &, int k, batch &b) {
        if (k >= 7) {
            b.counters_ok = false; // flag 1
        }
    };
    ref::SplitMix64 rng(1);
    const timing t = time_plan({"p", fake_factory(r, "p"), 0}, procedure::piece, rng,
                               timer_config{}, kRef, fake_env(r));
    EXPECT_EQ(t.tries.size(), 12u);
    EXPECT_FALSE(t.ns.has_value());

    recorder z;
    z.default_ns = 0; // no batch reaches 100 us
    ref::SplitMix64 rng2(1);
    const timing tz = time_plan({"z", fake_factory(z, "z"), 0}, procedure::piece, rng2,
                                timer_config{}, kRef, fake_env(z));
    EXPECT_EQ(tz.m, 0u);
    EXPECT_TRUE(tz.tries.empty());
    EXPECT_FALSE(tz.ns.has_value());
}

TEST(InContext, ARehearsedPlanRunsItsCallsAndReadsNoClock)
{
    recorder r;
    ref::SplitMix64 rng(1);
    // 30 us a call by the estimate: m 4 is the first to reach 100 us.
    const timing t =
        rehearse_plan({"p", fake_factory(r, "p"), 0}, rng, timer_config{}, 30e3, 123.5);
    EXPECT_TRUE(t.rehearsed);
    EXPECT_EQ(t.m, 4u);
    EXPECT_EQ(t.probe_doublings, 3);
    EXPECT_EQ(r.times, 0);
    // The probe: an untimed call and 1 + 2 + 4 calls; then three batches of an untimed call and 4.
    EXPECT_EQ(r.count("run p"), 1u + 7u + 3u * 5u);
    EXPECT_EQ(r.count("make p"), 4u);
    EXPECT_EQ(r.count("release p"), 4u);
    ASSERT_EQ(t.tries.size(), 3u);
    for (const batch_try &b : t.tries) {
        EXPECT_TRUE(b.rehearsed);
        EXPECT_EQ(b.b.m, 4u);
        EXPECT_EQ(b.b.ticks, 0u);
    }
    EXPECT_EQ(t.ns, 123.5);
    EXPECT_THROW(rehearse_plan({"p", fake_factory(r, "p"), 0}, rng, timer_config{}, 0, 1),
                 std::invalid_argument);
}

// ---- Rehearsal ----------------------------------------------------------------------------------

TEST(InContext, TheRehearsalConstantIsThetaZerosArithmeticMeanWeightedByCount)
{
    std::ifstream in(FCP_THETA0);
    ASSERT_TRUE(in.good());
    const pm::theta th = pm::parse_theta(in);
    const planner::count_rules rules = planner::executed_rules();
    double sum = 0;
    std::uint64_t counts = 0;
    for (unsigned r : pm::kRadices) {
        for (unsigned kind = 0; kind < 3; ++kind) {
            const std::uint8_t tw = kind == 0   ? 0
                                    : kind == 1 ? std::uint8_t{format::kDftTwIn}
                                                : std::uint8_t{format::kDftTwOut};
            sum += th[pm::codelet_feature(r, kind)];
            counts += planner::objective(planner::codelet_counts(r, tw, false));
        }
    }
    sum += th[pm::f_generic_terms] + th[pm::f_cmul] + th[pm::f_cadd];
    counts += planner::objective(rules.generic_term) + planner::objective(rules.cmul) +
              planner::objective(rules.addb);
    EXPECT_EQ(counts, 1768u);
    EXPECT_DOUBLE_EQ(kRehearsalNsPerCount, sum / static_cast<double>(counts));
}

TEST(InContext, APlanIsRehearsedWhenANodeARadixOrItsHeaderIsATestLength)
{
    ASSERT_TRUE(is_test(table(), 8));
    const std::uint64_t n = train(10, 100).front();
    format::plan p;
    p.n = static_cast<std::uint32_t>(n);
    format::op o;
    o.opcode = format::kOpDft;
    o.radix = 2;
    p.ops.push_back(o);
    EXPECT_EQ(test_length_in(table(), {n}, p, true), "");
    EXPECT_EQ(test_length_in(table(), {n, 8}, p, true), "node 8");
    p.ops[0].radix = 8;
    EXPECT_EQ(test_length_in(table(), {n}, p, true), "radix 8");
    EXPECT_EQ(test_length_in(table(), {n}, p, false), ""); // a train plan timed whole
    p.ops[0].radix = 2;
    p.n = 8;
    EXPECT_EQ(test_length_in(table(), {n}, p, false), "header 8");

    pm::piece_ref k;
    k.kind = pm::piece_kind::kernel_pass;
    k.c.n = 12;
    k.q = 13;
    EXPECT_EQ(node_lengths(k), (std::vector<std::uint64_t>{12, 13}));
    k.kind = pm::piece_kind::rader;
    k.c.n = 13;
    k.M = 12;
    EXPECT_EQ(node_lengths(k), (std::vector<std::uint64_t>{13, 12}));
    k.kind = pm::piece_kind::leaf;
    EXPECT_EQ(node_lengths(k), (std::vector<std::uint64_t>{13}));
}

// ---- The timer ----------------------------------------------------------------------------------

struct rig {
    recorder r;
    std::vector<ledger_line> ledger;
    ref::SplitMix64 rng{7};
    bool real = false; // the untimed calls run the plans in the core

    timer_hooks hooks()
    {
        timer_hooks h;
        h.env = fake_env(r);
        h.make_factory = [this](std::shared_ptr<const std::vector<std::uint8_t>> blob) {
            const std::string id = std::to_string(blob->size());
            return real ? fake_factory(r, id, plan_factory(std::move(blob))) : fake_factory(r, id);
        };
        h.estimate_ns = [](const format::plan &) { return 1e9; }; // m 1
        h.ledger = [this](const ledger_line &l) { ledger.push_back(l); };
        return h;
    }
};

timer_options options(bool inverse = false)
{
    timer_options o;
    o.table = &table();
    o.inverse = inverse;
    o.ref = kRef;
    o.cfg.pause_s = 0.1;
    return o;
}

// A table that calls the train length n test-A, and 8 still test-B: what eval mode plans, on train
// lengths.
length_table calls_test(std::uint64_t n)
{
    return length_table::parse("n\tclass\tsplit\toctave\n8\tpow2\ttestB\t3\n" + std::to_string(n) +
                               "\tsmooth\ttestA\t3\n");
}

TEST(InContext, RehearsalPlansTrainLengthsAndEvalModeTestLengths)
{
    rig g;
    EXPECT_THROW(timer(8, options(), g.hooks(), g.rng), std::invalid_argument);
    timer_options eval = options();
    eval.rehearsal = false;
    const std::uint64_t n = train(10, 100).front();
    EXPECT_THROW(timer(n, eval, g.hooks(), g.rng), std::invalid_argument);
    const length_table t = calls_test(n);
    ASSERT_TRUE(t.ok());
    eval.table = &t;
    timer_hooks no_estimate = g.hooks();
    no_estimate.estimate_ns = nullptr; // nothing is rehearsed, so nothing is estimated
    EXPECT_NO_THROW(timer(n, eval, no_estimate, g.rng));
    EXPECT_THROW(timer(n + 1, eval, g.hooks(), g.rng), std::invalid_argument); // unlisted there
    timer_options rehearsal = options();
    rehearsal.table = &t;
    EXPECT_THROW(timer(n, rehearsal, g.hooks(), g.rng), std::invalid_argument);
    timer_options none = options();
    none.table = nullptr;
    EXPECT_THROW(timer(n, none, g.hooks(), g.rng), std::invalid_argument);
    timer_hooks h = g.hooks();
    h.estimate_ns = nullptr;
    EXPECT_THROW(timer(n, options(), h, g.rng), std::invalid_argument);
    EXPECT_NO_THROW(timer(n, options(), g.hooks(), g.rng));
}

TEST(InContext, APlansFileGoesBeforeTheNextPlanIsWritten)
{
    // As fcp_slot's part gives the timer its plans (bench/slot_main.cpp). Kept to the part's end,
    // the files of E0's longest rehearsal length would come to 1.2 TB.
    namespace fs = std::filesystem;
    const std::uint64_t n = train(100, 256).front();
    const blob_dir dir;
    const auto files = [&dir] {
        return std::distance(fs::directory_iterator(dir.path()), fs::directory_iterator{});
    };
    rig g;
    std::size_t made = 0;
    timer_hooks h = g.hooks();
    h.make_factory = [&](std::shared_ptr<const std::vector<std::uint8_t>> blob) {
        EXPECT_EQ(files(), 0) << "before plan " << made;
        const std::string name = "p" + std::to_string(++made) + ".blob";
        return fake_factory(g.r, name, dir.transient(name, *blob));
    };
    h.ledger = [&](const ledger_line &l) {
        EXPECT_EQ(files(), l.hash == 0 ? 0 : 1);
        g.ledger.push_back(l);
    };
    timer t(n, options(), h, g.rng);
    ASSERT_TRUE(pm::b3m(n, false, false, t).planned);
    t.set_wholes(procedure::whole);
    ASSERT_FALSE(pm::b4(n, false, false, t).ranked.empty());
    EXPECT_GT(made, 100u);
    EXPECT_EQ(files(), 0);
}

TEST(InContext, B3mAndB4PlanThroughTheTimerEachPieceTimedOnce)
{
    // A train length with a radix-8 pass in its search, so some pieces are rehearsed.
    std::uint64_t n = 0;
    for (std::uint64_t k : train(10, 256)) {
        if (k % 16 == 0) {
            n = k;
            break;
        }
    }
    ASSERT_NE(n, 0u);
    for (bool in_place : {false, true}) {
        SCOPED_TRACE(in_place);
        rig g;
        g.real = true;
        timer t(n, options(), g.hooks(), g.rng);
        const pm::b3m_result b = pm::b3m(n, false, in_place, t);
        ASSERT_TRUE(b.planned) << b.none;
        ASSERT_EQ(g.ledger.size(), b.pieces + b.wholes);
        std::set<std::string> rehearsed_why;
        std::size_t clock_reads = 0;
        for (const ledger_line &l : g.ledger) {
            EXPECT_EQ(l.n, n);
            EXPECT_NE(l.what, "whole"); // B3m's root trees are timed as pieces are
            ASSERT_TRUE(l.none.empty()) << l.piece << ": " << l.none;
            EXPECT_NE(l.hash, 0u);
            EXPECT_GE(l.header, 1u);
            if (!l.rehearsed.empty()) {
                rehearsed_why.insert(l.rehearsed.substr(0, l.rehearsed.find(' ')));
                EXPECT_TRUE(l.t.rehearsed);
                EXPECT_TRUE(l.t.ns.has_value()); // the stand-in
            } else {
                clock_reads += static_cast<std::size_t>(l.t.probe_doublings) + l.t.tries.size();
                EXPECT_EQ(l.t.tries.size(), 3u);
            }
        }
        EXPECT_EQ(static_cast<std::size_t>(g.r.times), clock_reads); // none for a rehearsed plan
        EXPECT_EQ(g.r.count("spin"), 0u);
        EXPECT_TRUE(rehearsed_why.count("radix") == 1) << "no radix-8 pass rehearsed at " << n;
        EXPECT_EQ(t.timed() + t.rehearsed(), g.ledger.size());

        // B4 on the same timer: B3m's pieces are not timed again; its plans whole have spins.
        const std::size_t before = g.ledger.size();
        t.set_wholes(procedure::whole);
        const pm::b4_result four = pm::b4(n, false, in_place, t);
        ASSERT_FALSE(four.ranked.empty());
        std::size_t spins = 0;
        for (std::size_t i = before; i < g.ledger.size(); ++i) {
            const ledger_line &l = g.ledger[i];
            if (l.what == "piece") {
                // A piece B3m did not ask about (B4 plans its rests at other contexts).
                continue;
            }
            EXPECT_EQ(l.what, "whole");
            EXPECT_TRUE(l.rehearsed.empty()); // a train plan, timed whole
            if (l.t.probe_doublings > 0) {
                spins += 1 + l.t.tries.size();
            }
        }
        EXPECT_EQ(g.r.count("spin"), spins);
        EXPECT_GT(spins, 0u);
    }
}

TEST(InContext, EvalModeTimesEveryPlan)
{
    std::uint64_t n = 0;
    for (std::uint64_t k : train(10, 256)) {
        if (n == 0 && k % 16 == 0) {
            n = k;
        }
    }
    ASSERT_NE(n, 0u);
    const length_table t = calls_test(n);
    const auto plan = [n](rig &g, const timer_options &o) {
        timer tm(n, o, g.hooks(), g.rng);
        EXPECT_TRUE(pm::b3m(n, false, false, tm).planned);
        tm.set_wholes(procedure::whole);
        EXPECT_FALSE(pm::b4(n, false, false, tm).ranked.empty());
        return std::make_pair(tm.timed(), tm.rehearsed());
    };
    rig rehearsal, eval;
    const auto [timed, rehearsed] = plan(rehearsal, options());
    EXPECT_GT(rehearsed, 0u);
    EXPECT_GT(timed, 0u);
    timer_options o = options();
    o.rehearsal = false;
    o.table = &t;
    const auto [all, none] = plan(eval, o);
    EXPECT_EQ(none, 0u);
    EXPECT_EQ(all, eval.ledger.size());
    EXPECT_GT(all, 0u);
    bool radix8 = false; // the pieces a rehearsal stands in for are timed as the rest
    for (const ledger_line &l : eval.ledger) {
        EXPECT_TRUE(l.rehearsed.empty()) << l.piece;
        EXPECT_FALSE(l.t.rehearsed) << l.piece;
        EXPECT_EQ(l.t.tries.size(), 3u) << l.piece;
        EXPECT_GT(l.t.probe_doublings, 0) << l.piece;
        radix8 = radix8 || l.piece.find(" r=8 ") != std::string::npos;
    }
    EXPECT_TRUE(radix8);
}

TEST(InContext, APieceIsTimedOncePerListOfShapesAndItsTimeIsInPicoseconds)
{
    rig g;
    g.r.default_ns = 2000.25;
    const std::uint64_t n = train(10, 100).front();
    timer t(n, options(), g.hooks(), g.rng);
    pm::piece_ref p;
    p.kind = pm::piece_kind::leaf;
    p.leaf = planner::candidate::direct;
    p.c = pm::root_context(n, false);
    pm::shape_list s;
    pm::leaf_ops(p.leaf, p.c, s);
    const auto a = t.piece(p, s);
    ASSERT_TRUE(a.has_value());
    EXPECT_EQ(t.piece(p, s), a);
    ASSERT_EQ(g.ledger.size(), 1u);
    // The fake batches are whole ticks of the timebase, so the time per call is within a tick
    // over m of what the fake set.
    ASSERT_TRUE(g.ledger[0].t.ns.has_value());
    EXPECT_EQ(*a, static_cast<pm::cost_t>(std::llround(*g.ledger[0].t.ns * 1000)));
    EXPECT_NEAR(static_cast<double>(*a), 2000250.0,
                ticks_to_ns(1) * 1000 / static_cast<double>(g.ledger[0].t.m));
    EXPECT_EQ(g.ledger[0].piece, "leaf leaf=" + std::to_string(static_cast<unsigned>(p.leaf)));
    EXPECT_EQ(g.ledger[0].zeros, 0u);
}

TEST(InContext, ALedgerLineHasEveryTryWithItsFlagsAndFrequency)
{
    ledger_line l;
    l.n = 24;
    l.what = "piece";
    l.piece = "leaf leaf=0";
    l.context = "n=24 B=1 m=1 src_mapped=0 dst_mapped=0 in_place=0";
    l.hash = 0xabcdef;
    l.header = 24;
    l.ops = 2;
    l.zeros = 1;
    l.t.m = 64;
    l.t.probe_doublings = 7;
    batch b;
    b.m = 64;
    b.ticks = ticks_for(64 * 2000e-9);
    b.frequency_hz = 4.4e9;
    b.flags = kFlagContext;
    l.t.tries.push_back({0, 0, b, false});
    b.flags = 0;
    l.t.tries.push_back({0, 1, b, false});
    l.t.ns = 2000.0;
    EXPECT_EQ(ledger_header(), "n\twhat\tpiece\tcontext\tmaps\thash\theader\tops\tzeros\trehearsed"
                               "\tm\tprobe\tns\tps\ttries\tnone");
    // The fake batch's time per call, as a whole number of ticks gives it.
    char per_call[32];
    std::snprintf(per_call, sizeof per_call, "%.3f", b.ns_per_call());
    EXPECT_EQ(ledger_text(l), "24\tpiece\tleaf leaf=0\tn=24 B=1 m=1 src_mapped=0 dst_mapped=0 "
                              "in_place=0\t-\t0000000000abcdef\t24\t2\t1\t-\t64\t7\t2000.000\t"
                              "2000000\tb0.0:" +
                                  std::string(per_call) + ":4:4.4000;b0.1:" + per_call +
                                  ":0:4.4000\t-");

    ledger_line r;
    r.n = 24;
    r.what = "piece";
    r.rehearsed = "radix 8";
    r.t.rehearsed = true;
    r.t.m = 2;
    batch rb;
    rb.m = 2;
    r.t.tries.push_back({0, 0, rb, true});
    r.t.ns = 0.5;
    const std::string text = ledger_text(r);
    EXPECT_NE(text.find("\tradix 8\t2\t0\t0.500\t500\tb0.0:untimed\t-"), std::string::npos) << text;
    ledger_line none;
    none.n = 24;
    none.what = "piece";
    none.none = "no plan: too big";
    EXPECT_NE(ledger_text(none).find("\tNA\tNA\t0\t0\t-\tNA\t0\tNA\tNA\t-\tno plan: too big"),
              std::string::npos)
        << ledger_text(none);
}

TEST(InContext, APieceWhosePlanIsNotItsShapesIsABugAndOneWithNoPlanHasNoTime)
{
    rig g;
    const std::uint64_t n = train(10, 100).front();
    timer t(n, options(), g.hooks(), g.rng);
    pm::piece_ref p;
    p.kind = pm::piece_kind::leaf;
    p.leaf = planner::candidate::direct;
    p.c = pm::root_context(n, false);
    EXPECT_THROW(t.piece(p, {}), std::logic_error);

    // An extent of 2^29: format v1 has no plan for it.
    pm::piece_ref big = p;
    big.c.n = 16;
    big.c.B = std::uint64_t{1} << 25;
    pm::shape_list bs;
    pm::leaf_ops(big.leaf, big.c, bs);
    const auto none = t.piece(big, bs);
    EXPECT_FALSE(none.has_value());
    ASSERT_EQ(g.ledger.size(), 1u);
    EXPECT_EQ(g.ledger[0].none.rfind("no plan", 0), 0u);
    EXPECT_EQ(g.r.times, 0);
}

} // namespace
} // namespace fcp::bench::in_context
