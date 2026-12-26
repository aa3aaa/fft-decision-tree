// What the tests of fcp_slot and of its ledger's reader share: plan lists on small train lengths,
// and the machine that run_slot's hooks run on, with a fake clock, fake load and fake flags. It
// times nothing.
#pragma once

#include "slot.hpp"
#include "vdsp.hpp"

#include "plan_space.hpp"
#include "sha256.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/tree.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fcp::test::slot_fake {

using namespace fcp::bench;
using namespace fcp::bench::slot;

inline const length_table &table()
{
    return length_table::builtin();
}

// The first `count` train lengths from lo up.
inline std::vector<std::uint64_t> train_from(std::uint64_t lo, std::size_t count)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t n = lo; out.size() < count && n <= (std::uint64_t{1} << 20); ++n) {
        if (table().of(n) == split::train) {
            out.push_back(n);
        }
    }
    return out;
}

inline std::uint64_t first_unlisted(std::uint64_t lo)
{
    std::uint64_t n = lo;
    while (table().of(n) != split::unlisted) {
        ++n;
    }
    return n;
}

inline std::string sha_of(const planner::tree &t)
{
    return test::sha256_hex(format::serialize(planner::lower(t, false, false)));
}

// The k-th lowerable plan of n in the plan space's rank order, from 0.
inline planner::tree plan_k(std::uint64_t n, std::size_t k)
{
    EXPECT_EQ(table().of(n), split::train) << n;
    planner::space::plan_space s;
    const planner::space::natural total = s.count(n, false);
    std::size_t found = 0;
    for (std::uint64_t r = 0; planner::space::natural(r) < total; ++r) {
        const planner::tree t = s.at(n, false, planner::space::natural(r));
        if (planner::lowerable(t, false)) {
            if (found++ == k) {
                return t;
            }
        }
    }
    throw std::logic_error("n = " + std::to_string(n) + " has too few plans");
}

inline list_row row_of(const std::string &role, const planner::tree &t)
{
    return {t.n, role, planner::to_text(t), sha_of(t)};
}

// An S slot's list for n: b1fit_f all one plan, b2_1 and b2_2 a second, b2_3 a third.
inline std::vector<list_row> gate_rows(std::uint64_t n)
{
    const planner::tree a = plan_k(n, 0), b = plan_k(n, 1), c = plan_k(n, 2);
    return {row_of("b1fit_1", a), row_of("b1fit_2", a), row_of("b1fit_3", a),
            row_of("b2_1", b),    row_of("b2_2", b),    row_of("b2_3", c)};
}

// An E slot's list for n: the gate's rows, B1' (= a), two audit plans (one of them = c).
inline std::vector<list_row> eval_rows(std::uint64_t n)
{
    std::vector<list_row> v = gate_rows(n);
    v.push_back(row_of("b1prime", plan_k(n, 0)));
    v.push_back(row_of("audit_00", plan_k(n, 3)));
    v.push_back(row_of("audit_63", plan_k(n, 2)));
    return v;
}

// The null control's list for n: b2_1 and b2_2 one plan, b2_3 another, and a copy of each.
inline std::vector<list_row> null_rows(std::uint64_t n)
{
    const planner::tree b = plan_k(n, 1), c = plan_k(n, 2);
    return {row_of("b2_1", b),   row_of("b2_2", b),   row_of("b2_3", c),
            row_of("copy_1", b), row_of("copy_2", b), row_of("copy_3", c)};
}

inline std::vector<list_row> two_lengths(bool gate)
{
    std::vector<list_row> v;
    for (const std::uint64_t n : train_from(10, 2)) {
        for (const list_row &r : gate ? gate_rows(n) : eval_rows(n)) {
            v.push_back(r);
        }
    }
    return v;
}

inline std::string text_of(const std::vector<list_row> &rows)
{
    std::string s = "# a slot list\nn\trole\ttree\tsha256\n";
    for (const list_row &r : rows) {
        s += std::to_string(r.n) + "\t" + r.role + "\t" + r.tree + "\t" + r.sha256 + "\n";
    }
    return s;
}

inline std::string value_of(const aa::key_values &kv, const std::string &key)
{
    for (const auto &[k, v] : kv) {
        if (k == key) {
            return v;
        }
    }
    return "";
}

inline std::uint64_t ticks_for(double secs)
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
    double f_plans = 4.415e9;
    bool sentinel_csw = false;
    bool files_exist = false, qos_ok = true, power_ok = true;
    bool preflight_out_ok = true, start_out_ok = true, push_ok = true;
    std::string throw_for; // make_factory throws for this key
    std::string zero_for;  // this key's calls take no time, so its probe finds no m
    double copies = 1;     // the null control's copies take this many times their plan's time
    bool sentinel_throws = false, begin_throws = false;
    std::vector<check> checks{{"ac_power", true, "AC"},
                              {"bench_lock", true, "/Users/someone/.fcp-bench.lock held"},
                              {"no_fuzz_processes", true, "none"}};
    std::vector<std::unique_ptr<fake_ctx>> ctxs;
    aa::key_values preflight, start;
    std::vector<micro::ledger_rec> ledger;
    std::vector<std::string> said;
    std::map<std::string, std::uint64_t> first_m; // each key's first batch's m, probes aside
    int flushes = 0;
    // Spans in which other work fills one core, so a round in one is flagged for host load.
    std::vector<std::pair<std::uint64_t, std::uint64_t>> busy;
    // Spans in which the charger is out, and the ticks the Mac has slept since it started.
    std::vector<std::pair<std::uint64_t, std::uint64_t>> unplugged;
    std::uint64_t asleep = ticks_for(500.0);
    int sleeps = 0;
    int alive = 0;
    std::string csw_for;               // every batch of this key has a context switch,
    std::uint64_t csw_until = ~0ULL;   // up to here
    std::uint64_t make_throws = ~0ULL; // from here on, a blob cannot be read back
    // The bench thread runs for the time unless it sleeps.
    void advance(std::uint64_t ticks, bool running = true)
    {
        t += ticks;
        thread_ns += running ? ticks_to_ns(ticks) : 0;
    }
    // The busy spans' time up to now, in ns.
    double busy_ns() const
    {
        double ns = 0;
        for (const auto &[from, to] : busy) {
            ns += t > from ? ticks_to_ns(std::min(t, to) - from) : 0;
        }
        return ns;
    }
    int events(const std::string &e) const
    {
        return static_cast<int>(std::count(log.begin(), log.end(), e));
    }
    static std::string value(const aa::key_values &kv, const std::string &key)
    {
        return value_of(kv, key);
    }
};

inline void fake_run(void *ctx)
{
    auto *c = static_cast<fake_ctx *>(ctx);
    c->m->advance(c->call_ticks);
}

inline factory fake_factory(machine &m, const std::string &who, double call_s)
{
    return [&m, who, call_s](ref::SplitMix64 &rng) {
        if (m.t >= m.make_throws) {
            throw std::runtime_error("cannot read " + who + ".blob");
        }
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

inline hooks fake_hooks(machine &m)
{
    hooks h;
    h.files_absent = [&m](std::string &why) {
        m.log.push_back("absent");
        why = m.files_exist ? "out is not empty" : "";
        return !m.files_exist;
    };
    h.preflight = [&m](power_sample *gate) {
        m.log.push_back("preflight");
        if (gate != nullptr) {
            gate->instant_amperage_ma = 0;
            gate->external_connected = 1;
            gate->fully_charged = 1;
            gate->adapter_watts_ips = 35;
        }
        return m.checks;
    };
    h.qos = [&m] {
        m.log.push_back("qos");
        return m.qos_ok;
    };
    h.hold_power = [&m](std::string &why) {
        m.log.push_back("hold_power");
        why = "refused";
        return m.power_ok;
    };
    h.power = [&m] {
        m.log.push_back("power");
        power_sample p;
        p.instant_amperage_ma = 0;
        p.external_connected = 1;
        p.fully_charged = 1;
        p.adapter_watts_ips = 35;
        for (const auto &[from, to] : m.unplugged) {
            if (m.t >= from && m.t < to) {
                p.instant_amperage_ma = -900;
                p.external_connected = 0;
                p.fully_charged = 0;
                p.adapter_watts_ips = kUnread;
            }
        }
        return p;
    };
    h.thermal = [] { return 0.0; };
    h.threads = [] { return 2; };
    h.asleep = [&m] { return m.asleep; };
    h.create_files = [&m](std::string &) {
        m.log.push_back("create");
        return true;
    };
    h.host = [] {
        return micro::host_facts{"Mac16,12", "Apple M4", "26.5", "25F71", "Release", true, "s"};
    };
    h.utc = [] { return std::string("2026-12-16T10:00:00Z"); };
    h.binary = [] { return binary_facts{"/Users/someone/b/fcp_slot", std::string(64, 'b')}; };
    h.file_sha256 = [](const std::string &, std::string &hex, std::string &) {
        hex = std::string(64, 'c');
        return true;
    };
    h.preflight_out = [&m](const aa::key_values &kv) {
        m.log.push_back("preflight_out");
        m.preflight = kv;
        return m.preflight_out_ok;
    };
    h.start_out = [&m](const aa::key_values &kv) {
        m.log.push_back("start_out");
        m.start = kv;
        return m.start_out_ok;
    };
    h.before_timing = [&m](std::string &why) {
        m.log.push_back("push");
        why = "the push failed";
        return m.push_ok;
    };
    h.length_begin = [&m](std::uint64_t n) {
        m.log.push_back("begin " + std::to_string(n));
        if (m.begin_throws) {
            throw std::runtime_error("cannot make the blob directory");
        }
    };
    h.length_end = [&m](std::uint64_t n) { m.log.push_back("end " + std::to_string(n)); };
    h.ledger = [&m](const micro::ledger_rec &r) {
        if (r.r.round >= 0 && r.r.id != "sentinel" && r.r.id != micro::kRoundId &&
            m.first_m.count(r.r.id + std::to_string(r.r.n)) == 0) {
            m.first_m[r.r.id + std::to_string(r.r.n)] = r.r.b.m;
        }
        m.ledger.push_back(r);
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
        b.frequency_hz = c->who == "sentinel" ? m.f_sentinel : m.f_plans;
        b.cycles = b.pcycles = 1000 * mm;
        b.instructions = 2000 * mm;
        b.csw =
            (c->who == "sentinel" && m.sentinel_csw) || (c->who == m.csw_for && m.t < m.csw_until)
                ? 1
                : 0;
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
        c.busy = static_cast<std::uint64_t>((m.thread_ns + 0.1 * elapsed_ns + m.busy_ns()) / 1e7);
        c.thread_ns = static_cast<std::uint64_t>(m.thread_ns);
        c.ok = true;
        return c;
    };
    h.to_ns = [](std::uint64_t x) { return ticks_to_ns(x); };
    h.sleep = [&m](double secs) {
        ++m.sleeps;
        m.advance(ticks_for(secs), false);
    };
    h.alive = [&m] { ++m.alive; };
    h.sentinel = [&m] {
        if (m.sentinel_throws) {
            throw std::runtime_error("cannot write sentinel.blob");
        }
        return fake_factory(m, "sentinel", 1744e-9);
    };
    h.make_factory = [&m](const candidate_spec &c) {
        if (c.key == m.throw_for) {
            throw std::runtime_error("cannot write " + c.key + ".blob");
        }
        // Each candidate its own speed: the twin's equals b2_1's plan.
        const double call_s = c.key == m.zero_for
                                  ? 0.0
                                  : (copy_role(c.key) ? m.copies : 1.0) *
                                        (2e-6 + 1e-9 * static_cast<double>(c.n) +
                                         1e-8 * static_cast<double>(c.tree.size() % 7));
        return fake_factory(m, c.key, call_s);
    };
    return h;
}

inline options rehearsal(slot_id s)
{
    options o;
    o.slot = s;
    o.slot_set = true;
    o.rehearsal = true;
    o.attempt = 3;
    o.list = "list.tsv";
    o.out = "results/prereg/rehearsal-x";
    o.build = build_of(s);
    o.release_native = true;
    return o;
}

inline int drive(machine &m, const options &o, run_data &d, const std::vector<list_row> &rows)
{
    return run_slot(table(), o, rows, "/Users/someone", m.t0, fake_hooks(m), d);
}

// A made-up table for eval mode's tests: the two lengths of two_lengths are its test-A lengths, the
// next train length its one test-B length, and the sentinel its only train length. No test length
// of lengths.tsv is named, planned or timed here.
inline const length_table &made_up()
{
    static const length_table t = [] {
        const std::vector<std::uint64_t> n = train_from(10, 3);
        std::string text = "n\tclass\tsplit\toctave\n";
        for (std::size_t i = 0; i < 3; ++i) {
            text += std::to_string(n[i]) + "\tsmooth\t" + (i < 2 ? "testA" : "testB") + "\t3\n";
        }
        text += std::to_string(aa::kSentinelN) + "\tpow2\ttrain\t10\n";
        return length_table::parse(text);
    }();
    return t;
}

// Every candidate of an E or T slot at n but b3m and b4, which may be left out.
inline std::vector<list_row> full_rows(std::uint64_t n)
{
    std::vector<list_row> v = gate_rows(n);
    for (const char *role : {"b0", "b1", "b1prime", "b2minus"}) {
        v.push_back(row_of(role, plan_k(n, 0)));
    }
    for (int k = 0; k < 64; ++k) {
        v.push_back(row_of((k < 10 ? "audit_0" : "audit_") + std::to_string(k), plan_k(n, 1)));
    }
    if (vdsp::accepts(n, vdsp::entry::dft)) {
        v.push_back({n, "vdsp", "vdsp:dft", "-"});
    }
    return v;
}

// An S, E or T slot as the launcher starts it in eval mode.
inline options eval_slot(slot_id s)
{
    options o = rehearsal(s);
    o.rehearsal = false;
    o.eval = true;
    o.out = "/records/" + name_of(s) + "-3";
    o.handshake = true;
    o.commit = std::string(40, 'a');
    o.launcher_sha256 = std::string(64, 'd');
    o.heartbeat_fd = 3;
    o.watchdog_s = 900;
    o.b2 = {"b2_1.txt", "b2_2.txt", "b2_3.txt"};
    o.b1fit = {"b1fit_1.txt", "b1fit_2.txt", "b1fit_3.txt"};
    o.accuracy = "/Users/someone/accuracy.tsv";
    return o;
}

} // namespace fcp::test::slot_fake
