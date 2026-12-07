// fcp_micro (bench/micro.hpp): the grid against docs/stage-a.md, the plans and loops, the rows and
// the driver. Nothing here times anything: plans and loops run once, untimed, and the driver runs
// on a fake clock.
#include "micro.hpp"

#include "fcp/fcp.h"
#include "rng.hpp"
#include "sha256.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <map>
#include <memory>
#include <numbers>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::bench;
using namespace fcp::bench::micro;

const length_table &table()
{
    return length_table::builtin();
}

const std::vector<case_spec> &all()
{
    static const std::vector<case_spec> g = grid(table());
    return g;
}

const case_spec &find(const std::string &id)
{
    for (const case_spec &c : all()) {
        if (c.id == id) {
            return c;
        }
    }
    ADD_FAILURE() << "no case " << id;
    static const case_spec none;
    return none;
}

int count_prefix(const std::string &prefix)
{
    return static_cast<int>(std::count_if(all().begin(), all().end(), [&](const case_spec &c) {
        return c.suite.rfind(prefix, 0) == 0;
    }));
}

// ---- The grid against the page ------------------------------------------------------------------

TEST(MicroGrid, CountsAreThePages)
{
    ASSERT_TRUE(table().ok());
    EXPECT_EQ(all().size(), 759u);
    EXPECT_EQ(count_prefix("clock") + count_prefix("fp") + count_prefix("ls"), 7);
    EXPECT_EQ(count_prefix("chase"), 29);
    EXPECT_EQ(count_prefix("bw.copy"), 61);
    EXPECT_EQ(count_prefix("bw.zero"), 31);
    EXPECT_EQ(count_prefix("bw.cmul"), 31);
    EXPECT_EQ(count_prefix("bw.addb"), 31);
    EXPECT_EQ(count_prefix("stride."), 191);
    std::map<std::string, int> per_unit;
    for (const case_spec &c : all()) {
        ++per_unit[c.unit];
    }
    EXPECT_EQ(per_unit.size(), 25u);
    EXPECT_EQ(per_unit["stride.read.L1"], 21);
    EXPECT_EQ(per_unit["stride.read.L2"], 38);
    EXPECT_EQ(per_unit["stride.read.DRAM"], 38);
    EXPECT_EQ(per_unit["stride.write.L1"], 20);
    EXPECT_EQ(per_unit["stride.write.L2"], 37);
    EXPECT_EQ(per_unit["stride.write.DRAM"], 37);
    EXPECT_EQ(count_prefix("gather.") + count_prefix("scatter."), 124);
    for (unsigned r : kCodeletRadices) {
        EXPECT_EQ(per_unit["codelet.r" + std::to_string(r)], 26) << r;
    }
    EXPECT_EQ(per_unit["codelet.generic"], 45);
    EXPECT_EQ(count_prefix("chain"), 27);

    std::set<std::string> ids;
    std::uint64_t max_n = 0;
    for (const case_spec &c : all()) {
        EXPECT_TRUE(ids.insert(c.id).second) << c.id;
        max_n = std::max(max_n, c.n);
        EXPECT_GT(c.units, 0u) << c.id;
    }
    EXPECT_EQ(max_n, 2113536u);
}

TEST(MicroGrid, GroupsAreCutByUnit)
{
    const auto groups = groups_of(all());
    ASSERT_EQ(groups.size(), 48u);
    std::map<std::string, std::vector<std::size_t>> sizes; // per unit, in order
    for (const auto &g : groups) {
        ASSERT_FALSE(g.empty());
        EXPECT_LE(g.size(), kGroupMax);
        const std::string &u = all()[g[0]].unit;
        for (std::size_t i : g) {
            EXPECT_EQ(all()[i].unit, u);
        }
        // consecutive cases of the unit
        for (std::size_t k = 1; k < g.size(); ++k) {
            EXPECT_EQ(g[k], g[k - 1] + 1);
        }
        sizes[u].push_back(g.size());
    }
    for (const auto &[u, s] : sizes) {
        EXPECT_TRUE(std::is_sorted(s.rbegin(), s.rend())) << u; // the larger first
        EXPECT_LE(s.front() - s.back(), 1u) << u;
    }
    EXPECT_EQ(sizes["bw.copy"], (std::vector<std::size_t>{21, 20, 20}));
    EXPECT_EQ(sizes["chase"], (std::vector<std::size_t>{15, 14}));
    EXPECT_EQ(sizes["machine"], (std::vector<std::size_t>{7}));
}

TEST(MicroGrid, EveryHeaderIsTrainOrUnlisted)
{
    for (const case_spec &c : all()) {
        if (!c.is_plan()) {
            EXPECT_TRUE(c.suite == "clock" || c.suite == "fp" || c.suite == "ls" ||
                        c.suite == "chase")
                << c.id;
            continue;
        }
        const split s = table().of(c.n);
        EXPECT_TRUE(s == split::train || s == split::unlisted) << c.id << " n " << c.n;
        EXPECT_TRUE(table().dev_may_time(c.n)) << c.id;
        EXPECT_NE(c.n, 8u) << c.id;
        if (c.kind == "generic") {
            EXPECT_TRUE(header_ok(table(), c.radix)) << c.id;
        }
        if (c.radix == 8) {
            EXPECT_GE(c.n, 1024u) << c.id;
        }
    }
    for (unsigned g : kGenericRadices) {
        EXPECT_TRUE(header_ok(table(), g)) << g;
    }
}

TEST(MicroGrid, TheSizesThePageNames)
{
    const std::vector<std::uint64_t> g2 = geometric(table(), 2), g4 = geometric(table(), 4);
    ASSERT_EQ(g2.size(), 31u);
    ASSERT_EQ(g4.size(), 61u);
    EXPECT_EQ(g2.front(), 64u);
    EXPECT_EQ(g2.back(), 2097152u);
    for (std::uint64_t moved : {129u, 513u, 2049u, 4098u, 8193u, 32769u, 131073u, 262145u}) {
        EXPECT_NE(std::find(g2.begin(), g2.end(), moved), g2.end()) << moved;
        EXPECT_NE(std::find(g4.begin(), g4.end(), moved), g4.end()) << moved;
    }
    for (std::uint64_t test : {128u, 512u, 2048u, 4096u, 8192u, 32768u, 131072u, 262144u}) {
        EXPECT_EQ(std::find(g2.begin(), g2.end(), test), g2.end()) << test;
    }
    EXPECT_EQ(strides().size(), 38u);
    EXPECT_EQ(strides().back(), 24576u);
    EXPECT_EQ(chase_sizes().size(), 29u);
    EXPECT_EQ(chase_sizes().front(), 32u);
    EXPECT_EQ(chase_sizes().back(), 524288u);
    EXPECT_EQ(find("stride.read.L1.s192").n, 1344u);
    EXPECT_EQ(find("stride.read.L1.s257").n, 1285u);
    EXPECT_EQ(find("stride.write.L1.s384").n, 1536u);
    EXPECT_EQ(find("codelet.r16.notw.vec.L1.B64").n, 1024u);
    EXPECT_EQ(find("chain.e48.k256").n, 12288u);
}

TEST(MicroGrid, HeaderRuleSkipsTestAndStress)
{
    const length_table t = length_table::parse("n\tclass\tsplit\toctave\n"
                                               "64\tpow2\ttrain\t6\n"
                                               "65\tsmooth\ttestA\t6\n"
                                               "66\tsmooth\tstress\t6\n"
                                               "68\tsmooth\ttestB\t6\n");
    ASSERT_TRUE(t.ok());
    EXPECT_TRUE(header_ok(t, 64));
    EXPECT_FALSE(header_ok(t, 65));
    EXPECT_FALSE(header_ok(t, 66));
    EXPECT_TRUE(header_ok(t, 67)); // unlisted
    EXPECT_EQ(first_ok(t, 65), 67u);
    EXPECT_EQ(first_ok(t, 68), 69u);
    EXPECT_FALSE(header_ok(length_table::parse("garbage"), 64));
    EXPECT_TRUE(grid(length_table::parse("garbage")).empty());
}

TEST(MicroGrid, SmokeIsTheFirstCaseOfEachUnit)
{
    const std::vector<case_spec> s = smoke_grid(table());
    ASSERT_EQ(s.size(), 25u);
    const auto groups = groups_of(s);
    ASSERT_EQ(groups.size(), 2u);
    EXPECT_EQ(groups[0].size(), 13u);
    EXPECT_EQ(groups[1].size(), 12u);
    EXPECT_EQ(s[0].id, "clock.add");
    EXPECT_EQ(s[1].id, "chase.L32");
    EXPECT_EQ(s[2].id, "bw.copy.n64");
    EXPECT_EQ(s.back().id, "chain.e3.k1");
}

// The whole grid as --list prints it. A change to any case changes this hash, so it cannot change
// without this test changing in the same commit.
TEST(MicroGrid, ListIsPinned)
{
    std::string text;
    for (const std::string &l : list_lines(table())) {
        text += l + "\n";
    }
    EXPECT_EQ(list_lines(table()).size(), 760u);
    EXPECT_EQ(fcp::test::sha256_hex(text),
              "92dba60e87429d060778a675807ed08b9cca860b19b6d0e740ed03510887df46");
}

// ---- The plans ----------------------------------------------------------------------------------

struct loaded {
    void *arena = nullptr;
    const fcp_plan *plan = nullptr;
    ~loaded()
    {
        std::free(arena);
    }
};

fcp_status load(const std::vector<std::uint8_t> &blob, loaded &l)
{
    const std::uint64_t size = fcp_arena_size(blob.size());
    l.arena = std::aligned_alloc(FCP_ARENA_ALIGN, static_cast<std::size_t>(size));
    return fcp_load(blob.size(), blob.data(), size, l.arena, &l.plan);
}

TEST(MicroPlans, EveryPlanLoadsWithItsN)
{
    for (const case_spec &c : all()) {
        if (!c.is_plan()) {
            EXPECT_THROW(plan_of(c), std::logic_error);
            continue;
        }
        const format::plan p = plan_of(c);
        ASSERT_EQ(p.n, c.n) << c.id;
        const std::vector<std::uint8_t> blob = format::serialize(p);
        std::uint64_t n = 0;
        for (std::size_t i = 0; i < 4; ++i) {
            n |= std::uint64_t{blob.at(16 + i)} << (8 * i);
        }
        EXPECT_EQ(n, c.n) << c.id;
        EXPECT_EQ(p.ops.size(), c.suite == "chain" ? c.count : 1u) << c.id;
        loaded l;
        ASSERT_EQ(load(blob, l), FCP_OK) << c.id;
        EXPECT_EQ(p.buffers.size(), 2u) << c.id; // IN and OUT, no scratch
    }
}

using cvec = std::vector<std::complex<double>>;

cvec input(std::uint64_t n)
{
    ref::SplitMix64 rng(0x4D4943524F494E50ULL ^ n);
    cvec x(n);
    for (auto &v : x) {
        const double re = ref::uniform_pm1(rng.next());
        v = {re, ref::uniform_pm1(rng.next())};
    }
    return x;
}

cvec execute(const format::plan &p, const cvec &x)
{
    loaded l;
    if (load(format::serialize(p), l) != FCP_OK) {
        ADD_FAILURE() << "load";
        return {};
    }
    const std::size_t n = x.size();
    std::vector<double> ir(n), ii(n), orr(n, NAN), oi(n, NAN);
    for (std::size_t k = 0; k < n; ++k) {
        ir[k] = x[k].real();
        ii[k] = x[k].imag();
    }
    // GENERIC and INDEXED DFTs run through the stage blocks, which live in the work area.
    const std::uint64_t w = fcp_plan_work_elems(l.plan);
    std::vector<double> wr(w + 1), wi(w + 1);
    EXPECT_EQ(fcp_execute(l.plan, n, ir.data(), ii.data(), orr.data(), oi.data(), w, wr.data(),
                          wi.data()),
              FCP_OK);
    cvec y(n);
    for (std::size_t k = 0; k < n; ++k) {
        y[k] = {orr[k], oi[k]};
    }
    return y;
}

std::complex<double> root(std::uint64_t r, std::uint64_t k)
{
    const double a = -2.0 * std::numbers::pi * static_cast<double>(k % r) / static_cast<double>(r);
    return {std::cos(a), std::sin(a)};
}

std::complex<double> entry(const format::plan &p, const format::op &o, std::uint64_t q)
{
    const format::table &t = p.tables.at(o.aux.target);
    return {t.re.at(q), t.im.at(q)};
}

// What the page says the plan computes, from the input alone (and the plan's own twiddle values).
cvec expected(const case_spec &c, const format::plan &p, const cvec &x)
{
    const std::uint64_t n = c.n;
    cvec y(n);
    const std::string &s = c.suite;
    if (s == "bw.copy" || s == "chain") {
        return x;
    }
    if (s == "bw.zero") {
        return cvec(n);
    }
    if (s == "bw.cmul") {
        for (std::uint64_t k = 0; k < n; ++k) {
            y[k] = x[k] * entry(p, p.ops[0], k);
        }
        return y;
    }
    if (s == "bw.addb") {
        for (std::uint64_t k = 0; k < n; ++k) {
            y[k] = x[k] + x[0];
        }
        return y;
    }
    if (c.layout == "read" || c.layout == "write") {
        const std::uint64_t cc = c.count, st = c.stride;
        for (std::uint64_t i0 = 0; i0 < cc; ++i0) {
            for (std::uint64_t i1 = 0; i1 < st; ++i1) {
                if (c.layout == "read") {
                    y[i0 + i1 * cc] = x[i0 * st + i1];
                } else {
                    y[i0 * st + i1] = x[i0 + i1 * cc];
                }
            }
        }
        return y;
    }
    if (c.layout == "gather" || c.layout == "scatter") {
        const std::vector<std::uint32_t> t = perm_table(n, c.kind == "rand");
        for (std::uint64_t q = 0; q < n; ++q) {
            if (c.layout == "gather") {
                y[q] = x[t[q]];
            } else {
                y[t[q]] = x[q];
            }
        }
        return y;
    }
    // DFT ops: one butterfly per (b, k) or v, as the page lays them out.
    const std::uint64_t r = c.radix;
    const format::op &o = p.ops[0];
    const bool twin = c.kind == "twin", twout = c.kind == "twout";
    std::vector<std::uint32_t> perm;
    if (c.layout == "staged") {
        perm = perm_table(n, c.kind == "rand");
    }
    auto butterfly = [&](auto src_at, auto dst_at, auto tw_at) {
        cvec xs(r);
        for (std::uint64_t m = 0; m < r; ++m) {
            xs[m] = x[src_at(m)] * (twin ? tw_at(m) : 1.0);
        }
        for (std::uint64_t j = 0; j < r; ++j) {
            std::complex<double> acc = 0;
            for (std::uint64_t m = 0; m < r; ++m) {
                acc += xs[m] * root(r, j * m);
            }
            y[dst_at(j)] = acc * (twout ? tw_at(j) : 1.0);
        }
    };
    if (c.layout == "vec" || c.layout == "staged") {
        const std::uint64_t blk = c.block, run = r * blk;
        for (std::uint64_t k = 0; k < c.count; ++k) {
            for (std::uint64_t b = 0; b < blk; ++b) {
                const std::uint64_t base = k * run + b;
                butterfly(
                    [&](std::uint64_t m) {
                        const std::uint64_t q = base + m * blk;
                        return perm.empty() ? q : perm[q];
                    },
                    [&](std::uint64_t j) { return base + j * blk; },
                    [&](std::uint64_t j) { return entry(p, o, b + j * blk); });
            }
        }
    } else {
        const std::uint64_t v_count = c.count;
        for (std::uint64_t v = 0; v < v_count; ++v) {
            butterfly([&](std::uint64_t m) { return v + m * v_count; },
                      [&](std::uint64_t j) { return v * r + j; },
                      [&](std::uint64_t j) { return entry(p, o, v + j * v_count); });
        }
    }
    return y;
}

TEST(MicroPlans, SmallPlansComputeWhatThePageSays)
{
    int checked = 0;
    std::set<std::string> layouts;
    for (const case_spec &c : all()) {
        if (!c.is_plan() || c.n > 4096) {
            continue;
        }
        const format::plan p = plan_of(c);
        const cvec x = input(c.n);
        const cvec y = execute(p, x);
        const cvec want = expected(c, p, x);
        ASSERT_EQ(y.size(), want.size()) << c.id;
        double worst = 0;
        for (std::size_t k = 0; k < y.size(); ++k) {
            worst = std::max(worst, std::abs(y[k] - want[k]) / (1.0 + std::abs(want[k])));
        }
        EXPECT_LT(worst, 1e-12) << c.id;
        ++checked;
        layouts.insert(c.suite.substr(0, c.suite.find('.')) + ":" + c.layout + ":" + c.kind);
    }
    EXPECT_GT(checked, 250);
    for (const char *must :
         {"codelet:vec:notw", "codelet:vec:twin", "codelet:vec:twout", "codelet:gen:notw",
          "codelet:gen:twin", "codelet:gen:twout", "codelet:staged:rand", "codelet:vec:generic",
          "codelet:gen:generic", "stride:read:-", "stride:write:-", "gather:gather:rand",
          "scatter:scatter:rand", "bw:-:-", "chain:chain:-"}) {
        EXPECT_EQ(layouts.count(must), 1u) << must;
    }
}

// ---- The machine loops --------------------------------------------------------------------------

TEST(MicroLoops, ChaseIsOneCycleThroughEveryNode)
{
    for (std::uint64_t nodes : {32u, 45u, 1024u, 4096u}) {
        const std::vector<std::uint32_t> next = chase_cycle(nodes);
        ASSERT_EQ(next.size(), nodes);
        std::vector<bool> seen(nodes, false);
        std::uint32_t at = 0;
        for (std::uint64_t step = 0; step < nodes; ++step) {
            ASSERT_FALSE(seen[at]) << nodes << " step " << step;
            seen[at] = true;
            at = next[at];
        }
        EXPECT_EQ(at, 0u) << nodes;
        EXPECT_EQ(chase_cycle(nodes), next); // fixed by the grid, not by a session
    }
}

TEST(MicroLoops, PermTablesArePermutations)
{
    const std::vector<std::uint32_t> id = perm_table(513, false);
    const std::vector<std::uint32_t> rnd = perm_table(513, true);
    std::vector<std::uint32_t> sorted = rnd;
    std::sort(sorted.begin(), sorted.end());
    EXPECT_EQ(sorted, id);
    EXPECT_NE(rnd, id);
    EXPECT_EQ(perm_table(513, true), rnd);
    EXPECT_NE(perm_table(1024, true), perm_table(1024, false));
}

TEST(MicroLoops, EveryLoopRunsOnce)
{
    for (const case_spec &c : all()) {
        if (c.is_plan()) {
            EXPECT_THROW(loop_factory(c), std::logic_error);
            continue;
        }
        if (c.suite == "chase" && c.count > 4096) {
            continue;
        }
        ref::SplitMix64 rng(7);
        const factory f = loop_factory(c);
        instance inst = f(rng);
        ASSERT_NE(inst.run, nullptr) << c.id;
        inst.run(inst.ctx);
        inst.run(inst.ctx);
        if (c.suite == "ls" || c.suite == "chase") {
            EXPECT_NE(inst.layout.find("+s"), std::string::npos) << c.id;
        }
        inst.release();
    }
}

// ---- Rows ---------------------------------------------------------------------------------------

ledger_row row_of(int round, int round_try, const std::string &id, bool accepted,
                  std::uint64_t cycles)
{
    ledger_row r;
    r.round = round;
    r.round_try = round_try;
    r.id = id;
    r.accepted = accepted;
    r.b.m = 2;
    r.b.cycles = cycles;
    r.b.instructions = 3 * cycles;
    return r;
}

TEST(MicroRows, UnitCostsUseKeptAcceptedBatchesOnly)
{
    std::vector<ledger_row> rows{
        row_of(kProbeRound, 0, "x", false, 999), // a probe: never data
        row_of(0, 0, "x", true, 400),            // round 0, try 0: flagged below
        row_of(0, 0, kRoundId, false, 0),
        row_of(0, 1, "x", false, 999), // not accepted
        row_of(0, 1, "x", true, 200),  // kept
        row_of(1, 0, "x", true, 240),  // kept
        row_of(1, 0, "y", true, 777),  // another case
    };
    const per_unit pu = unit_costs(rows, "x", 10.0);
    EXPECT_DOUBLE_EQ(pu.cycles, 11.0); // median of 200/2/10 and 240/2/10
    EXPECT_DOUBLE_EQ(pu.instructions, 33.0);
    EXPECT_TRUE(std::isnan(unit_costs(rows, "z", 1.0).cycles));
}

TEST(MicroRows, LedgerPrintsTheProbeAndTheGroup)
{
    ledger_rec rec;
    rec.group = 7;
    rec.r = row_of(kProbeRound, 0, "bw.copy.n64", false, 10);
    rec.r.n = 64;
    rec.t_us = 1.5;
    const std::string line = rec.format();
    EXPECT_EQ(line.rfind("7\t64\tprobe\t0\tbw.copy.n64\t", 0), 0u) << line;
    EXPECT_EQ(ledger_rec::header().rfind("group\tn\tround\t", 0), 0u);
}

TEST(MicroRows, CaseRowsAndSummary)
{
    std::vector<case_spec> cases{find("clock.add"), find("bw.copy.n64"), find("bw.copy.n76")};
    cell present;
    present.m = 4;
    present.T = 650.0;
    cell gone;
    gone.missing = true;
    std::vector<case_row> rows{measured_row(cases[0], present, {}),
                               measured_row(cases[1], gone, {})};
    EXPECT_DOUBLE_EQ(rows[0].T_unit, 650.0 / 65536);
    EXPECT_NE(rows[0].format().find("\ttimed"), std::string::npos);
    EXPECT_NE(rows[1].format().find("\tmissing"), std::string::npos);
    // 2 of 3 missing (one never ran): more than 25%.
    EXPECT_TRUE(incomplete(rows, cases.size()));
    const std::vector<std::string> s = summary_lines(cases, rows, 1, 40);
    EXPECT_EQ(s[0], "clock\t1\t0");
    EXPECT_EQ(s[1], "bw.copy\t2\t2");
    EXPECT_EQ(s[2], "# still_flagged_after_reruns\t1\tlogical_batches\t40\tshare\t0.025000");
    EXPECT_EQ(s[3], "# incomplete\t1");
    EXPECT_EQ(case_row::header().rfind(case_spec::header(), 0), 0u);
}

TEST(MicroArgs, NoOptionNamesALengthOrACase)
{
    options o;
    EXPECT_EQ(parse_args({"--list"}, o), command::list);
    EXPECT_EQ(parse_args({"--list", "--smoke"}, o), command::usage);
    options r;
    EXPECT_EQ(parse_args({"--out", "d", "--run", "2", "--max-load15", "1.5"}, r), command::run);
    EXPECT_EQ(r.run, 2);
    EXPECT_EQ(seed_of(r), kDefaultSeed + 1);
    options s;
    EXPECT_EQ(parse_args({"--smoke", "--out", "d"}, s), command::run);
    EXPECT_EQ(session_of(s).rounds, kSmokeRounds);
    EXPECT_EQ(session_of(r).rounds, kRounds);
    options bad;
    EXPECT_EQ(parse_args({"--smoke", "--out", "d", "--run", "2"}, bad), command::usage);
    EXPECT_EQ(parse_args({"--out", "d", "--run", "0"}, bad), command::usage);
    EXPECT_EQ(parse_args({"--out", "d", "--lengths", "64"}, bad), command::usage);
    EXPECT_EQ(parse_args({"--out", "d", "--case", "bw.copy.n64"}, bad), command::usage);
    EXPECT_EQ(parse_args({}, bad), command::usage);
}

// ---- The driver, on a fake machine -------------------------------------------------------------

std::uint64_t ticks_for(double secs)
{
    return static_cast<std::uint64_t>(std::llround(secs * 1e9 / ticks_to_ns(1)));
}

struct machine;
struct fake_ctx {
    machine *m = nullptr;
    std::string who;
    std::uint64_t call_ticks = 0;
};

struct machine {
    std::vector<std::string> log;
    std::uint64_t t0 = ticks_for(1000.0);
    std::uint64_t t = t0;
    double thread_ns = 0;
    double f_sentinel = 4.415e9;
    bool sentinel_csw = false;
    bool files_exist = false, qos_ok = true, config_fails = false;
    std::string throw_for; // make_factory throws for this case id
    std::vector<check> checks{{"ac_power", true, "AC"},
                              {"bench_lock", true, "/Users/someone/.fcp-bench.lock held"},
                              {"no_fuzz_processes", true, "none"}};
    std::vector<std::unique_ptr<fake_ctx>> ctxs;
    aa::key_values config;
    std::vector<std::string> said;
    int flushes = 0;
    void advance(std::uint64_t ticks)
    {
        t += ticks;
        thread_ns += ticks_to_ns(ticks);
    }
    int events(const std::string &e) const
    {
        return static_cast<int>(std::count(log.begin(), log.end(), e));
    }
    std::string config_value(const std::string &key) const
    {
        for (const auto &[k, v] : config) {
            if (k == key) {
                return v;
            }
        }
        return "";
    }
};

void fake_run(void *ctx)
{
    auto *c = static_cast<fake_ctx *>(ctx);
    c->m->advance(c->call_ticks);
}

factory fake_factory(machine &m, const std::string &who, double call_s)
{
    return [&m, who, call_s](ref::SplitMix64 &rng) {
        rng.below(32);
        m.log.push_back("make " + who);
        m.ctxs.push_back(std::make_unique<fake_ctx>(fake_ctx{&m, who, ticks_for(call_s)}));
        instance inst;
        inst.run = fake_run;
        inst.ctx = m.ctxs.back().get();
        inst.layout = who;
        inst.release = [&m, who] { m.log.push_back("release " + who); };
        return inst;
    };
}

hooks fake_hooks(machine &m)
{
    hooks h;
    h.files_absent = [&m](std::string &why) {
        m.log.push_back("absent");
        why = m.files_exist ? "out/config.tsv exists" : "";
        return !m.files_exist;
    };
    h.preflight = [&m](power_sample *gate) {
        m.log.push_back("preflight");
        if (gate != nullptr) {
            gate->instant_amperage_ma = 0;
            gate->external_connected = 1;
            gate->fully_charged = 1;
        }
        return m.checks;
    };
    h.qos = [&m] {
        m.log.push_back("qos");
        return m.qos_ok;
    };
    h.power = [&m] {
        m.log.push_back("power");
        power_sample p;
        p.instant_amperage_ma = 0;
        p.external_connected = 1;
        p.fully_charged = 1;
        return p;
    };
    h.thermal = [] { return 0.0; };
    h.threads = [] { return 3; };
    h.create_files = [&m](std::string &) {
        m.log.push_back("create");
        return true;
    };
    h.host = [] {
        return host_facts{"Mac16,12", "Apple M4", "26.5", "25F71", "Release", true, "s"};
    };
    h.config = [&m](const aa::key_values &kv) {
        m.log.push_back("config");
        m.config.insert(m.config.end(), kv.begin(), kv.end());
        return !m.config_fails;
    };
    h.flush = [&m](const run_data &) {
        m.log.push_back("flush");
        ++m.flushes;
    };
    h.say = [&m](const std::string &s) { m.said.push_back(s); };
    h.env.time = [&m](const instance &inst, std::uint64_t mm) {
        const auto *c = static_cast<const fake_ctx *>(inst.ctx);
        batch b;
        b.m = mm;
        b.ticks = c->call_ticks * mm;
        b.frequency_hz = c->who == "sentinel" ? m.f_sentinel : 4.415e9;
        b.cycles = b.pcycles = 1000 * mm;
        b.instructions = 2000 * mm;
        b.csw = c->who == "sentinel" && m.sentinel_csw ? 1 : 0;
        m.advance(b.ticks);
        return b;
    };
    h.env.spin = [&m](double secs) { m.advance(ticks_for(secs)); };
    h.env.now = [&m] { return m.t; };
    h.env.cpu = [&m] {
        const double elapsed_ns = ticks_to_ns(m.t - m.t0);
        cpu_ticks c;
        c.ncpu = 10;
        c.total = static_cast<std::uint64_t>(10 * elapsed_ns / 1e7);
        c.busy = static_cast<std::uint64_t>((m.thread_ns + 0.1 * elapsed_ns) / 1e7);
        c.thread_ns = static_cast<std::uint64_t>(m.thread_ns);
        c.ok = true;
        return c;
    };
    h.to_ns = [](std::uint64_t x) { return ticks_to_ns(x); };
    h.sentinel = [&m] { return fake_factory(m, "sentinel", 1744e-9); };
    h.group_begin = [&m](int g) { m.log.push_back("begin " + std::to_string(g)); };
    h.group_end = [&m](int g) { m.log.push_back("end " + std::to_string(g)); };
    h.make_factory = [&m](const case_spec &c) {
        if (c.id == m.throw_for) {
            throw std::runtime_error("cannot write " + c.id + ".blob");
        }
        return fake_factory(m, c.id, 2e-6 + 1e-9 * static_cast<double>(c.units));
    };
    return h;
}

// Four small cases in two groups.
std::vector<case_spec> few()
{
    std::vector<case_spec> v{find("clock.add"), find("bw.copy.n64"), find("chain.e3.k4"),
                             find("codelet.r4.notw.vec.L1.B16")};
    v[0].group = v[1].group = 0;
    v[2].group = v[3].group = 1;
    return v;
}

options full_run()
{
    options o;
    o.out = "out";
    o.release_native = true;
    return o;
}

int drive(machine &m, const options &o, run_data &d, const std::vector<case_spec> &cases = few())
{
    return run_micro(table(), o, cases, "/Users/someone", m.t0, fake_hooks(m), d);
}

TEST(MicroSession, RefusesBeforeAnyHook)
{
    auto refused = [](options o, std::vector<case_spec> cases = few()) {
        machine m;
        run_data d;
        const int exit = drive(m, o, d, cases);
        EXPECT_TRUE(m.log.empty());
        return exit;
    };
    options o = full_run();
    o.release_native = false;
    EXPECT_EQ(refused(o), 2);
    o = full_run();
    o.run = 10;
    EXPECT_EQ(refused(o), 2);
    o = full_run();
    o.out = "results/prereg/stage-a-1";
    EXPECT_EQ(refused(o), 2);
    o = full_run();
    o.smoke = true;
    o.out = "results/dev/x";
    EXPECT_EQ(refused(o), 2);
    std::vector<case_spec> bad = few();
    bad[1].n = 128; // a test-A length
    EXPECT_EQ(refused(full_run(), bad), 2);
    bad = few();
    bad[1].group = -1;
    EXPECT_EQ(refused(full_run(), bad), 2);
    bad = few();
    bad[2].id = bad[1].id;
    EXPECT_EQ(refused(full_run(), bad), 2);
    EXPECT_EQ(refused(full_run(), {}), 2);
}

TEST(MicroSession, StopsAtTheGates)
{
    {
        machine m;
        m.files_exist = true;
        run_data d;
        EXPECT_EQ(drive(m, full_run(), d), 8);
        EXPECT_EQ(m.events("preflight"), 0);
    }
    {
        machine m;
        m.checks[0].ok = false;
        run_data d;
        EXPECT_EQ(drive(m, full_run(), d), 6);
        EXPECT_EQ(m.events("create"), 0);
    }
    {
        machine m;
        m.qos_ok = false;
        run_data d;
        EXPECT_EQ(drive(m, full_run(), d), 6);
        EXPECT_EQ(m.events("create"), 0);
    }
    {
        machine m;
        m.config_fails = true;
        run_data d;
        EXPECT_EQ(drive(m, full_run(), d), 3);
        EXPECT_EQ(m.events("make sentinel"), 0);
    }
    {
        machine m;
        m.sentinel_csw = true;
        run_data d;
        EXPECT_EQ(drive(m, full_run(), d), 1);
        EXPECT_TRUE(d.cases.empty());
        EXPECT_EQ(d.summary.front().text, "# no group was timed: exit 1");
    }
    {
        machine m;
        m.f_sentinel = 4.2e9;
        run_data d;
        EXPECT_EQ(drive(m, full_run(), d), 5);
        EXPECT_TRUE(d.cases.empty());
    }
    {
        machine m; // smoke runs on past the guard
        m.f_sentinel = 4.2e9;
        options o = full_run();
        o.smoke = true;
        o.release_native = false;
        run_data d;
        EXPECT_EQ(drive(m, o, d), 0);
        EXPECT_EQ(d.cases.size(), 4u);
    }
}

TEST(MicroSession, RunsEveryGroupAsThePageSays)
{
    machine m;
    run_data d;
    ASSERT_EQ(drive(m, full_run(), d), 0);
    EXPECT_EQ(m.config_value("tool"), "fcp_micro");
    EXPECT_EQ(m.config_value("rounds"), "11");
    EXPECT_EQ(m.config_value("cases"), "4");
    EXPECT_EQ(m.config_value("groups"), "2");
    EXPECT_EQ(m.config_value("seed"), "0x4643505354474131");
    ASSERT_EQ(d.order.size(), 2u);
    EXPECT_NE(d.order[0], d.order[1]);
    EXPECT_EQ(m.events("begin 0"), 1);
    EXPECT_EQ(m.events("end 1"), 1);
    ASSERT_EQ(d.cases.size(), 4u);
    for (const case_row &r : d.cases) {
        EXPECT_TRUE(r.timed && !r.missing) << r.spec.id;
        EXPECT_GT(r.m, 0u);
        EXPECT_NEAR(r.cyc_unit, 1000.0 / static_cast<double>(r.spec.units), 1e-9) << r.spec.id;
    }
    // The ledger: probes labelled, n the case's, the sentinel's 1024, 11 rounds per group.
    int probes = 0, sentinels = 0;
    std::map<std::string, int> accepted;
    for (const ledger_rec &rec : d.ledger) {
        if (rec.r.round == kProbeRound) {
            ++probes;
            EXPECT_NE(rec.format().find("\tprobe\t"), std::string::npos);
        }
        if (rec.r.id == "sentinel") {
            ++sentinels;
            EXPECT_EQ(rec.r.n, aa::kSentinelN);
        } else if (rec.r.id == "bw.copy.n64") {
            EXPECT_EQ(rec.r.n, 64u);
        } else if (rec.r.id == "clock.add") {
            EXPECT_EQ(rec.r.n, 0u);
        }
        if (rec.r.round >= 0 && rec.r.accepted) {
            ++accepted[rec.r.id];
        }
    }
    EXPECT_GT(probes, 4);
    EXPECT_EQ(sentinels, 2 * kRounds);
    for (const case_spec &c : few()) {
        EXPECT_EQ(accepted[c.id], kRounds) << c.id;
    }
    EXPECT_EQ(d.summary.back().text, "# Stage A has no pass or fail");
    EXPECT_NE(std::find_if(d.summary.begin(), d.summary.end(),
                           [](const text_row &r) { return r.text == "# incomplete\t0"; }),
              d.summary.end());
    EXPECT_GE(m.flushes, 4); // after the preflight, after each group, at the end
    // Same seed, same order and the same ledger.
    machine m2;
    run_data d2;
    ASSERT_EQ(drive(m2, full_run(), d2), 0);
    EXPECT_EQ(d2.order, d.order);
    ASSERT_EQ(d2.ledger.size(), d.ledger.size());
}

TEST(MicroSession, ABlobThatCannotBeWrittenStopsTheRun)
{
    machine m;
    m.throw_for = "chain.e3.k4";
    run_data d;
    EXPECT_EQ(drive(m, full_run(), d), 3);
    // The group of the other two ran if it came first; the stopped group has no rows.
    for (const case_row &r : d.cases) {
        EXPECT_EQ(r.spec.group, 0);
    }
    EXPECT_EQ(d.summary.front().text, "# stopped before every group ran: exit 3");
    EXPECT_GE(m.events("end 1"), 1);
}

} // namespace
