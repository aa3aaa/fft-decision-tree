// fcp_clockdiag2's logic and driver (bench/clockdiag2.hpp), driven by fakes only: no transform is
// timed and no clock or system reader is called. Some tests read m1-aa-6's committed ledger, a
// train-only A/A run, to pin the length order, the identity table and the loss rule to it. The
// builtin table is asked about train lengths only; the refusals use synthetic parsed tables.
#include "clockdiag2.hpp"

#include "aa_config.hpp"
#include "fcp/planner.hpp"
#include "plan_instance.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#ifndef FCP_AA6_LEDGER
#error "FCP_AA6_LEDGER must name results/dev/m1-aa-6/ledger.tsv"
#endif

namespace fcp::bench::clockdiag2 {
namespace {

bool smooth7(std::uint64_t n)
{
    for (std::uint64_t p : {2u, 3u, 5u, 7u}) {
        while (n > 1 && n % p == 0) {
            n /= p;
        }
    }
    return n == 1;
}

power_sample battery(double ia_ma, double external = 1)
{
    power_sample p;
    p.instant_amperage_ma = ia_ma;
    p.external_connected = external;
    p.adapter_watts_ips = 35;
    p.battery_temp_c = 30;
    p.is_charging = 0; // holding: the idle gate needs the battery full or not charging
    p.fully_charged = 0;
    return p;
}

// ---- m1-aa-6's ledger -------------------------------------------------------------------------

std::vector<std::string> fields(const std::string &line)
{
    std::vector<std::string> out;
    std::stringstream ss(line);
    std::string f;
    while (std::getline(ss, f, '\t')) {
        out.push_back(f);
    }
    return out;
}

struct aa6 {
    std::vector<std::string> lines; // data lines as written
    std::vector<ledger_row> rows;
    std::vector<std::uint64_t> order; // lengths in order of first appearance
};

const aa6 &aa6_ledger()
{
    static const aa6 data = [] {
        aa6 d;
        std::ifstream in(FCP_AA6_LEDGER);
        std::string line;
        EXPECT_TRUE(std::getline(in, line)) << FCP_AA6_LEDGER;
        while (std::getline(in, line)) {
            const std::vector<std::string> f = fields(line);
            if (f.size() != 18) {
                ADD_FAILURE() << "a ledger line with " << f.size() << " fields";
                continue;
            }
            ledger_row r;
            r.n = std::strtoull(f[0].c_str(), nullptr, 10);
            r.round = std::atoi(f[1].c_str());
            r.round_try = std::atoi(f[2].c_str());
            r.id = f[3];
            r.batch_try = std::atoi(f[4].c_str());
            r.b.m = std::strtoull(f[5].c_str(), nullptr, 10);
            r.b.ticks = std::strtoull(f[6].c_str(), nullptr, 10);
            r.b.cycles = std::strtoull(f[8].c_str(), nullptr, 10);
            r.b.pcycles = std::strtoull(f[9].c_str(), nullptr, 10);
            r.b.instructions = std::strtoull(f[10].c_str(), nullptr, 10);
            r.b.csw = std::strtoull(f[11].c_str(), nullptr, 10);
            r.b.pageouts = std::strtoull(f[12].c_str(), nullptr, 10);
            r.b.frequency_hz = std::strtod(f[13].c_str(), nullptr);
            r.b.flags = static_cast<unsigned>(std::strtoul(f[14].c_str(), nullptr, 10));
            r.accepted = f[15] == "1";
            r.b.pause_us = std::strtod(f[16].c_str(), nullptr);
            r.b.layout = f[17] == "NA" ? "" : f[17];
            if (std::find(d.order.begin(), d.order.end(), r.n) == d.order.end()) {
                d.order.push_back(r.n);
            }
            d.lines.push_back(line);
            d.rows.push_back(r);
        }
        return d;
    }();
    return data;
}

std::vector<ledger_row> rows_of(std::uint64_t n)
{
    std::vector<ledger_row> out;
    for (const ledger_row &r : aa6_ledger().rows) {
        if (r.n == n) {
            out.push_back(r);
        }
    }
    return out;
}

// ---- Lengths ----------------------------------------------------------------------------------

TEST(ClockDiag2, OrderIsFcpAasTrainLengthsAsAaRunsTimedThem)
{
    const length_table &t = length_table::builtin();
    ASSERT_TRUE(t.ok());
    std::set<std::uint64_t> train;
    for (std::uint64_t n = 1; n <= (std::uint64_t{1} << 20); ++n) {
        if (t.of(n) == split::train && smooth7(n)) {
            train.insert(n);
        }
    }
    EXPECT_EQ(std::set<std::uint64_t>(kOrder.begin(), kOrder.end()), train);
    EXPECT_EQ(std::vector<std::uint64_t>(kOrder.begin(), kOrder.end()), aa6_ledger().order);
    for (std::uint64_t n : kSmokeLengths) {
        EXPECT_NE(std::find(kOrder.begin(), kOrder.end(), n), kOrder.end()) << n;
    }
}

// fcp_aa's own steps up to its shuffle, with the real plan factories (they draw the buffer
// offsets) and a fake timer whose batches are clean, as in a preflight with no re-run.
TEST(ClockDiag2, OrderIsFcpAasShuffleWithItsDefaultSeed)
{
    std::vector<std::uint64_t> lengths;
    const length_table &t = length_table::builtin();
    for (std::uint64_t n = 1; n <= (std::uint64_t{1} << 20); ++n) {
        if (t.of(n) == split::train && planner::is_smooth7(n)) {
            lengths.push_back(n);
        }
    }
    bench_env e;
    std::uint64_t clock = 1u << 30;
    e.time = [&clock](const instance &, std::uint64_t m) {
        batch b;
        b.m = m;
        b.ticks = 100000 * m; // well over probe_min_ns at m = 1
        clock += b.ticks;
        b.cycles = b.pcycles = 4415 * m;
        b.instructions = 10000 * m;
        b.frequency_hz = 4.415e9;
        return b;
    };
    e.spin = [&clock](double s) { clock += static_cast<std::uint64_t>(s * 1e8); };
    e.now = [&clock] { return clock; };
    ref::SplitMix64 rng(aa::kDefaultSeed);
    candidate sentinel{"sentinel",
                       plan_factory(std::make_shared<const std::vector<std::uint8_t>>(
                           planner::plan_blob(aa::kSentinelN, false, false))),
                       0};
    const sentinel_preflight sp =
        run_sentinel_preflight(sentinel, rng, session_config{}, e, aa::kRefBatches);
    ASSERT_TRUE(sp.ok);
    shuffle(lengths, rng);
    EXPECT_EQ(lengths, std::vector<std::uint64_t>(kOrder.begin(), kOrder.end()));
}

TEST(ClockDiag2, TopBandTableIsMOneAaSixs)
{
    std::set<std::uint64_t> top;
    for (std::uint64_t n : kOrder) {
        if (n >= 65536) {
            top.insert(n);
        }
    }
    ASSERT_EQ(top.size(), kTopBand.size());
    for (const top_ref &r : kTopBand) {
        EXPECT_EQ(top.count(r.n), 1u) << r.n;
        std::vector<double> ipcall, ipc, ms;
        for (const ledger_row &row : rows_of(r.n)) {
            if ((row.id == "plan" || row.id == "twin") && row.batch_try == 0) {
                ipcall.push_back(static_cast<double>(row.b.instructions) /
                                 static_cast<double>(row.b.m));
                ipc.push_back(static_cast<double>(row.b.instructions) /
                              static_cast<double>(row.b.cycles));
                ms.push_back(ticks_to_ns(row.b.ticks) / static_cast<double>(row.b.m) / 1e6);
            }
        }
        ASSERT_FALSE(ipcall.empty()) << r.n;
        EXPECT_DOUBLE_EQ(clockdiag::quantile_nr(ipcall, 0.5), r.instructions_per_call) << r.n;
        const bool hp =
            clockdiag::quantile_nr(ipc, 0.5) >= 3.8 && clockdiag::quantile_nr(ms, 0.5) >= 0.8;
        EXPECT_EQ(r.high_power, hp) << r.n;
    }
    const std::vector<std::uint64_t> hp = high_power_lengths();
    EXPECT_EQ(hp, (std::vector<std::uint64_t>{420175, 518616, 393660, 714420, 204120, 317520,
                                              235298, 663552, 500000, 214326, 236196}));
}

// ---- Modes and the battery ----------------------------------------------------------------------

TEST(ClockDiag2, ParseMode)
{
    battery_mode m = battery_mode::any;
    EXPECT_TRUE(parse_mode("charging", false, m));
    EXPECT_EQ(m, battery_mode::charging);
    EXPECT_TRUE(parse_mode("idle", false, m));
    EXPECT_EQ(m, battery_mode::idle);
    EXPECT_FALSE(parse_mode("any", false, m));
    EXPECT_TRUE(parse_mode("any", true, m));
    EXPECT_EQ(m, battery_mode::any);
    for (const char *bad : {"", "Charging", "full", "idle ", "none"}) {
        EXPECT_FALSE(parse_mode(bad, true, m)) << bad;
    }
}

TEST(ClockDiag2, BatteryStateBoundaries)
{
    EXPECT_EQ(battery_state(battery(2000)), "charging");
    EXPECT_EQ(battery_state(battery(2495)), "charging");
    EXPECT_EQ(battery_state(battery(1999)), "neither");
    EXPECT_EQ(battery_state(battery(101)), "neither");
    EXPECT_EQ(battery_state(battery(100)), "idle");
    EXPECT_EQ(battery_state(battery(0)), "idle");
    EXPECT_EQ(battery_state(battery(-1)), "neither");
    EXPECT_EQ(battery_state(battery(-337)), "neither");
    EXPECT_EQ(battery_state(battery(2495, 0)), "neither");
    EXPECT_EQ(battery_state(battery(0, 0)), "neither");
    EXPECT_EQ(battery_state(battery(kNaN)), "unread");
    EXPECT_EQ(battery_state(battery(0, kNaN)), "unread");
}

TEST(ClockDiag2, GateAndConditionDuringThePass)
{
    EXPECT_TRUE(gate_ok(battery_mode::charging, battery(2000)));
    EXPECT_FALSE(gate_ok(battery_mode::charging, battery(1600)));
    EXPECT_TRUE(gate_ok(battery_mode::idle, battery(50)));
    EXPECT_FALSE(gate_ok(battery_mode::idle, battery(-50)));
    EXPECT_FALSE(gate_ok(battery_mode::idle, battery(2000)));
    EXPECT_TRUE(gate_ok(battery_mode::any, battery(kNaN, kNaN)));
    // During a pass the bands are wider than at the gate.
    EXPECT_TRUE(in_condition(battery_mode::charging, battery(1500)));
    EXPECT_FALSE(in_condition(battery_mode::charging, battery(1499)));
    EXPECT_TRUE(in_condition(battery_mode::idle, battery(-100)));
    EXPECT_TRUE(in_condition(battery_mode::idle, battery(100)));
    EXPECT_FALSE(in_condition(battery_mode::idle, battery(-101)));
    EXPECT_FALSE(in_condition(battery_mode::idle, battery(101)));
    EXPECT_FALSE(in_condition(battery_mode::idle, battery(0, 0)));
    EXPECT_FALSE(in_condition(battery_mode::charging, battery(kNaN)));
    EXPECT_TRUE(in_condition(battery_mode::any, battery(kNaN, kNaN)));
}

// ---- The ledger ---------------------------------------------------------------------------------

TEST(ClockDiag2, LedgerLineIsFcpAasByteForByte)
{
    EXPECT_EQ(ledger_header(),
              "n\tround\tround_try\tid\tbatch_try\tm\tticks\tns_per_call\tcycles\tpcycles\t"
              "instructions\tcsw\tpageouts\tfrequency_hz\tflags\taccepted\tpause_us\tlayout\tt_us");
    const aa6 &a = aa6_ledger();
    ASSERT_GT(a.rows.size(), 8000u);
    // Every line of m1-aa-6's ledger, reformatted, then the time.
    for (std::size_t i = 0; i < a.rows.size(); ++i) {
        ASSERT_EQ(ledger_line(a.rows[i], 12.3456), a.lines[i] + "\t12.346") << i;
    }
}

// ---- The recorder -------------------------------------------------------------------------------

TEST(ClockDiag2, RecorderReturnsTheAggregateAndRecordsEachCall)
{
    std::uint64_t t = 1000;
    int cpus = 0;
    recorder rec([&] { return t; },
                 [&] {
                     ++cpus;
                     clockdiag::cpu_sample s;
                     s.agg.busy = t;
                     s.agg.total = 2 * t;
                     s.agg.ncpu = 2;
                     s.agg.ok = true;
                     s.busy = {t / 2, t / 2};
                     s.total = {t, t};
                     t += 20000;
                     return s;
                 });
    const cpu_ticks a = rec.sample();
    EXPECT_EQ(a.busy, 1000u);
    EXPECT_EQ(a.total, 2000u);
    const cpu_ticks b = rec.sample();
    EXPECT_EQ(b.busy, 21000u);
    const std::vector<rec_sample> s = rec.take();
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0].t, 1000u); // the time is read before the sample
    EXPECT_EQ(s[1].t, 21000u);
    EXPECT_EQ(cpus, 2);
    EXPECT_TRUE(rec.take().empty());
}

// ---- Rounds -------------------------------------------------------------------------------------

rec_sample at(std::uint64_t t_ns, std::uint64_t busy_ticks)
{
    // 10 CPUs, 6 E then 4 P, 10 ms ticks: total grows 10 ticks per 10 ms of wall time.
    rec_sample s;
    s.t = t_ns;
    s.cpu.agg.ncpu = 10;
    s.cpu.agg.total = t_ns / 1000000;
    s.cpu.agg.busy = busy_ticks;
    s.cpu.agg.thread_ns = 0;
    s.cpu.agg.ok = true;
    s.cpu.busy.assign(10, 0);
    s.cpu.busy[9] = busy_ticks; // all of it on the last P-core
    s.cpu.total.assign(10, s.cpu.agg.total / 10);
    return s;
}

ledger_row lrow(int round, int round_try, const std::string &id, int batch_try, unsigned flags,
                bool accepted, std::uint64_t n = 65536)
{
    ledger_row r;
    r.n = n;
    r.round = round;
    r.round_try = round_try;
    r.id = id;
    r.batch_try = batch_try;
    r.b.m = 1;
    r.b.flags = flags;
    r.b.frequency_hz = (flags & kFlagFrequency) != 0 ? 4.1e9 : 4.415e9;
    r.b.cycles = 4000;
    r.b.pcycles = 4000;
    r.b.instructions = 20000;
    r.accepted = accepted;
    return r;
}

TEST(ClockDiag2, BuildRoundsPairsSamplesAndRecomputesTheWindow)
{
    session_config cfg; // load_window_s 1, max_host_load 0.5
    const auto to_ns = [](std::uint64_t x) { return static_cast<double>(x); };
    const std::uint64_t s = 1000000000; // 1 s in ns
    // Opening sample at 10 s; try 0 runs 11-11.3 s, try 1 11.4-11.7 s (0.8 cores of other load
    // over its window), try 2 12.7-13.0 s.
    std::vector<rec_sample> samples{at(10 * s, 0),
                                    at(11 * s, 10),
                                    at(11 * s + 3 * s / 10, 13),
                                    at(11 * s + 4 * s / 10, 14),
                                    at(11 * s + 7 * s / 10, 150),
                                    at(12 * s + 7 * s / 10, 151),
                                    at(13 * s, 290)};
    std::vector<ledger_row> ledger{
        lrow(0, 0, "sentinel", 0, 0, true),
        lrow(0, 0, "plan", 0, 0, true),
        lrow(0, 0, "twin", 0, 0, true),
        lrow(1, 0, "sentinel", 0, 0, true),
        lrow(1, 0, "twin", 0, 0, true),
        lrow(1, 0, "plan", 0, 0, true),
        lrow(1, 0, "round", 0, kFlagHostLoad, false),
        lrow(1, 1, "sentinel", 0, 0, true),
        lrow(1, 1, "plan", 0, 0, true),
        lrow(1, 1, "twin", 0, 0, true),
    };
    const rounds_result r =
        build_rounds(3, 65536, samples, ledger, cfg, "EEEEEEPPPP", 10 * s, to_ns);
    ASSERT_TRUE(r.ok) << r.why;
    ASSERT_EQ(r.rows.size(), 3u);
    EXPECT_EQ(r.rows[0].pos, 3);
    EXPECT_EQ(r.rows[1].round, 1);
    EXPECT_EQ(r.rows[1].round_try, 0);
    EXPECT_EQ(r.rows[2].round_try, 1);
    EXPECT_DOUBLE_EQ(r.rows[0].t_start_us, 1e6);
    EXPECT_DOUBLE_EQ(r.rows[0].t_end_us, 1.3e6);
    // Try 0's window: the latest sample at or before its start and at least 1 s before its end,
    // the opening one at 10 s.
    EXPECT_DOUBLE_EQ(r.rows[0].window_start_us, 0);
    EXPECT_NEAR(r.rows[0].host_load, 13.0 / 130.0, 1e-12);
    EXPECT_FALSE(r.rows[0].flag4);
    EXPECT_TRUE(r.rows[0].kept);
    EXPECT_TRUE(r.rows[0].flag4_agrees);
    // Try 1 (ends 11.7 s): still the opening sample; 150 busy ticks over 170 ticks of one core.
    EXPECT_DOUBLE_EQ(r.rows[1].window_start_us, 0);
    EXPECT_GT(r.rows[1].host_load, 0.5);
    EXPECT_TRUE(r.rows[1].flag4);
    EXPECT_FALSE(r.rows[1].kept);
    EXPECT_EQ(r.rows[1].marker_flags, unsigned{kFlagHostLoad});
    EXPECT_TRUE(r.rows[1].flag4_agrees);
    // Try 2 (12.7-13.0 s): its window starts at try 1's end sample, 11.7 s, the latest at least
    // 1 s before 13.0 s (the harness keeps each try's end sample in its history).
    EXPECT_DOUBLE_EQ(r.rows[2].window_start_us, 1.7e6);
    EXPECT_NEAR(r.rows[2].host_load, (290.0 - 150.0) / 130.0, 1e-12);
    EXPECT_TRUE(r.rows[2].flag4);
    EXPECT_FALSE(r.rows[2].flag4_agrees); // the ledger says the try was kept
    // Per-cluster load over the round itself: all of it on a P-core, none on the E-cores.
    EXPECT_NEAR(r.rows[1].p_other_round, (150.0 - 14.0) / 30.0, 1e-12);
    EXPECT_DOUBLE_EQ(r.rows[1].e_round, 0);
    // A window exactly 1 s long qualifies: end at 12 s, a sample at 11 s.
    std::vector<rec_sample> edge{at(10 * s, 0), at(11 * s, 0), at(12 * s, 0)};
    std::vector<ledger_row> one{lrow(0, 0, "sentinel", 0, 0, true)};
    const rounds_result e = build_rounds(1, 65536, edge, one, cfg, "EEEEEEPPPP", 0, to_ns);
    ASSERT_TRUE(e.ok);
    ASSERT_EQ(e.rows.size(), 1u);
    EXPECT_DOUBLE_EQ(e.rows[0].window_start_us, 11e6);
    // A sample short: no rows.
    samples.pop_back();
    const rounds_result bad = build_rounds(3, 65536, samples, ledger, cfg, "EEEEEEPPPP", 0, to_ns);
    EXPECT_FALSE(bad.ok);
    EXPECT_TRUE(bad.rows.empty());
    EXPECT_NE(bad.why.find("6 CPU samples for 3 round tries"), std::string::npos) << bad.why;
}

// ---- Attribution --------------------------------------------------------------------------------

length_result result_with(bool plan_missing, bool twin_missing, bool all_missing)
{
    length_result r;
    r.n = 65536;
    r.cells = {cell{"plan", 1, {}, plan_missing, 0}, cell{"twin", 1, {}, twin_missing, 0}};
    r.all_missing = all_missing;
    return r;
}

const reference kRef{4.415e9, 110000, 1};

TEST(ClockDiag2, AttributeAFlag2LossInAKeptRound)
{
    std::vector<ledger_row> ledger{lrow(0, 0, "sentinel", 0, 0, true)};
    for (int bt = 0; bt <= 3; ++bt) {
        ledger.push_back(lrow(0, 0, "plan", bt, kFlagFrequency, false));
    }
    ledger.push_back(lrow(0, 0, "twin", 0, 0, true));
    const length_row l = attribute(9, 65536, 1, result_with(true, false, false), ledger, kRef);
    EXPECT_TRUE(l.lost_flag2);
    EXPECT_TRUE(lost_to_flag2(l));
    EXPECT_FALSE(l.lost_other_batch);
    EXPECT_FALSE(l.lost_round);
    EXPECT_TRUE(l.plan_missing);
    EXPECT_FALSE(l.twin_missing);
    EXPECT_TRUE(l.consistent);
    EXPECT_EQ(l.band, 3);
    EXPECT_EQ(l.first_tries, 2);
    EXPECT_EQ(l.first_flag2, 1);
    EXPECT_EQ(l.round_tries, 1);
    EXPECT_EQ(l.rounds_kept, 1);
    EXPECT_NEAR(l.ipc_median, 5.0, 1e-12);
    EXPECT_DOUBLE_EQ(l.instructions_per_call, 20000);
    EXPECT_NEAR(l.identity_ratio, 20000 / 4482063.0, 1e-15);
    // The same cells with no losing batch in the ledger: inconsistent.
    std::vector<ledger_row> clean{lrow(0, 0, "sentinel", 0, 0, true),
                                  lrow(0, 0, "plan", 0, 0, true), lrow(0, 0, "twin", 0, 0, true)};
    EXPECT_FALSE(attribute(9, 65536, 1, result_with(true, false, false), clean, kRef).consistent);
    EXPECT_TRUE(attribute(9, 65536, 1, result_with(false, false, false), clean, kRef).consistent);
    // Below the top band, a flag-2 loss is not L2's.
    std::vector<ledger_row> small = ledger;
    for (ledger_row &r : small) {
        r.n = 16384;
    }
    const length_row s = attribute(9, 16384, 1, result_with(true, false, false), small, kRef);
    EXPECT_TRUE(s.lost_flag2);
    EXPECT_FALSE(lost_to_flag2(s));
    EXPECT_TRUE(std::isnan(s.identity_ratio));
}

TEST(ClockDiag2, AttributeOtherBatchFlagsRoundsAndSentinels)
{
    // A flag-3 loss in a kept round: lost_other_batch; the last try decides.
    std::vector<ledger_row> other{lrow(0, 0, "sentinel", 0, 0, true)};
    for (int bt = 0; bt <= 3; ++bt) {
        other.push_back(lrow(0, 0, "twin", bt, bt == 3 ? kFlagContext : kFlagFrequency, false));
    }
    other.push_back(lrow(0, 0, "plan", 0, 0, true));
    const length_row a = attribute(1, 65536, 1, result_with(false, true, false), other, kRef);
    EXPECT_FALSE(a.lost_flag2);
    EXPECT_TRUE(a.lost_other_batch);
    EXPECT_TRUE(a.consistent);
    EXPECT_EQ(a.first_flag2, 1);
    // A batch still flagged in a round try that was itself re-run does not count.
    std::vector<ledger_row> rerun{lrow(0, 0, "sentinel", 0, 0, true)};
    for (int bt = 0; bt <= 3; ++bt) {
        rerun.push_back(lrow(0, 0, "plan", bt, kFlagFrequency, false));
    }
    rerun.push_back(lrow(0, 0, "twin", 0, 0, true));
    rerun.push_back(lrow(0, 0, "round", 0, kFlagHostLoad, false));
    rerun.push_back(lrow(0, 1, "sentinel", 0, 0, true));
    rerun.push_back(lrow(0, 1, "plan", 0, 0, true));
    rerun.push_back(lrow(0, 1, "twin", 0, 0, true));
    const length_row b = attribute(1, 65536, 1, result_with(false, false, false), rerun, kRef);
    EXPECT_FALSE(b.lost_flag2);
    EXPECT_TRUE(b.consistent);
    EXPECT_EQ(b.first_tries, 4); // first tries count in every round try, kept or not
    EXPECT_EQ(b.round_tries, 2);
    EXPECT_EQ(b.rounds_kept, 1);
    // Every try of a round flagged by host load: lost_round, not L2's.
    std::vector<ledger_row> lost;
    for (int rt = 0; rt <= 3; ++rt) {
        lost.push_back(lrow(0, rt, "sentinel", 0, 0, true));
        lost.push_back(lrow(0, rt, "plan", 0, 0, true));
        lost.push_back(lrow(0, rt, "twin", 0, 0, true));
        lost.push_back(lrow(0, rt, "round", 0, kFlagHostLoad, false));
    }
    const length_row c = attribute(1, 65536, 1, result_with(true, true, true), lost, kRef);
    EXPECT_TRUE(c.lost_round);
    EXPECT_FALSE(c.round_sentinel_f2);
    EXPECT_FALSE(lost_to_flag2(c));
    EXPECT_TRUE(c.consistent);
    // Lost to rounds whose sentinel stayed at the low clock: L2's.
    std::vector<ledger_row> low;
    for (int rt = 0; rt <= 3; ++rt) {
        for (int bt = 0; bt <= 3; ++bt) {
            low.push_back(lrow(0, rt, "sentinel", bt, kFlagFrequency, false));
        }
        low.push_back(lrow(0, rt, "plan", 0, 0, true));
        low.push_back(lrow(0, rt, "twin", 0, 0, true));
        low.push_back(lrow(0, rt, "round", 0, kFlagSentinel, false));
    }
    const length_row d = attribute(1, 65536, 1, result_with(true, true, true), low, kRef);
    EXPECT_TRUE(d.round_sentinel_f2);
    EXPECT_TRUE(lost_to_flag2(d));
    // The same sentinel rows in a length that was not lost to rounds do not count.
    const length_row e = attribute(1, 65536, 1, result_with(false, false, false), low, kRef);
    EXPECT_FALSE(e.round_sentinel_f2);
}

TEST(ClockDiag2, AttributeFirstTryRatios)
{
    std::vector<ledger_row> ledger;
    const double f[] = {4.415e9, 4.30e9, 4.10e9, 4.40e9};
    for (int r = 0; r < 2; ++r) {
        ledger.push_back(lrow(r, 0, "sentinel", 0, 0, true));
        for (int k = 0; k < 2; ++k) {
            ledger_row row = lrow(r, 0, k == 0 ? "plan" : "twin", 0, 0, true);
            row.b.frequency_hz = f[2 * r + k];
            ledger.push_back(row);
        }
    }
    const length_row l = attribute(1, 65536, 1, result_with(false, false, false), ledger, kRef);
    EXPECT_EQ(l.first_tries, 4);
    // Nearest rank: the 2nd of 4 sorted ratios is the median, the 1st the 10th percentile.
    EXPECT_NEAR(l.f_ratio_median, 4.30e9 / 4.415e9, 1e-12);
    EXPECT_NEAR(l.f_ratio_p10, 4.10e9 / 4.415e9, 1e-12);
}

// The loss rule on m1-aa-6's ledger: the 10 top-band lengths lost with flag 2, nothing lost to
// other batch flags, and the 4 lengths lost to rounds.
TEST(ClockDiag2, LossRuleOnMOneAaSix)
{
    std::set<std::uint64_t> l2, rounds;
    for (std::uint64_t n : kOrder) {
        const std::vector<ledger_row> rows = rows_of(n);
        // all_missing: some round whose 4 tries all have a marker row.
        std::map<int, int> marked;
        for (const ledger_row &r : rows) {
            marked[r.round] += r.id == "round" ? 1 : 0;
        }
        length_result res;
        res.n = n;
        res.all_missing =
            std::any_of(marked.begin(), marked.end(),
                        [](const std::pair<const int, int> &kv) { return kv.second == 4; });
        res.cells = {cell{"plan", 1, {}, false, 0}, cell{"twin", 1, {}, false, 0}};
        const length_row l = attribute(1, n, 1, res, rows, reference{4.415e9, 1744.1, 64});
        EXPECT_FALSE(l.lost_other_batch) << n;
        if (lost_to_flag2(l)) {
            l2.insert(n);
        }
        if (l.lost_round) {
            rounds.insert(n);
        }
    }
    EXPECT_EQ(l2, (std::set<std::uint64_t>{518616, 393660, 714420, 204120, 317520, 235298, 663552,
                                           500000, 214326, 236196}));
    EXPECT_EQ(rounds, (std::set<std::uint64_t>{140, 1024, 16807, 25600}));
}

// ---- The pass summary and the reading -----------------------------------------------------------

// A full pass's lengths: every one present with 31 kept rounds; the high-power ones at median
// f_hp with flag2_hp of 62 first tries flagged; the first l2 high-power lengths lost with flag 2.
std::vector<length_row> pass_lengths(int l2, double f_hp = 0.999, int flag2_hp = 0,
                                     int lost_rounds = 0)
{
    std::vector<length_row> rows;
    int lost = 0, rl = 0;
    for (std::uint64_t n : kOrder) {
        length_row l;
        l.n = n;
        l.band = clockdiag::band(n);
        l.consistent = true;
        l.round_tries = 31;
        l.rounds_kept = 31;
        l.first_tries = 62;
        l.f_ratio_median = 1.0;
        const top_ref *t = find_top(n);
        if (t != nullptr) {
            l.instructions_per_call = t->instructions_per_call;
            l.identity_ratio = 1.0;
        }
        if (t != nullptr && t->high_power) {
            l.f_ratio_median = f_hp;
            l.first_flag2 = flag2_hp;
            if (lost < l2) {
                l.lost_flag2 = true;
                l.plan_missing = true;
                ++lost;
            }
        } else if (t == nullptr && rl < lost_rounds) {
            l.lost_round = l.all_missing = l.plan_missing = l.twin_missing = true;
            ++rl;
        }
        rows.push_back(l);
    }
    return rows;
}

std::vector<power_row> reads(int in, int out, battery_mode m, double watts = 35)
{
    std::vector<power_row> v;
    for (int i = 0; i < in + out; ++i) {
        power_row r;
        r.kind = "length_start";
        const double good = m == battery_mode::charging ? 2400 : 0;
        const double bad = m == battery_mode::charging ? 900 : -400;
        r.p = battery(i < in ? good : bad);
        r.p.adapter_watts_ips = watts;
        r.p.update_time = 1000 + i; // each read a distinct update
        r.threads = 1;
        v.push_back(r);
    }
    return v;
}

pass_summary pass(battery_mode m, int l2, double f_hp = 0.999, int flag2_hp = 0, int in = 20,
                  int out = 0, double watts = 35, int exit = 0, bool ref_ok = true)
{
    return summarise_pass(m, false, exit, 69, pass_lengths(l2, f_hp, flag2_hp),
                          reads(in, out, m, watts), ref_ok, 4.415e9);
}

TEST(ClockDiag2, SummariseCountsTheBandsAndTheMargin)
{
    const pass_summary p =
        summarise_pass(battery_mode::idle, false, 0, 69, pass_lengths(3, 0.995, 2, 2),
                       reads(9, 1, battery_mode::idle), true, 4.415e9);
    EXPECT_EQ(p.l2, 3);
    EXPECT_EQ(p.l_round, 2);
    EXPECT_EQ(p.missing, 5);
    EXPECT_EQ(p.missing_band[3], 3);
    EXPECT_EQ(p.missing_band[0] + p.missing_band[1] + p.missing_band[2], 2);
    EXPECT_TRUE(p.coverage_ok); // 5 of 69, at most 3 of 17 in the top band
    ASSERT_EQ(p.hp_median.size(), 11u);
    ASSERT_EQ(p.hp_flag2.size(), 11u);
    EXPECT_DOUBLE_EQ(p.hp_median[0], 0.995);
    EXPECT_NEAR(p.hp_flag2[0], 2.0 / 62, 1e-15);
    EXPECT_TRUE(p.margin_ok);
    EXPECT_EQ(p.updates, 10);
    EXPECT_EQ(p.updates_in, 9);
    EXPECT_TRUE(p.valid) << p.why_invalid; // 0.90 exactly is enough
    EXPECT_EQ(p.hp_kept20, 11);
    // The margin: a median under 0.99, or more than 5% of first tries with flag 2.
    EXPECT_FALSE(pass(battery_mode::idle, 0, 0.9899).margin_ok);
    EXPECT_TRUE(pass(battery_mode::idle, 0, 0.99, 3).margin_ok);  // 3 of 62 = 4.8%
    EXPECT_FALSE(pass(battery_mode::idle, 0, 0.99, 4).margin_ok); // 6.5%
    // Coverage: 5 of 17 in the top band is more than 25%.
    EXPECT_FALSE(pass(battery_mode::idle, 5).coverage_ok);
    // Reads of one battery update count once.
    std::vector<power_row> same = reads(3, 2, battery_mode::idle);
    for (power_row &r : same) {
        r.p.update_time = 5000;
    }
    const pass_summary u =
        summarise_pass(battery_mode::idle, false, 0, 69, pass_lengths(0), same, true, 4.415e9);
    EXPECT_EQ(u.updates, 1);
    EXPECT_EQ(u.updates_in, 1);
}

TEST(ClockDiag2, SummariseValidity)
{
    EXPECT_TRUE(pass(battery_mode::charging, 0).valid);
    EXPECT_FALSE(pass(battery_mode::idle, 0, 0.999, 0, 8, 1).valid); // 8 of 9 updates
    auto why = [](const pass_summary &p) {
        EXPECT_FALSE(p.valid);
        return p.why_invalid;
    };
    const std::vector<power_row> r = reads(10, 0, battery_mode::idle);
    const std::vector<length_row> ls = pass_lengths(0);
    EXPECT_EQ(why(summarise_pass(battery_mode::idle, true, 0, 69, ls, r, true, 0)), "smoke");
    EXPECT_EQ(why(summarise_pass(battery_mode::any, false, 0, 69, ls, r, true, 0)),
              "no battery condition");
    EXPECT_EQ(why(pass(battery_mode::idle, 0, 0.999, 0, 20, 0, 35, 3)), "exit 3");
    EXPECT_EQ(why(summarise_pass(battery_mode::idle, false, 0, 70, ls, r, true, 0)),
              "69 of 70 lengths run");
    EXPECT_EQ(why(pass(battery_mode::idle, 0, 0.999, 0, 20, 0, 35, 0, false)),
              "reference guard failed");
    std::vector<length_row> bad = ls;
    bad[4].consistent = false;
    EXPECT_EQ(why(summarise_pass(battery_mode::idle, false, 0, 69, bad, r, true, 0)),
              "1 lengths' losses do not match their cells");
    std::vector<length_row> other = ls;
    for (length_row &l : other) {
        if (l.n == 663552) {
            l.identity_ratio = 1.011;
        }
    }
    EXPECT_EQ(why(summarise_pass(battery_mode::idle, false, 0, 69, other, r, true, 0)),
              "instructions per call differ from m1-aa-6's");
    std::vector<power_row> swapped = r;
    swapped[3].p.adapter_watts_ips = 30;
    EXPECT_EQ(why(summarise_pass(battery_mode::idle, false, 0, 69, ls, swapped, true, 0)),
              "the adapter's watts are unread or changed");
    EXPECT_EQ(why(summarise_pass(battery_mode::idle, false, 0, 69, ls, {}, true, 0)),
              "the adapter's watts are unread or changed");
    std::vector<length_row> censored = ls;
    int k = 0;
    for (length_row &l : censored) {
        const top_ref *t = find_top(l.n);
        if (t != nullptr && t->high_power && k++ < 2) {
            l.rounds_kept = 19;
        }
    }
    EXPECT_EQ(why(summarise_pass(battery_mode::idle, false, 0, 69, censored, r, true, 0)),
              "9 of 11 high-power lengths kept 20 rounds");
}

TEST(ClockDiag2, ReadingTableFixedBeforeThePasses)
{
    const pass_summary c10 = pass(battery_mode::charging, 10, 0.96, 50);
    const pass_summary c4 = pass(battery_mode::charging, 4, 0.997);
    const pass_summary i0 = pass(battery_mode::idle, 0, 0.999);
    const pass_summary i0b = pass(battery_mode::idle, 0, 0.998);
    const pass_summary i1 = pass(battery_mode::idle, 1, 0.999);
    const pass_summary i2 = pass(battery_mode::idle, 2, 0.999);
    const pass_summary imarg = pass(battery_mode::idle, 0, 0.985, 10);
    auto v = [](const pass_summary *c, const pass_summary *a, const pass_summary *b) {
        return read_passes(c, a, b).verdict;
    };
    EXPECT_EQ(v(&c10, &i0, &i0b), "battery_rule");
    EXPECT_EQ(v(&c10, &i1, &i0), "battery_rule");
    EXPECT_EQ(v(&c10, &i2, &i0), "not_enough");
    EXPECT_EQ(v(&c10, &i0, &i2), "not_enough");
    EXPECT_EQ(v(nullptr, &i2, nullptr), "not_enough");
    EXPECT_EQ(v(&c10, &imarg, &i0), "marginal");
    // Charging lower by >= 0.005 on 9 of 11 without losing 5 lengths still reproduces.
    const pass_summary c_low = pass(battery_mode::charging, 0, 0.993);
    EXPECT_EQ(v(&c_low, &i0, &i0b), "battery_rule");
    // Charging that does not reproduce, is missing, or is invalid: unconfirmed.
    EXPECT_EQ(v(&c4, &i0, &i0b), "battery_rule_unconfirmed");
    EXPECT_EQ(v(nullptr, &i0, &i0b), "battery_rule_unconfirmed");
    const pass_summary c_bad = pass(battery_mode::charging, 10, 0.96, 50, 5, 5);
    EXPECT_EQ(v(&c_bad, &i0, &i0b), "battery_rule_unconfirmed");
    // The charging pass stopped at the reference guard: reproduced.
    const pass_summary c_guard =
        summarise_pass(battery_mode::charging, false, 5, 69, {}, {}, false, 4.30e9);
    EXPECT_EQ(v(&c_guard, &i0, &i0b), "battery_rule");
    // One valid idle pass is enough, without a null control.
    const pass_summary i_bad = pass(battery_mode::idle, 0, 0.999, 0, 5, 5);
    EXPECT_EQ(v(&c10, &i0, &i_bad), "battery_rule");
    EXPECT_EQ(v(&c10, nullptr, &i0), "battery_rule");
    // The null control: idle passes 0.005 apart on 5 of 11.
    const pass_summary i_far = pass(battery_mode::idle, 0, 0.9935);
    EXPECT_EQ(v(&c10, &i0, &i_far), "noisy");
    const pass_summary i_near = pass(battery_mode::idle, 0, 0.9945);
    EXPECT_EQ(v(&c10, &i0, &i_near), "battery_rule");
    // No decision.
    EXPECT_EQ(v(&c10, nullptr, nullptr), "invalid");
    EXPECT_EQ(v(&c10, &i_bad, nullptr), "invalid");
    EXPECT_EQ(v(&i0, &c10, nullptr), "invalid");
    const pass_summary i30 = pass(battery_mode::idle, 0, 0.999, 0, 20, 0, 30);
    EXPECT_EQ(v(&c10, &i0, &i30), "invalid");
    // The reading names the passes it read.
    const reading r = read_passes(&c10, &i0, nullptr);
    ASSERT_GE(r.lines.size(), 4u);
    EXPECT_EQ(r.lines[0].rfind("charging: valid", 0), 0u) << r.lines[0];
    EXPECT_EQ(r.lines[2], "idle-2: no pass");
    EXPECT_NE(r.lines.back().find("battery_rule"), std::string::npos);
}

TEST(ClockDiag2, PassSummaryRoundTrips)
{
    pass_summary p = pass(battery_mode::charging, 6, 0.95, 40, 19, 1);
    const std::string line = p.format();
    pass_summary q;
    ASSERT_TRUE(pass_summary::parse(pass_summary::header(), line, q));
    EXPECT_EQ(q.format(), line);
    EXPECT_EQ(q.mode, battery_mode::charging);
    EXPECT_EQ(q.l2, 6);
    EXPECT_EQ(q.missing_band, p.missing_band);
    EXPECT_EQ(q.hp_median.size(), 11u);
    EXPECT_EQ(q.valid, p.valid);
    EXPECT_EQ(q.why_invalid, p.why_invalid);
    EXPECT_FALSE(pass_summary::parse("mode\tl2", line, q));
    EXPECT_FALSE(pass_summary::parse(pass_summary::header(), line + "\textra", q));
    std::string broken = line;
    broken.replace(0, broken.find('\t'), "full");
    EXPECT_FALSE(pass_summary::parse(pass_summary::header(), broken, q));
}

TEST(ClockDiag2, IdleGateNeedsTheBatteryFullOrHolding)
{
    // The page's idle gate: 0 to 100 mA with the battery full or holding (FullyCharged, or not
    // IsCharging). A battery still charging slowly is neither.
    power_sample p = battery(80);
    p.is_charging = 1;
    p.fully_charged = 0;
    EXPECT_EQ(battery_state(p), "neither");
    EXPECT_FALSE(gate_ok(battery_mode::idle, p));
    p.fully_charged = 1;
    EXPECT_EQ(battery_state(p), "idle");
    EXPECT_TRUE(gate_ok(battery_mode::idle, p));
    p.fully_charged = 0;
    p.is_charging = 0;
    EXPECT_EQ(battery_state(p), "idle");
    p.is_charging = kNaN;
    p.fully_charged = kNaN;
    EXPECT_EQ(battery_state(p), "neither");
    // During a pass the current band alone applies.
    p.is_charging = 1;
    p.fully_charged = 0;
    EXPECT_TRUE(in_condition(battery_mode::idle, p));
    // The charging gate does not look at the two fields.
    power_sample c = battery(2400);
    c.is_charging = kNaN;
    c.fully_charged = kNaN;
    EXPECT_EQ(battery_state(c), "charging");
}

// L2's sentinel clause looks only at the tries of the round that was lost (run_length stops at
// the first lost round, so it is the length's last round).
TEST(ClockDiag2, SentinelClauseLooksOnlyAtTheLostRound)
{
    auto try_rows = [](int round, int rt, bool sentinel_stuck, unsigned marker) {
        std::vector<ledger_row> v;
        if (sentinel_stuck) {
            for (int bt = 0; bt <= 3; ++bt) {
                v.push_back(lrow(round, rt, "sentinel", bt, kFlagFrequency, false));
            }
        } else {
            v.push_back(lrow(round, rt, "sentinel", 0, 0, true));
        }
        v.push_back(lrow(round, rt, "plan", 0, 0, true));
        v.push_back(lrow(round, rt, "twin", 0, 0, true));
        if (marker != 0) {
            v.push_back(lrow(round, rt, "round", 0, marker, false));
        }
        return v;
    };
    auto join = [](std::vector<std::vector<ledger_row>> parts) {
        std::vector<ledger_row> v;
        for (const auto &p : parts) {
            v.insert(v.end(), p.begin(), p.end());
        }
        return v;
    };
    // Round 0: try 0's sentinel stays at the low clock, try 1 is kept. Round 1: every try lost to
    // host load with clean sentinels.
    const std::vector<ledger_row> early =
        join({try_rows(0, 0, true, kFlagSentinel), try_rows(0, 1, false, 0),
              try_rows(1, 0, false, kFlagHostLoad), try_rows(1, 1, false, kFlagHostLoad),
              try_rows(1, 2, false, kFlagHostLoad), try_rows(1, 3, false, kFlagHostLoad)});
    const length_row a = attribute(1, 65536, 1, result_with(true, true, true), early, kRef);
    EXPECT_TRUE(a.lost_round);
    EXPECT_TRUE(a.consistent);
    EXPECT_FALSE(a.round_sentinel_f2);
    EXPECT_FALSE(lost_to_flag2(a));
    // A stuck flag-2 sentinel in one try of the lost round counts.
    const std::vector<ledger_row> late =
        join({try_rows(0, 0, false, 0), try_rows(1, 0, false, kFlagHostLoad),
              try_rows(1, 1, false, kFlagHostLoad), try_rows(1, 2, true, kFlagSentinel),
              try_rows(1, 3, false, kFlagHostLoad)});
    const length_row b = attribute(1, 65536, 1, result_with(true, true, true), late, kRef);
    EXPECT_TRUE(b.round_sentinel_f2);
    EXPECT_TRUE(lost_to_flag2(b));
}

TEST(ClockDiag2, ReadingThresholdsAtTheirBoundaries)
{
    const pass_summary i0 = pass(battery_mode::idle, 0, 0.999);
    const pass_summary i0b = pass(battery_mode::idle, 0, 0.998);
    auto v = [](const pass_summary *c, const pass_summary *a, const pass_summary *b) {
        return read_passes(c, a, b).verdict;
    };
    // Charging lower than idle-1 by >= 0.005 on 9 of 11 reproduces; on 8 it does not.
    pass_summary c9 = pass(battery_mode::charging, 0, 0.999);
    for (std::size_t k = 0; k < 9; ++k) {
        c9.hp_median[k] = 0.993;
    }
    EXPECT_EQ(v(&c9, &i0, &i0b), "battery_rule");
    pass_summary c8 = c9;
    c8.hp_median[8] = 0.999;
    EXPECT_EQ(v(&c8, &i0, &i0b), "battery_rule_unconfirmed");
    // Charging L2 of 5 reproduces on its own; 4 does not.
    const pass_summary c5 = pass(battery_mode::charging, 5, 0.997);
    const pass_summary c4 = pass(battery_mode::charging, 4, 0.997);
    EXPECT_EQ(v(&c5, &i0, &i0b), "battery_rule");
    EXPECT_EQ(v(&c4, &i0, &i0b), "battery_rule_unconfirmed");
    // The shift: 5 of 11 is noisy, 4 is not.
    pass_summary s5 = i0;
    for (std::size_t k = 0; k < 5; ++k) {
        s5.hp_median[k] = 0.9935;
    }
    EXPECT_EQ(v(&c5, &i0, &s5), "noisy");
    pass_summary s4 = s5;
    s4.hp_median[4] = 0.999;
    EXPECT_EQ(v(&c5, &i0, &s4), "battery_rule");
    // Differences of exactly 0.00500 in the recorded 5 decimals count, though the doubles'
    // difference falls below 0.005.
    const pass_summary ie = pass(battery_mode::idle, 0, 0.99001);
    const pass_summary ce = pass(battery_mode::charging, 0, 0.98501);
    EXPECT_EQ(v(&ce, &ie, nullptr), "battery_rule");
    pass_summary ia = pass(battery_mode::idle, 0, 0.99006);
    pass_summary ib = ia;
    for (std::size_t k = 0; k < 5; ++k) {
        ib.hp_median[k] = 0.99506;
    }
    EXPECT_EQ(v(&c5, &ia, &ib), "noisy");
    // With idle-1 invalid, the charging pass is compared with idle-2, and the reading says so.
    const pass_summary i_bad = pass(battery_mode::idle, 0, 0.999, 0, 5, 5);
    const pass_summary c_low = pass(battery_mode::charging, 0, 0.993);
    const reading r = read_passes(&c_low, &i_bad, &i0);
    EXPECT_EQ(r.verdict, "battery_rule");
    EXPECT_NE(std::find_if(r.lines.begin(), r.lines.end(),
                           [](const std::string &l) {
                               return l.rfind("charging lower than idle-2", 0) == 0;
                           }),
              r.lines.end());
    // One high-power length under 20 kept rounds leaves 10 of 11: still valid.
    std::vector<length_row> one = pass_lengths(0);
    for (length_row &l : one) {
        if (l.n == 663552) {
            l.rounds_kept = 19;
        }
    }
    const pass_summary k10 = summarise_pass(battery_mode::idle, false, 0, 69, one,
                                            reads(10, 0, battery_mode::idle), true, 4.415e9);
    EXPECT_EQ(k10.hp_kept20, 10);
    EXPECT_TRUE(k10.valid) << k10.why_invalid;
}

// ---- The driver, with a fake harness environment -----------------------------------------------

std::uint64_t ticks_for(double secs)
{
    return static_cast<std::uint64_t>(std::llround(secs * 1e9 / ticks_to_ns(1)));
}

struct fake_ctx;

// A fake machine: a clock in the Mac's timebase that moves with spins, untimed calls and timed
// batches; a bench thread whose CPU time moves with it; the other cores at 0.1 core; a battery
// whose readings update once a minute. Batches run at f_hz, or 4.1 GHz (flag 2) for the lengths in
// low; the sentinel at f_sentinel.
struct machine {
    std::vector<std::string> log; // make, run, spin, time, release, in order
    std::uint64_t t0 = ticks_for(1000.0);
    std::uint64_t t = t0;
    double thread_ns = 0;
    double f_hz = 4.415e9, f_sentinel = 4.415e9;
    bool sentinel_csw = false; // every sentinel batch with a context switch (flag 3)
    std::set<std::uint64_t> low;
    double ia_ma = 0;
    bool files_exist = false, qos_ok = true, create_fails = false;
    std::vector<check> checks{{"ac_power", true, "AC"},
                              {"bench_lock", true, "held"},
                              {"no_fuzz_processes", true, "none"}};
    std::vector<std::unique_ptr<fake_ctx>> ctxs;
    // Factories made per blob: plan first, then twin. Every blob stays alive in alive, so no
    // later blob reuses an address and inherits an earlier blob's count.
    std::map<const void *, int> made;
    std::vector<blob_ptr> alive;
    int preflights = 0, powers = 0, creates = 0, configs = 0, flushes = 0, time_calls = 0;
    std::vector<std::uint64_t> blobs;
    std::vector<std::pair<std::string, std::string>> config;
    std::vector<std::string> said;

    void advance(std::uint64_t ticks)
    {
        t += ticks;
        thread_ns += ticks_to_ns(ticks);
    }
    cpu_ticks agg() const
    {
        const double elapsed_ns = ticks_to_ns(t - t0);
        cpu_ticks c;
        c.ncpu = 10;
        c.total = static_cast<std::uint64_t>(10 * elapsed_ns / 1e7);
        c.busy = static_cast<std::uint64_t>((thread_ns + 0.1 * elapsed_ns) / 1e7);
        c.thread_ns = static_cast<std::uint64_t>(thread_ns);
        c.ok = true;
        return c;
    }
};

struct fake_ctx {
    machine *m = nullptr;
    std::uint64_t n = 0;
    std::string id;
};

double call_ns(std::uint64_t n)
{
    // The sentinel's m is 64; a top-band call is one batch; the rest are short.
    return n == 1024 ? 1744.0 : (n >= 65536 ? 200000.0 : 3000.0);
}

void fake_run(void *ctx)
{
    auto *c = static_cast<fake_ctx *>(ctx);
    c->m->log.push_back("run " + c->id);
    c->m->advance(ticks_for(call_ns(c->n) * 1e-9));
}

blob_ptr fake_blob(machine &m, std::uint64_t n)
{
    m.blobs.push_back(n);
    m.alive.push_back(
        std::make_shared<const std::vector<std::uint8_t>>(8, static_cast<std::uint8_t>(n % 251)));
    return m.alive.back();
}

// Draws two offsets, as plan_factory draws per buffer; the first factory of a blob is the plan's,
// the second the twin's (the sentinel's blob has one).
factory fake_factory(machine &m, const blob_ptr &blob, std::uint64_t n)
{
    const int k = m.made[blob.get()]++;
    const std::string id =
        n == 1024 && m.made.size() == 1 ? "sentinel" : (k == 0 ? "plan" : "twin");
    return [&m, n, id](ref::SplitMix64 &rng) {
        rng.below(32);
        rng.below(32);
        m.log.push_back("make " + id);
        m.ctxs.push_back(std::make_unique<fake_ctx>(fake_ctx{&m, n, id}));
        instance inst;
        inst.run = fake_run;
        inst.ctx = m.ctxs.back().get();
        machine *mp = &m;
        inst.release = [mp, id] { mp->log.push_back("release " + id); };
        return inst;
    };
}

bench_env fake_env(machine &m)
{
    bench_env e;
    e.time = [&m](const instance &inst, std::uint64_t mm) {
        const auto *c = static_cast<const fake_ctx *>(inst.ctx);
        m.log.push_back("time " + c->id + " " + std::to_string(mm));
        ++m.time_calls;
        batch b;
        b.m = mm;
        const double ns = call_ns(c->n) * static_cast<double>(mm);
        b.ticks = ticks_for(ns * 1e-9);
        b.frequency_hz = c->id == "sentinel"      ? m.f_sentinel
                         : m.low.count(c->n) != 0 ? 4.1e9
                                                  : m.f_hz;
        b.cycles = b.pcycles = static_cast<std::uint64_t>(std::llround(4.4 * ns));
        const top_ref *t = find_top(c->n);
        b.instructions = t != nullptr && c->id != "sentinel"
                             ? static_cast<std::uint64_t>(t->instructions_per_call) * mm
                             : 4 * b.cycles;
        b.csw = c->id == "sentinel" && m.sentinel_csw ? 1 : 0;
        m.advance(b.ticks);
        return b;
    };
    e.spin = [&m](double secs) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "spin %g", secs);
        m.log.push_back(buf);
        m.advance(ticks_for(secs));
    };
    e.now = [&m] { return m.t; };
    e.cpu = [&m] { return m.agg(); };
    return e;
}

std::string table_rows(std::uint64_t refused = 0)
{
    std::string rows = "n\tclass\tsplit\toctave\n";
    for (std::uint64_t n : kOrder) {
        rows += std::to_string(n) + "\tsmooth\t" + (n == refused ? "testA" : "train") + "\t1\n";
    }
    return rows;
}

pass_hooks fake_hooks(machine &m)
{
    pass_hooks h;
    h.smooth7 = smooth7;
    h.files_absent = [&m](std::string &why) {
        if (m.files_exist) {
            why = "out/config.tsv exists";
        }
        return !m.files_exist;
    };
    h.preflight = [&m] {
        ++m.preflights;
        return m.checks;
    };
    h.qos = [&m] { return m.qos_ok; };
    h.power = [&m] {
        ++m.powers;
        power_sample p = battery(m.ia_ma);
        p.update_time = std::floor(ticks_to_ns(m.t - m.t0) / 60e9); // once a minute
        return p;
    };
    h.thermal = [] { return 0.0; };
    h.threads = [] { return 1; };
    h.create_files = [&m](std::string &why) {
        ++m.creates;
        if (m.create_fails) {
            why = "cannot create out/ledger.tsv";
        }
        return !m.create_fails;
    };
    h.config = [&m](const std::vector<std::pair<std::string, std::string>> &kv) {
        ++m.configs;
        m.config = kv;
    };
    h.flush = [&m](const pass_data &) { ++m.flushes; };
    h.say = [&m](const std::string &s) { m.said.push_back(s); };
    h.env = fake_env(m);
    h.cpu_sample = [&m] {
        clockdiag::cpu_sample s;
        s.agg = m.agg();
        s.busy.assign(10, 0);
        s.total.assign(10, s.agg.total / 10);
        s.busy[9] = s.agg.busy;
        return s;
    };
    h.to_ns = [](std::uint64_t x) { return ticks_to_ns(x); };
    h.blob_for = [&m](std::uint64_t n) { return fake_blob(m, n); };
    h.make_factory = [&m](const blob_ptr &b) {
        return fake_factory(m, b, m.blobs.empty() ? 0 : m.blobs.back());
    };
    h.cluster_map = "EEEEEEPPPP";
    return h;
}

pass_result run(machine &m, const pass_config &pc, const std::string &out, pass_data &d,
                std::uint64_t refused = 0)
{
    const length_table t = length_table::parse(table_rows(refused));
    return run_pass(t, pc, out, "/Users/someone", 1.5, m.t0, fake_hooks(m), d);
}

pass_config full(battery_mode m)
{
    return make_config(false, m, true);
}

TEST(ClockDiag2, PassRefusesBeforeAnyHookAndCreatesNothing)
{
    {
        machine m;
        pass_data d;
        EXPECT_EQ(run(m, full(battery_mode::idle), "out", d, 663552).exit, 2);
        EXPECT_EQ(m.preflights + m.powers + m.creates + m.time_calls, 0);
    }
    {
        machine m;
        pass_data d;
        EXPECT_EQ(run(m, make_config(false, battery_mode::idle, false), "out", d).exit, 2);
        EXPECT_EQ(m.preflights + m.powers + m.creates, 0);
    }
    for (const char *bad : {"results/raw/x", "results/prereg", "a/../b", "RESULTS/Raw"}) {
        machine m;
        pass_data d;
        EXPECT_EQ(run(m, full(battery_mode::idle), bad, d).exit, 2) << bad;
        EXPECT_EQ(m.preflights, 0) << bad;
    }
    {
        machine m;
        pass_data d;
        EXPECT_EQ(run(m, make_config(true, battery_mode::any, false), "results/dev/smoke", d).exit,
                  2);
    }
    {
        machine m;
        m.files_exist = true;
        pass_data d;
        EXPECT_EQ(run(m, full(battery_mode::idle), "out", d).exit, 8);
        EXPECT_EQ(m.preflights + m.creates, 0);
    }
    {
        // The files cannot be created after the gate: 8 as well, with nothing timed.
        machine m;
        m.create_fails = true;
        pass_data d;
        EXPECT_EQ(run(m, full(battery_mode::idle), "out", d).exit, 8);
        EXPECT_EQ(m.creates, 1);
        EXPECT_EQ(m.configs + m.time_calls, 0);
        EXPECT_TRUE(m.log.empty());
    }
}

TEST(ClockDiag2, PassWaitsOnThePreflightAndTheBattery)
{
    {
        machine m;
        m.checks.push_back({"load_average", false, "15-min 1.7"});
        pass_data d;
        EXPECT_EQ(run(m, full(battery_mode::idle), "out", d).exit, 6);
        EXPECT_EQ(m.powers + m.creates + m.time_calls, 0);
    }
    {
        machine m;
        m.qos_ok = false;
        pass_data d;
        EXPECT_EQ(run(m, full(battery_mode::idle), "out", d).exit, 6);
        EXPECT_EQ(m.powers + m.creates, 0);
    }
    {
        // Draining on AC is neither idle nor charging.
        machine m;
        m.ia_ma = -337;
        pass_data d;
        const pass_result r = run(m, full(battery_mode::idle), "out", d);
        EXPECT_EQ(r.exit, 4);
        EXPECT_EQ(m.powers, 1);
        EXPECT_EQ(m.creates + m.configs + m.time_calls, 0);
        EXPECT_TRUE(m.log.empty());
        EXPECT_EQ(d.gate_state, "neither");
    }
    {
        machine m;
        m.ia_ma = 1999;
        pass_data d;
        EXPECT_EQ(run(m, full(battery_mode::charging), "out", d).exit, 4);
        EXPECT_EQ(m.creates, 0);
    }
    {
        machine m;
        m.ia_ma = kNaN;
        pass_data d;
        EXPECT_EQ(run(m, full(battery_mode::idle), "out", d).exit, 7);
        EXPECT_EQ(m.creates + m.time_calls, 0);
    }
    {
        // Smoke needs only the lock and no fuzz processes, and takes any battery.
        machine m;
        m.checks.push_back({"load_average", false, "15-min 1.7"});
        m.ia_ma = kNaN;
        pass_data d;
        const pass_result r = run(m, make_config(true, battery_mode::any, false), "/tmp/smoke", d);
        EXPECT_EQ(r.exit, 0);
        EXPECT_EQ(d.lengths.size(), kSmokeLengths.size());
        EXPECT_FALSE(r.summary.valid);
    }
}

TEST(ClockDiag2, PassStopsAtTheSentinelAndTheReferenceGuard)
{
    {
        machine m;
        m.f_sentinel = 4.30e9; // 2.6% below 4.415 GHz
        m.ia_ma = 2400;        // charging, so the gate passes
        pass_data d;
        const pass_result r = run(m, full(battery_mode::charging), "out", d);
        EXPECT_EQ(r.exit, 5);
        EXPECT_EQ(m.creates, 1);
        EXPECT_EQ(m.configs, 1);
        EXPECT_EQ(m.blobs, std::vector<std::uint64_t>{1024}); // no length planned or timed
        EXPECT_FALSE(d.ref_ok);
        EXPECT_FALSE(r.summary.valid);
        EXPECT_TRUE(d.lengths.empty());
    }
    {
        // A smoke pass is never valid: it reports the guard and runs its lengths.
        machine m;
        m.f_sentinel = 4.30e9;
        pass_data d;
        const pass_result r = run(m, make_config(true, battery_mode::any, false), "/tmp/smoke", d);
        EXPECT_EQ(r.exit, 0);
        EXPECT_FALSE(d.ref_ok);
        EXPECT_EQ(d.lengths.size(), kSmokeLengths.size());
        EXPECT_FALSE(r.summary.ref_ok);
        EXPECT_FALSE(r.summary.valid);
        EXPECT_NE(std::find_if(m.said.begin(), m.said.end(),
                               [](const std::string &s) {
                                   return s.find("a full pass stops here") != std::string::npos;
                               }),
                  m.said.end());
    }
    {
        machine m;
        m.sentinel_csw = true; // flag 3 on every try
        pass_data d;
        const pass_result r = run(m, full(battery_mode::idle), "out", d);
        EXPECT_EQ(r.exit, 1);
        EXPECT_EQ(m.creates, 1);
        EXPECT_TRUE(d.lengths.empty());
    }
}

TEST(ClockDiag2, PassMakesFcpAasCallsInFcpAasOrder)
{
    // The pass on the fake machine, with 518616 at the low clock.
    machine m;
    m.low = {518616};
    pass_data d;
    // Flag 2 and flag 6 at the values the A/A runs this diagnostic followed ran under (deviation
    // 4): 2% and 6%. The harness default is 10% for both since Stage B's run 1, under which the
    // fake's low clock, 4.1 of 4.4 GHz, is no longer flagged.
    pass_config pc = full(battery_mode::idle);
    pc.cfg.th.frequency_tol = 0.02;
    pc.cfg.th.sentinel_tol = 0.06;
    const pass_result r = run(m, pc, "out", d);
    ASSERT_EQ(r.exit, 0);

    // bench/aa_main.cpp's steps, transcribed, on a second fake machine with the same seed and
    // the same lengths in the same order. The pass does not shuffle: its order is the one
    // fcp_aa's shuffle gave (OrderIsFcpAasShuffleWithItsDefaultSeed).
    machine a;
    a.low = {518616};
    const bench_env e = fake_env(a);
    std::vector<ledger_row> rows;
    ref::SplitMix64 rng(pc.seed);
    e.spin(aa::kRefWarmS);
    candidate sentinel{"sentinel", fake_factory(a, fake_blob(a, aa::kSentinelN), 1024), 0};
    const sentinel_preflight sp = run_sentinel_preflight(sentinel, rng, pc.cfg, e, aa::kRefBatches);
    ASSERT_TRUE(sp.ok);
    for (std::uint64_t n : pc.lengths) {
        const blob_ptr blob = fake_blob(a, n);
        candidate plan{"plan", fake_factory(a, blob, n), 0};
        plan.m = probe_after_pause(plan, rng, pc.cfg, e);
        std::vector<candidate> cands{plan, candidate{"twin", fake_factory(a, blob, n), plan.m}};
        run_length(
            n, cands, sentinel, sp.ref, pc.cfg, rng,
            [&](const ledger_row &row) { rows.push_back(row); }, e);
    }

    // Every make, untimed call, spin, timed batch and release; the first difference if any.
    const std::size_t common = std::min(m.log.size(), a.log.size());
    std::size_t first = 0;
    while (first < common && m.log[first] == a.log[first]) {
        ++first;
    }
    EXPECT_EQ(m.log.size(), a.log.size());
    if (first < common) {
        ADD_FAILURE() << "event " << first << " of " << common << ": pass \"" << m.log[first]
                      << "\", fcp_aa \"" << a.log[first] << "\"";
    }
    EXPECT_EQ(m.blobs, a.blobs);
    ASSERT_EQ(d.ledger.size(), rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        ASSERT_EQ(ledger_line(d.ledger[i].r, 0), ledger_line(rows[i], 0)) << i;
        if (i > 0) {
            ASSERT_GE(d.ledger[i].t_us, d.ledger[i - 1].t_us) << i;
        }
    }
    EXPECT_DOUBLE_EQ(d.sp.ref.frequency_hz, sp.ref.frequency_hz);

    // What the pass recorded beside them.
    EXPECT_TRUE(d.problems.empty());
    ASSERT_EQ(d.lengths.size(), 69u);
    int round_tries = 0;
    for (const length_row &l : d.lengths) {
        EXPECT_TRUE(l.consistent) << l.n;
        EXPECT_EQ(lost_to_flag2(l), l.n == 518616) << l.n;
        round_tries += l.round_tries;
    }
    ASSERT_EQ(static_cast<int>(d.rounds.size()), round_tries);
    for (const round_row &rr : d.rounds) {
        EXPECT_TRUE(rr.flag4_agrees) << rr.n << " " << rr.round;
        EXPECT_NEAR(rr.host_load, 0.1, 0.02) << rr.n << " " << rr.round;
    }
    // The battery: the gate's read, one before each length, the final one; none inside a length.
    ASSERT_EQ(d.power.size(), 1u + 69u + 1u);
    EXPECT_EQ(m.powers, 71);
    EXPECT_EQ(d.power.front().kind, "gate");
    EXPECT_EQ(d.power[1].kind, "length_start");
    EXPECT_EQ(d.power[1].n, kOrder[0]);
    EXPECT_EQ(d.power.back().kind, "final");
    EXPECT_EQ(r.summary.l2, 1);
    EXPECT_EQ(r.summary.missing, 1);
    EXPECT_TRUE(r.summary.coverage_ok);
    EXPECT_TRUE(r.summary.identity_ok);
    EXPECT_GE(r.summary.updates, 10);
    EXPECT_TRUE(r.summary.valid) << r.summary.why_invalid;
    EXPECT_EQ(m.flushes, 1 + 69 + 1);
}

TEST(ClockDiag2, ConfigKeysAreUnique)
{
    // fcp_aa's values in force hold deviation 5's battery_gate and battery_during, so this tool's
    // own gate keys must not reuse those names.
    machine m;
    pass_data d;
    ASSERT_EQ(run(m, full(battery_mode::idle), "out", d).exit, 0);
    std::set<std::string> keys;
    for (const auto &kv : m.config) {
        EXPECT_TRUE(keys.insert(kv.first).second) << "repeated key " << kv.first;
    }
    EXPECT_EQ(keys.count("diag_battery_gate"), 1u);
    EXPECT_EQ(keys.count("diag_battery_during"), 1u);
}

TEST(ClockDiag2, PassSaysWhatItIsFirstAndWritesNoStatistic)
{
    machine m;
    pass_data d;
    const pass_config pc = full(battery_mode::idle);
    ASSERT_EQ(run(m, pc, "out", d).exit, 0);
    ASSERT_GE(m.config.size(), 6u);
    const std::vector<std::pair<std::string, std::string>> first{
        {"tool", "fcp_clockdiag2"}, {"diagnostic", "clock-diag-2 (docs/clock-diag-2.md)"},
        {"scored", "no"},           {"aa_attempt", "no"},
        {"battery_mode", "idle"},   {"mode", "full"},
    };
    for (std::size_t i = 0; i < first.size(); ++i) {
        EXPECT_EQ(m.config[i], first[i]) << i;
    }
    // Then fcp_aa's values in force, with this tool's seed.
    aa::run_settings run_s;
    run_s.seed = pc.seed;
    run_s.max_load15 = 1.5;
    run_s.lengths = 69;
    run_s.lengths_sha256 = std::string(builtin_lengths_sha256());
    const aa::key_values values = aa::values_in_force(session_config{}, run_s);
    ASSERT_GE(m.config.size(), first.size() + values.size());
    for (std::size_t i = 0; i < values.size(); ++i) {
        EXPECT_EQ(m.config[first.size() + i], values[i]) << i;
    }
    EXPECT_NE(std::find(m.said.begin(), m.said.end(), aa::values_line(values)), m.said.end());
    EXPECT_NE(pc.seed, aa::kDefaultSeed);
    // No T and no a: no column of either, and no time per candidate.
    for (const std::string &hdr :
         {length_row::header(), pass_summary::header(), round_row::header(), power_row::header()}) {
        for (const std::string &cell :
             {"T_plan", "T_twin", "\ta\t", "mean_a", "plan_ns", "twin_ns"}) {
            EXPECT_EQ(hdr.find(cell), std::string::npos) << cell << " in " << hdr;
        }
    }
    // The home directory never reaches stdout.
    for (const std::string &s : m.said) {
        EXPECT_EQ(s.find("/Users/someone"), std::string::npos) << s;
    }
}

TEST(ClockDiag2, ConfigsInForce)
{
    const pass_config s = make_config(true, battery_mode::any, false);
    EXPECT_EQ(s.lengths, std::vector<std::uint64_t>(kSmokeLengths.begin(), kSmokeLengths.end()));
    EXPECT_EQ(s.cfg.rounds, kSmokeRounds);
    const pass_config f = full(battery_mode::idle);
    EXPECT_EQ(f.lengths, std::vector<std::uint64_t>(kOrder.begin(), kOrder.end()));
    EXPECT_EQ(f.cfg.rounds, 31);
    EXPECT_EQ(f.cfg.max_reruns, 3);
    EXPECT_DOUBLE_EQ(f.cfg.batch_pause_s, 0.1);
    EXPECT_DOUBLE_EQ(f.cfg.probe_pause_s, 0.1);
    EXPECT_DOUBLE_EQ(f.cfg.th.frequency_tol, 0.10);
    EXPECT_DOUBLE_EQ(f.cfg.th.sentinel_tol, 0.10);
    EXPECT_DOUBLE_EQ(f.cfg.th.max_host_load, 0.5);
    EXPECT_EQ(f.seed, kDefaultSeed);
}

} // namespace
} // namespace fcp::bench::clockdiag2
