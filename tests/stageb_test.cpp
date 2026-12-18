// fcp_stageb (bench/stageb.hpp): the plan list, its checks, the rows and the driver. Nothing here
// times anything: the plans are lowered, never run, and the driver runs on a fake clock. Every
// length a plan has is a train length of the builtin table, or an unlisted one for a refusal.
#include "stageb.hpp"

#include "audit.hpp"
#include "plan_space.hpp"
#include "random_plans.hpp"
#include "rng.hpp"

#include "fcp/planner/b1prime.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/tree.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::bench;
using namespace fcp::bench::stageb;

const length_table &table()
{
    return length_table::builtin();
}

// The first `count` train lengths from lo up.
std::vector<std::uint64_t> train_from(std::uint64_t lo, std::size_t count)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t n = lo; out.size() < count && n <= (std::uint64_t{1} << 20); ++n) {
        if (table().of(n) == split::train) {
            out.push_back(n);
        }
    }
    return out;
}

std::uint64_t first_unlisted(std::uint64_t lo)
{
    std::uint64_t n = lo;
    while (table().of(n) != split::unlisted) {
        ++n;
    }
    return n;
}

// Up to `count` lowerable plans of n from the plan space, by rank, as list lines.
std::vector<std::string> lines_of(std::uint64_t n, std::size_t count)
{
    EXPECT_EQ(table().of(n), split::train) << n;
    planner::space::plan_space s;
    const planner::space::natural total = s.count(n, false);
    std::vector<std::string> out;
    for (std::uint64_t r = 0; out.size() < count && planner::space::natural(r) < total; ++r) {
        const planner::tree t = s.at(n, false, planner::space::natural(r));
        if (planner::lowerable(t, false)) {
            out.push_back(std::to_string(n) + "\tp" + std::to_string(r) + "_n" + std::to_string(n) +
                          "\t" + planner::to_text(t));
        }
    }
    return out;
}

std::vector<plan_spec> parse(const std::vector<std::string> &lines)
{
    std::string text = "# a plan list\nn\tid\ttree\n";
    for (const std::string &l : lines) {
        text += l + "\n";
    }
    std::istringstream in(text);
    return read_plans(in);
}

// Two plans of each of two small train lengths.
std::vector<plan_spec> few()
{
    const std::vector<std::uint64_t> ns = train_from(10, 2);
    std::vector<std::string> lines;
    for (const std::uint64_t n : ns) {
        for (const std::string &l : lines_of(n, 2)) {
            lines.push_back(l);
        }
    }
    return parse(lines);
}

// ---- The plan list ------------------------------------------------------------------------------

TEST(StageBList, ReadsLinesAndSetsGroupsByLength)
{
    const std::vector<std::uint64_t> ns = train_from(10, 2);
    ASSERT_EQ(ns.size(), 2u);
    const std::string a = planner::to_text(planner::b1prime_tree(ns[0]).chosen);
    const std::string b = planner::to_text(planner::b1prime_tree(ns[1]).chosen);
    std::istringstream in("# made up\n\nn\tid\ttree\n" + std::to_string(ns[1]) + "\tx_1\t" + b +
                          "\n# between\n" + std::to_string(ns[0]) + "\ty.2-z\t" + a + "\n");
    const std::vector<plan_spec> v = read_plans(in);
    ASSERT_EQ(v.size(), 2u);
    EXPECT_EQ(v[0].n, ns[1]);
    EXPECT_EQ(v[0].id, "x_1");
    EXPECT_EQ(v[0].tree, b);
    EXPECT_EQ(v[0].group, 1); // groups go by ascending n, not by list order
    EXPECT_EQ(v[1].group, 0);
    EXPECT_EQ(groups_of(v), (std::vector<std::vector<std::size_t>>{{1}, {0}}));
    EXPECT_EQ(check_plans(table(), v), "");
}

TEST(StageBList, RefusesMalformedLines)
{
    auto refused = [](const std::string &text) {
        std::istringstream in(text);
        EXPECT_THROW(read_plans(in), std::invalid_argument) << text;
    };
    refused("");
    refused("n\ttree\n");
    refused("n\tid\ttree\n12\tx\n");
    refused("n\tid\ttree\n12\tx\tcodelet 12\textra\n");
    refused("n\tid\ttree\n1234567890\tx\tdirect 2\n");
    refused("n\tid\ttree\n-12\tx\tdirect 2\n");
    refused("n\tid\ttree\n12\t\tdirect 2\n");
    refused("n\tid\ttree\n12\tsentinel\tdirect 2\n");
    refused("n\tid\ttree\n12\tround\tdirect 2\n");
    refused("n\tid\ttree\n12\ta b\tdirect 2\n");
    refused("n\tid\ttree\n12\t" + std::string(41, 'a') + "\tdirect 2\n");
    refused("n\tid\ttree\n12\tx\t\n");
}

TEST(StageBList, ChecksEveryPlanBeforeAnything)
{
    EXPECT_EQ(check_plans(table(), few()), "");
    EXPECT_NE(check_plans(table(), {}), "");

    const std::vector<std::uint64_t> ns = train_from(10, 2);
    const std::vector<std::string> good = lines_of(ns[0], 2);
    ASSERT_EQ(good.size(), 2u);
    const std::string tree0 = good[0].substr(good[0].rfind('\t') + 1);

    // Not a train length: an unlisted one, which the planner plans but Stage B does not time.
    const std::uint64_t u = first_unlisted(ns[0]);
    const std::string unl = planner::to_text(planner::b1prime_tree(u).chosen);
    EXPECT_NE(check_plans(table(), parse({std::to_string(u) + "\tq\t" + unl})).find("not a train"),
              std::string::npos);
    // An id twice at one n.
    const std::string id0 = parse({good[0]})[0].id;
    const std::string tree1 = good[1].substr(good[1].rfind('\t') + 1);
    EXPECT_NE(
        check_plans(table(), parse({good[0], std::to_string(ns[0]) + "\t" + id0 + "\t" + tree1}))
            .find("twice"),
        std::string::npos);
    // The same plan under two ids.
    EXPECT_NE(check_plans(table(), parse({good[0], std::to_string(ns[0]) + "\tcopy\t" + tree0}))
                  .find("same plan bytes"),
              std::string::npos);
    // A tree of another length.
    EXPECT_NE(
        check_plans(table(), parse({std::to_string(ns[1]) + "\tw\t" + tree0})).find("has length"),
        std::string::npos);
    // Text that is no tree.
    EXPECT_NE(check_plans(table(), parse({std::to_string(ns[0]) + "\tw\tnot a tree"})), "");
    // More than kGroupMax plans of one length.
    const std::vector<std::uint64_t> big = train_from(200, 1);
    const std::vector<std::string> many = lines_of(big[0], kGroupMax + 1);
    ASSERT_EQ(many.size(), kGroupMax + 1);
    EXPECT_NE(check_plans(table(), parse(many)).find("more than 64"), std::string::npos);
    EXPECT_EQ(check_plans(table(), parse({many.begin(), many.end() - 1})), "");
}

// Plans are compared by hash, and in full on a match (planner::sample::plan_set): a copy among the
// most plans a length holds is found and named with the first, and large plans are compared too.
TEST(StageBList, FindsAPlanTwiceAmongManyAndNamesTheFirst)
{
    const std::uint64_t n = train_from(200, 1)[0];
    std::vector<std::string> lines = lines_of(n, kGroupMax);
    ASSERT_EQ(lines.size(), kGroupMax);
    EXPECT_EQ(check_plans(table(), parse(lines)), "");
    const std::string id39 = parse({lines[39]})[0].id;
    const std::string tree39 = lines[39].substr(lines[39].rfind('\t') + 1);
    lines.back() = std::to_string(n) + "\tcopy\t" + tree39;
    EXPECT_EQ(check_plans(table(), parse(lines)),
              "n = " + std::to_string(n) + ": copy has the same plan bytes as " + id39);

    // Two of seed 1's random plans at 101833, tens of MB each, then a copy of the first.
    const std::uint64_t big = 101833;
    ASSERT_EQ(table().of(big), split::train);
    planner::space::plan_space s;
    ref::SplitMix64 g(planner::sample::generator_start(1, big));
    const std::vector<planner::sample::random_plan> drawn = planner::sample::random_plans(
        s, big, 1, {}, [&g] { return g.next(); }, planner::sample::draw_rule::by_kind, nullptr, 2);
    ASSERT_EQ(drawn.size(), 2u);
    EXPECT_GT(drawn[0].size, std::size_t{1} << 20);
    std::vector<std::string> two;
    for (const planner::sample::random_plan &p : drawn) {
        two.push_back(std::to_string(big) + "\t" + p.id + "\t" + planner::to_text(p.t));
    }
    EXPECT_EQ(check_plans(table(), parse(two)), "");
    two.push_back(std::to_string(big) + "\tcopy\t" + planner::to_text(drawn[0].t));
    EXPECT_EQ(check_plans(table(), parse(two)),
              "n = 101833: copy has the same plan bytes as " + drawn[0].id);
}

TEST(StageBList, ATreeWithoutAPlanIsRefused)
{
    // 179's audit sample holds trees over a cap of format v1 (docs/planners/audit.md).
    const std::uint64_t n = 179;
    ASSERT_EQ(table().of(n), split::train);
    planner::space::plan_space s;
    ref::SplitMix64 g(planner::audit::kAuditSeed);
    int refused = 0;
    for (const planner::audit::audit_plan &p :
         planner::audit::audit_sample(s, n, false, [&g] { return g.next(); })) {
        if (planner::lowerable(p.t, false)) {
            continue;
        }
        const std::string why =
            check_plans(table(), parse({std::to_string(n) + "\tx\t" + planner::to_text(p.t)}));
        EXPECT_NE(why.find("n = 179, x: "), std::string::npos) << why;
        ++refused;
    }
    EXPECT_GT(refused, 0);
}

TEST(StageBList, VdspEntryPointsAreLinesOfTheirOwn)
{
    // The entry-point rule's timing (docs/vdsp.md): vDSP's two entry points beside a plan of the
    // same train length, which vDSP takes through both. 192 = 3 * 2^6 it takes through the DFT
    // routine only.
    const std::uint64_t n = 1024, odd = 192;
    ASSERT_EQ(table().of(n), split::train);
    ASSERT_EQ(table().of(odd), split::train);
    const std::vector<std::string> plan = lines_of(n, 1);
    ASSERT_EQ(plan.size(), 1u);
    const std::string N = std::to_string(n), O = std::to_string(odd);
    const std::vector<plan_spec> list =
        parse({plan[0], N + "\tdft\tvdsp:dft", N + "\tfft\tvdsp:fft", O + "\tdft\tvdsp:dft"});
    EXPECT_EQ(check_plans(table(), list), "");
    EXPECT_FALSE(is_vdsp(list[0]));
    EXPECT_TRUE(is_vdsp(list[1]));
    EXPECT_EQ(vdsp_entry_of(list[1]), vdsp::entry::dft);
    EXPECT_EQ(vdsp_entry_of(list[2]), vdsp::entry::fft);
    EXPECT_THROW(vdsp_entry_of(list[0]), std::invalid_argument);
    EXPECT_THROW(plan_of(list[1]), std::invalid_argument);
    EXPECT_NO_THROW(plan_of(list[0]));

    // An entry point vDSP does not take at that length.
    EXPECT_NE(check_plans(table(), parse({O + "\tfft\tvdsp:fft"})).find("does not take"),
              std::string::npos);
    // A name that is neither entry point.
    EXPECT_NE(check_plans(table(), parse({N + "\tx\tvdsp:fftw"})).find("not vdsp:dft or vdsp:fft"),
              std::string::npos);
    // One entry point twice at one length, under two ids.
    EXPECT_NE(check_plans(table(), parse({N + "\ta\tvdsp:dft", N + "\tb\tvdsp:dft"}))
                  .find("same entry point"),
              std::string::npos);
    // Not a train length: an unlisted power of two, which vDSP would take.
    const std::uint64_t u = std::uint64_t{1} << 21;
    ASSERT_EQ(table().of(u), split::unlisted);
    EXPECT_NE(
        check_plans(table(), parse({std::to_string(u) + "\tdft\tvdsp:dft"})).find("not a train"),
        std::string::npos);
}

TEST(StageBList, TheVdspRuleListIsBothEntryPointsAtEachTrainPowerOfTwo)
{
    // bench/vdsp_rule_plans.tsv, which the entry-point rule's timing runs (docs/vdsp.md section 4).
    std::ifstream in(FCP_VDSP_RULE_PLANS);
    ASSERT_TRUE(in) << FCP_VDSP_RULE_PLANS;
    const std::vector<plan_spec> list = read_plans(in);
    EXPECT_EQ(check_plans(table(), list), "");
    std::set<std::string> got, want;
    for (const plan_spec &p : list) {
        EXPECT_TRUE(is_vdsp(p)) << p.tree;
        EXPECT_EQ(p.tree, "vdsp:" + p.id) << "the id names the entry point";
        got.insert(std::to_string(p.n) + " " + p.tree);
    }
    for (std::uint64_t n = 2; n <= (std::uint64_t{1} << 20); n *= 2) {
        if (table().of(n) == split::train) {
            want.insert(std::to_string(n) + " vdsp:dft");
            want.insert(std::to_string(n) + " vdsp:fft");
        }
    }
    EXPECT_EQ(got, want);
    EXPECT_EQ(list.size(), want.size());
    EXPECT_EQ(want.size(), 16u);
}

TEST(StageBList, SmokeIsTheFirstPlanOfEachLength)
{
    const std::vector<plan_spec> v = few();
    const std::vector<plan_spec> s = smoke_plans(v);
    ASSERT_EQ(s.size(), 2u);
    EXPECT_EQ(s[0].id, v[0].id);
    EXPECT_EQ(s[1].id, v[2].id);
    EXPECT_EQ(check_plans(table(), s), "");
}

// ---- Rows ---------------------------------------------------------------------------------------

TEST(StageBRows, CellRowsAndSummary)
{
    const std::vector<plan_spec> v = few();
    cell c;
    c.id = v[0].id;
    c.m = 64;
    c.T = 123.4567;
    std::vector<ledger_row> rows;
    for (int r = 0; r < 3; ++r) {
        ledger_row row;
        row.n = v[0].n;
        row.round = r;
        row.id = v[0].id;
        row.accepted = true;
        row.b.m = 64;
        row.b.cycles = static_cast<std::uint64_t>(64 * (500 + r));
        row.b.instructions = 64 * 900;
        rows.push_back(row);
    }
    const cell_row timed = measured_row(v[0], c, rows);
    EXPECT_EQ(timed.format(), std::to_string(v[0].n) + "\t" + v[0].id + "\t0\t64\t123.457\t" +
                                  "501.000\t900.000\ttimed\t" + v[0].tree);
    cell gone;
    gone.missing = true;
    const cell_row missing = measured_row(v[1], gone, rows);
    EXPECT_EQ(missing.format(), std::to_string(v[1].n) + "\t" + v[1].id +
                                    "\t0\tNA\tNA\tNA\tNA\tmissing\t" + v[1].tree);
    EXPECT_EQ(cell_row::header(), "n\tid\tgroup\tm\tT_ns\tcycles\tinstructions\tstatus\ttree");

    const std::vector<cell_row> got{timed, missing};
    EXPECT_FALSE(incomplete({timed}, 1));
    EXPECT_FALSE(incomplete({timed, timed, timed, missing}, 4)); // a quarter: not more than 25%
    EXPECT_TRUE(incomplete(got, 2));                             // half missing
    EXPECT_TRUE(incomplete({timed, timed}, 4));                  // two never ran
    const std::vector<std::string> s = summary_lines(v, got, 1, 30);
    ASSERT_EQ(s.size(), 7u);
    EXPECT_EQ(s[0], "[8,2^8)\t2\t4\t3");
    EXPECT_EQ(s[3], "[2^16,2^20]\t0\t0\t0");
    EXPECT_EQ(s[4], "# logical batches still flagged after their re-runs\t1\tof\t30");
    EXPECT_EQ(s[5], "# incomplete\t1");
    EXPECT_EQ(s[6], "# Stage B has no pass or fail");
}

TEST(StageBArgs, TheListAndTheOutputAreRequired)
{
    auto parse_args_of = [](std::vector<std::string> a, options &o) { return parse_args(a, o); };
    options o;
    EXPECT_EQ(parse_args_of({"--plans", "p.tsv", "--out", "d"}, o), command::run);
    EXPECT_EQ(o.plans, "p.tsv");
    EXPECT_EQ(o.out, "d");
    EXPECT_EQ(o.run, 1);
    options r;
    EXPECT_EQ(parse_args_of({"--plans", "p", "--out", "d", "--run", "3", "--max-load15", "0.8"}, r),
              command::run);
    EXPECT_EQ(r.run, 3);
    EXPECT_DOUBLE_EQ(r.max_load15, 0.8);
    EXPECT_EQ(seed_of(r), kDefaultSeed + 2);
    EXPECT_EQ(session_of(r).rounds, kRounds);
    options s;
    EXPECT_EQ(parse_args_of({"--smoke", "--plans", "p", "--out", "d"}, s), command::run);
    EXPECT_TRUE(s.smoke);
    EXPECT_EQ(session_of(s).rounds, kSmokeRounds);
    for (const std::vector<std::string> &bad : std::vector<std::vector<std::string>>{
             {},
             {"--out", "d"},
             {"--plans", "p"},
             {"--plans", "p", "--out"},
             {"--plans", "p", "--out", "d", "--run", "0"},
             {"--plans", "p", "--out", "d", "--run", "10"},
             {"--plans", "p", "--out", "d", "--max-load15", "-1"},
             {"--plans", "p", "--out", "d", "--out", "e"},
             {"--smoke", "--plans", "p", "--out", "d", "--run", "2"},
             {"--plans", "p", "--out", "d", "--lengths", "12"}}) {
        options x;
        EXPECT_EQ(parse_args_of(bad, x), command::usage) << bad.size();
    }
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
    // The rest of the Mac: busy_load cores in the spans [from, until) of busy, else 0.1 core.
    double other_ns = 0;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> busy;
    double busy_load = 2.0;
    int sleeps = 0;
    double oversleep_s = 0; // a sleep lasts this much longer than asked
    double f_sentinel = 4.415e9;
    bool sentinel_csw = false;
    std::string csw_for; // every batch of this plan has a context switch
    bool files_exist = false, qos_ok = true, config_fails = false;
    std::string throw_for; // make_factory throws for this plan id
    int throw_skip = 0;    // after this many calls for it
    std::vector<check> checks{{"ac_power", true, "AC"},
                              {"bench_lock", true, "/Users/someone/.fcp-bench.lock held"},
                              {"no_fuzz_processes", true, "none"}};
    std::vector<std::unique_ptr<fake_ctx>> ctxs;
    aa::key_values config;
    std::vector<std::string> said;
    int flushes = 0;
    // The bench thread runs for the time unless it sleeps.
    void advance(std::uint64_t ticks, bool bench = true)
    {
        const std::uint64_t end = t + ticks;
        other_ns += 0.1 * ticks_to_ns(ticks);
        for (const auto &[from, until] : busy) {
            const std::uint64_t a = std::clamp(from, t, end), b = std::clamp(until, t, end);
            other_ns += (busy_load - 0.1) * ticks_to_ns(b - a);
        }
        t = end;
        if (bench) {
            thread_ns += ticks_to_ns(ticks);
        }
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
        return micro::host_facts{"Mac16,12", "Apple M4", "26.5", "25F71", "Release", true, "s"};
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
        b.csw = (c->who == "sentinel" && m.sentinel_csw) || c->who == m.csw_for ? 1 : 0;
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
        c.busy = static_cast<std::uint64_t>((m.thread_ns + m.other_ns) / 1e7);
        c.thread_ns = static_cast<std::uint64_t>(m.thread_ns);
        c.ok = true;
        return c;
    };
    h.to_ns = [](std::uint64_t x) { return ticks_to_ns(x); };
    h.sentinel = [&m] { return fake_factory(m, "sentinel", 1744e-9); };
    h.group_begin = [&m](int g) { m.log.push_back("begin " + std::to_string(g)); };
    h.group_end = [&m](int g) { m.log.push_back("end " + std::to_string(g)); };
    h.sleep = [&m](double secs) {
        ++m.sleeps;
        m.advance(ticks_for(secs + m.oversleep_s), false);
    };
    h.make_factory = [&m](const plan_spec &p) {
        if (p.id == m.throw_for && m.throw_skip-- <= 0) {
            throw std::runtime_error("cannot write " + p.id + ".blob");
        }
        return fake_factory(m, p.id, 2e-6 + 1e-9 * static_cast<double>(p.n));
    };
    return h;
}

options full_run()
{
    options o;
    o.plans = "plans.tsv";
    o.out = "out";
    o.release_native = true;
    return o;
}

int drive(machine &m, const options &o, run_data &d, const std::vector<plan_spec> &plans = few())
{
    return run_stageb(table(), o, plans, "/Users/someone", m.t0, fake_hooks(m), d);
}

TEST(StageBSession, RefusesBeforeAnyHook)
{
    auto refused = [](options o, const std::vector<plan_spec> &plans = few()) {
        machine m;
        run_data d;
        const int exit = drive(m, o, d, plans);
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
    o.out = "results/prereg/stage-b-1";
    EXPECT_EQ(refused(o), 2);
    o = full_run();
    o.smoke = true;
    o.out = "results/dev/x";
    EXPECT_EQ(refused(o), 2);
    EXPECT_EQ(refused(full_run(), {}), 2);
    std::vector<plan_spec> bad = few();
    bad[1].id = bad[0].id;
    EXPECT_EQ(refused(full_run(), bad), 2);
    bad = few();
    bad[1].group = -1;
    EXPECT_EQ(refused(full_run(), bad), 2);
}

TEST(StageBSession, StopsAtTheGates)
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
        EXPECT_TRUE(d.cells.empty());
        EXPECT_EQ(d.summary.front().text, "# no length was timed: exit 1");
    }
    {
        machine m;
        m.f_sentinel = 4.2e9;
        run_data d;
        EXPECT_EQ(drive(m, full_run(), d), 5);
        EXPECT_TRUE(d.cells.empty());
    }
    {
        machine m; // smoke runs on past the guard
        m.f_sentinel = 4.2e9;
        options o = full_run();
        o.smoke = true;
        o.release_native = false;
        run_data d;
        EXPECT_EQ(drive(m, o, d, smoke_plans(few())), 0);
        EXPECT_EQ(d.cells.size(), 2u);
    }
}

TEST(StageBSession, TimesEveryLengthWhole)
{
    const std::vector<plan_spec> plans = few();
    machine m;
    run_data d;
    ASSERT_EQ(drive(m, full_run(), d, plans), 0);
    EXPECT_EQ(m.config_value("tool"), "fcp_stageb");
    EXPECT_EQ(m.config_value("rounds"), "11");
    EXPECT_EQ(m.config_value("plans"), "4");
    EXPECT_EQ(m.config_value("lengths_timed"), "2");
    EXPECT_EQ(m.config_value("seed"), "0x4643505354474231");
    EXPECT_EQ(m.config_value("placement"), "forward, out of place");
    EXPECT_EQ(m.config_value("plan_list"), "plans.tsv");
    ASSERT_EQ(d.order.size(), 2u);
    EXPECT_NE(d.order[0], d.order[1]);
    EXPECT_EQ(m.events("begin 0"), 1);
    EXPECT_EQ(m.events("end 1"), 1);
    ASSERT_EQ(d.cells.size(), 4u);
    for (const cell_row &r : d.cells) {
        EXPECT_TRUE(r.timed && !r.missing) << r.spec.id;
        EXPECT_GT(r.m, 0u);
        EXPECT_NEAR(r.cycles, 1000.0, 1e-9) << r.spec.id;
        EXPECT_GT(r.T, 0.0);
    }
    // The ledger: probes labelled, n the plan's, the sentinel's 1024, 11 rounds per length.
    int probes = 0, sentinels = 0;
    std::map<std::string, int> accepted;
    std::map<std::string, std::uint64_t> n_of;
    for (const plan_spec &p : plans) {
        n_of[p.id + "@" + std::to_string(p.group)] = p.n;
    }
    for (const micro::ledger_rec &rec : d.ledger) {
        if (rec.r.round == kProbeRound) {
            ++probes;
            EXPECT_NE(rec.format().find("\tprobe\t"), std::string::npos);
        }
        if (rec.r.id == "sentinel") {
            ++sentinels;
            EXPECT_EQ(rec.r.n, aa::kSentinelN);
        } else if (rec.r.id == micro::kRoundId) {
            EXPECT_EQ(rec.r.n, 0u);
        } else {
            EXPECT_EQ(rec.r.n, n_of.at(rec.r.id + "@" + std::to_string(rec.group)));
        }
        if (rec.r.round >= 0 && rec.r.accepted && rec.r.id != "sentinel") {
            ++accepted[rec.r.id + "@" + std::to_string(rec.group)];
        }
    }
    EXPECT_GE(probes, 4);
    EXPECT_EQ(sentinels, 2 * kRounds);
    for (const plan_spec &p : plans) {
        EXPECT_EQ(accepted[p.id + "@" + std::to_string(p.group)], kRounds) << p.id;
    }
    EXPECT_EQ(d.summary.back().text, "# Stage B has no pass or fail");
    EXPECT_GE(m.flushes, 4); // after the preflight, after each length, at the end
    // One try per length, and no wait.
    ASSERT_EQ(d.tries.size(), 2u);
    for (const try_row &tr : d.tries) {
        EXPECT_EQ(tr.attempt, 0);
        EXPECT_FALSE(tr.lost);
        EXPECT_EQ(tr.wait_end, "none");
    }
    EXPECT_EQ(d.tries[0].group, d.order[0]);
    EXPECT_EQ(d.tries[1].pos, 2);
    EXPECT_EQ(m.sleeps, 0);
    EXPECT_EQ(m.config_value("length_tries"), "3");
    EXPECT_EQ(m.config_value("quiet_window_s"), "30");
    EXPECT_EQ(m.config_value("quiet_windows"), "10");
    EXPECT_EQ(m.config_value("quiet_max_host_load"), "0.50");
    EXPECT_EQ(m.config_value("quiet_wait_max_s"), "10800");
    EXPECT_EQ(m.config_value("quiet_wait_total_s"), "28800");
    EXPECT_EQ(m.config_value("retry_warm_s"), "10.0");
    // Same seed, same order and the same ledger.
    machine m2;
    run_data d2;
    ASSERT_EQ(drive(m2, full_run(), d2, plans), 0);
    EXPECT_EQ(d2.order, d.order);
    ASSERT_EQ(d2.ledger.size(), d.ledger.size());
    // Another run number, another seed.
    machine m3;
    run_data d3;
    options o3 = full_run();
    o3.run = 2;
    ASSERT_EQ(drive(m3, o3, d3, plans), 0);
    EXPECT_EQ(m3.config_value("seed"), "0x4643505354474232");
}

TEST(StageBSession, ABlobThatCannotBeWrittenStopsTheRun)
{
    const std::vector<plan_spec> plans = few();
    machine m;
    m.throw_for = plans[2].id; // a plan of group 1
    run_data d;
    EXPECT_EQ(drive(m, full_run(), d, plans), 3);
    for (const cell_row &r : d.cells) {
        EXPECT_EQ(r.spec.group, 0);
    }
    EXPECT_EQ(d.summary.front().text, "# stopped before every length ran: exit 3");
    EXPECT_GE(m.events("end 1"), 1);
}

} // namespace

// ---- Lengths lost whole, and the wait for a quiet Mac
// --------------------------------------------

int count_rows(const run_data &d, const std::string &id)
{
    int k = 0;
    for (const micro::ledger_rec &rec : d.ledger) {
        k += rec.r.id == id && rec.r.round >= 0 ? 1 : 0;
    }
    return k;
}

std::string tail_value(const run_data &d, const std::string &key)
{
    for (const auto &[k, v] : config_tail(d, "e", 1.0, 0)) {
        if (k == key) {
            return v;
        }
    }
    return "";
}

TEST(StageBRetry, ALengthLostToHostLoadIsTimedAgainOnceTheMacIsQuiet)
{
    const std::vector<plan_spec> plans = few();
    machine m;
    // Busy for the first ten minutes, quiet for two and a half, then busy for one more: the quiet
    // windows before that minute do not count towards the ten in a row.
    m.busy = {{m.t0, m.t0 + ticks_for(600.0)}, {m.t0 + ticks_for(750.0), m.t0 + ticks_for(810.0)}};
    run_data d;
    ASSERT_EQ(drive(m, full_run(), d, plans), 0);
    ASSERT_EQ(d.tries.size(), 3u);
    const try_row &lost = d.tries[0], &again = d.tries[1], &next = d.tries[2];
    EXPECT_TRUE(lost.lost);
    EXPECT_EQ(lost.attempt, 0);
    EXPECT_EQ(lost.wait_end, "none");
    EXPECT_FALSE(again.lost);
    EXPECT_EQ(again.attempt, 1);
    EXPECT_EQ(again.group, lost.group);
    EXPECT_EQ(again.pos, 1);
    EXPECT_EQ(again.wait_end, "quiet");
    // The windows that overlap the busy time, then ten quiet ones in a row.
    EXPECT_GT(again.windows, kQuietWindows);
    EXPECT_EQ(again.windows, m.sleeps);
    EXPECT_NEAR(again.wait_s, again.windows * kQuietWindowS, 1e-6);
    EXPECT_GT(again.t_us, lost.t_us + again.wait_s * 1e6);
    // A window is busy when more than 6.3 s of it fall in a busy span. The last busy window starts
    // in [773.7 s, 803.7 s), so it ends after 803.7 s, and ten quiet windows follow it.
    EXPECT_GE(again.t_us, 1103e6);
    EXPECT_LT(again.t_us, 1140e6);
    // The try opens with the 10 s spin, before its probes.
    double first_row_us = 1e300;
    for (const micro::ledger_rec &rec : d.ledger) {
        if (rec.t_us > again.t_us) {
            first_row_us = std::min(first_row_us, rec.t_us);
        }
    }
    EXPECT_GE(first_row_us, again.t_us + kRetryWarmS * 1e6);
    EXPECT_EQ(next.attempt, 0);
    EXPECT_EQ(next.pos, 2);
    EXPECT_FALSE(next.lost);
    // Only the last try's cells: every plan once, and present.
    ASSERT_EQ(d.cells.size(), plans.size());
    for (const cell_row &r : d.cells) {
        EXPECT_TRUE(r.timed && !r.missing) << r.spec.id;
    }
    // The lost try's rows stay in the ledger: its round 0, tried four times.
    EXPECT_EQ(count_rows(d, "sentinel"), 2 * kRounds + 4);
    int host_load_marks = 0;
    for (const micro::ledger_rec &rec : d.ledger) {
        if (rec.r.id == micro::kRoundId) {
            EXPECT_EQ(rec.group, lost.group);
            EXPECT_LT(rec.t_us, again.t_us);
            host_load_marks += (rec.r.b.flags & kFlagHostLoad) != 0 ? 1 : 0;
        }
    }
    EXPECT_EQ(host_load_marks, 4);
    EXPECT_EQ(m.events("begin " + std::to_string(lost.group)), 2);
    EXPECT_EQ(m.events("end " + std::to_string(lost.group)), 2);
    int retry_reads = 0;
    for (const power_row &r : d.power) {
        retry_reads += r.kind == "length_retry" ? 1 : 0;
    }
    EXPECT_EQ(retry_reads, 1);
    EXPECT_EQ(d.retried, 1);
    EXPECT_EQ(d.waits, 1);
    EXPECT_EQ(tail_value(d, "lengths_retried"), "1");
    EXPECT_EQ(tail_value(d, "quiet_waits"), "1");
    EXPECT_EQ(tail_value(d, "quiet_wait_s"), clockdiag::fmt(again.wait_s, 3));
    EXPECT_NE(d.tries[1].format().find("\tquiet\t"), std::string::npos);
    EXPECT_EQ(try_row::header(),
              "pos\tgroup\tn\tattempt\twait_end\twait_s\twindows\tt_us\toutcome");
}

TEST(StageBRetry, AMacThatIsNeverQuietSpendsTheWaitsAndNoMore)
{
    const std::vector<plan_spec> plans = few();
    machine m;
    m.busy = {{m.t0, m.t0 + ticks_for(1e6)}}; // busy for the whole run
    run_data d;
    ASSERT_EQ(drive(m, full_run(), d, plans), 0);
    // The first length: three tries, two waits of kQuietWaitMaxS. The second: what is left of
    // kQuietWaitTotalS, then no wait, so no third try.
    ASSERT_EQ(d.tries.size(), 5u);
    const int attempts[] = {0, 1, 2, 0, 1};
    const char *ends[] = {"none", "timeout", "timeout", "none", "timeout"};
    const double waits[] = {0, kQuietWaitMaxS, kQuietWaitMaxS, 0,
                            kQuietWaitTotalS - 2 * kQuietWaitMaxS};
    for (std::size_t i = 0; i < d.tries.size(); ++i) {
        EXPECT_TRUE(d.tries[i].lost) << i;
        EXPECT_EQ(d.tries[i].attempt, attempts[i]) << i;
        EXPECT_EQ(d.tries[i].wait_end, ends[i]) << i;
        EXPECT_NEAR(d.tries[i].wait_s, waits[i], 1e-3) << i;
    }
    EXPECT_EQ(d.waits, 3);
    EXPECT_EQ(d.retried, 2);
    EXPECT_NEAR(d.wait_s, kQuietWaitTotalS, 1e-3);
    EXPECT_EQ(m.sleeps, static_cast<int>(kQuietWaitTotalS / kQuietWindowS));
    ASSERT_EQ(d.cells.size(), plans.size());
    for (const cell_row &r : d.cells) {
        EXPECT_TRUE(r.timed && r.missing) << r.spec.id;
    }
    EXPECT_TRUE(incomplete(d.cells, plans.size()));

    // Sleeps that last longer than asked: each wait ends after the window that reaches its limit,
    // so the run's waits pass 8 hours by less than one window, and then stop.
    machine m2;
    m2.busy = m.busy;
    m2.oversleep_s = 1.0;
    run_data d2;
    ASSERT_EQ(drive(m2, full_run(), d2, plans), 0);
    EXPECT_EQ(d2.waits, 3);
    EXPECT_GT(d2.wait_s, kQuietWaitTotalS);
    EXPECT_LT(d2.wait_s, kQuietWaitTotalS + kQuietWindowS + 1.0);
    ASSERT_EQ(d2.tries.size(), 5u);
    EXPECT_GT(d2.tries[1].wait_s, kQuietWaitMaxS);
    EXPECT_LT(d2.tries[1].wait_s, kQuietWaitMaxS + kQuietWindowS + 1.0);
}

TEST(StageBRetry, ABlobThatCannotBeWrittenOnATryAfterAWaitStopsTheRun)
{
    const std::vector<plan_spec> plans = few();
    int first = -1;
    {
        machine m; // the same seed: learn which length goes first
        run_data d;
        ASSERT_EQ(drive(m, full_run(), d, plans), 0);
        first = d.order[0];
    }
    machine m;
    m.busy = {{m.t0, m.t0 + ticks_for(600.0)}};
    for (const plan_spec &p : plans) {
        if (p.group == first) {
            m.throw_for = p.id; // its first try's factory is made; the second try's throws
            m.throw_skip = 1;
            break;
        }
    }
    run_data d;
    EXPECT_EQ(drive(m, full_run(), d, plans), 3);
    ASSERT_EQ(d.tries.size(), 2u);
    EXPECT_TRUE(d.tries[0].lost);
    EXPECT_TRUE(d.tries[1].stopped);
    EXPECT_EQ(d.tries[1].attempt, 1);
    EXPECT_EQ(d.tries[1].wait_end, "quiet");
    EXPECT_NE(d.tries[1].format().find("\tstopped"), std::string::npos);
    EXPECT_TRUE(d.cells.empty());
    EXPECT_EQ(d.summary.front().text, "# stopped before every length ran: exit 3");
}

TEST(StageBRetry, SmokeAndAPartlyMissingLengthAreTimedOnce)
{
    {
        machine m; // smoke: a lost length stays lost, and nothing sleeps
        m.busy = {{m.t0, m.t0 + ticks_for(1e6)}};
        options o = full_run();
        o.smoke = true;
        o.release_native = false;
        run_data d;
        ASSERT_EQ(drive(m, o, d, smoke_plans(few())), 0);
        EXPECT_EQ(m.config_value("length_tries"), "1");
        ASSERT_EQ(d.tries.size(), 2u);
        EXPECT_TRUE(d.tries[0].lost && d.tries[1].lost);
        EXPECT_EQ(m.sleeps, 0);
        EXPECT_EQ(d.waits, 0);
    }
    {
        machine m; // one plan's batches all flagged: that cell is missing, not the length
        const std::vector<plan_spec> plans = few();
        m.csw_for = plans[0].id;
        run_data d;
        ASSERT_EQ(drive(m, full_run(), d, plans), 0);
        ASSERT_EQ(d.tries.size(), 2u);
        EXPECT_FALSE(d.tries[0].lost || d.tries[1].lost);
        EXPECT_EQ(m.sleeps, 0);
        int missing = 0;
        for (const cell_row &r : d.cells) {
            missing += r.missing ? 1 : 0;
            EXPECT_EQ(r.missing, r.spec.id == plans[0].id && r.spec.group == plans[0].group);
        }
        EXPECT_EQ(missing, 1);
    }
}
