// E0's and T0's parts (bench/part.hpp, docs/slot.md section 9).
#include "part.hpp"

#include "clockdiag.hpp"
#include "digest.hpp"
#include "power.hpp"

#include "b3m.hpp"
#include "b4.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/tree.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <stdexcept>

namespace fcp::bench::slot {

namespace {

namespace pm = planner::model;
using clockdiag::fmt;

const std::string kNA = "NA";
constexpr std::uint64_t kMaxN = std::uint64_t{1} << 20;

// A part past its time limit: rule (d).
struct past_limit : std::runtime_error {
    using std::runtime_error::runtime_error;
};

std::string field(std::string s)
{
    std::replace(s.begin(), s.end(), '\t', ' ');
    std::replace(s.begin(), s.end(), '\n', ' ');
    return s.empty() ? "-" : s;
}

std::string sig(double v)
{
    if (std::isnan(v)) {
        return kNA;
    }
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.9g", v);
    return buf;
}

// A flag set as the flags' numbers, 1 to 6, comma-separated: "1,2,3,5".
std::string flag_numbers(unsigned flags)
{
    std::string out;
    for (unsigned bit = 0; bit < 6; ++bit) {
        if (((flags >> bit) & 1U) != 0) {
            out += (out.empty() ? "" : ",") + std::to_string(bit + 1);
        }
    }
    return out;
}

double median(std::vector<double> v)
{
    if (v.empty()) {
        return std::nan("");
    }
    std::sort(v.begin(), v.end());
    const std::size_t m = v.size() / 2;
    return v.size() % 2 == 1 ? v[m] : (v[m - 1] + v[m]) / 2;
}

std::string at(const std::string &role, std::uint64_t n)
{
    return role + " at n " + std::to_string(n);
}

} // namespace

// ---- Rows ---------------------------------------------------------------------------------------

std::string planning_row::header()
{
    return "n\trole\tsha256\tmedian_ns\tns\tspins\twait_ms\tnote";
}

std::string planning_row::format() const
{
    std::string runs;
    for (const double x : ns) {
        runs += (runs.empty() ? "" : ";") + fmt(x, 3);
    }
    return std::to_string(n) + "\t" + role + "\t" + sha256 + "\t" +
           (ns.empty() ? kNA : fmt(median(ns), 3)) + "\t" + (runs.empty() ? "-" : runs) + "\t" +
           std::to_string(spins) + "\t" + std::to_string(wait_ms) + "\t" + field(note);
}

std::string check_row::header()
{
    return "n\trole\trank\tsha256\tL\tbound\terror\tverdict";
}

std::string check_row::format() const
{
    return std::to_string(n) + "\t" + role + "\t" + std::to_string(rank) + "\t" + a.sha256 + "\t" +
           std::to_string(a.L) + "\t" + sig(a.bound) + "\t" + sig(a.error) + "\t" +
           field(a.verdict);
}

// ---- Refusals and records -----------------------------------------------------------------------

std::string part_refusal(const length_table &t, const options &o)
{
    if (!is_part(o.slot)) {
        return name_of(o.slot) + " is not run in parts: only E0 and T0 are";
    }
    if (!t.ok()) {
        return "the lengths table does not parse";
    }
    if (o.n == 0 || o.n > kMaxN) {
        return "n " + std::to_string(o.n) + " is not 1 to 2^20";
    }
    if (o.eval) {
        const bool b = o.slot == slot_id::t0;
        if (t.of(o.n) != (b ? split::test_b : split::test_a)) {
            return "n " + std::to_string(o.n) + " is not a test-" + (b ? "B" : "A") +
                   " length: " + name_of(o.slot) + " in eval mode plans those only";
        }
        if (o.partial) {
            return "--partial is for rehearsals: a part in eval mode runs every planner";
        }
        if (!o.estimate.empty()) {
            return "--estimate is for rehearsals: eval mode rehearses no plan";
        }
        if (!(o.time_limit_s > 0)) {
            return "--time-limit-s is required in eval mode: model-v1 fixes it (docs/prereg.md "
                   "section 2)";
        }
    } else {
        if (t.of(o.n) != split::train) {
            return "n " + std::to_string(o.n) +
                   " is not a train length: a rehearsed part plans train lengths only, with B3m "
                   "and B4 in rehearsal mode (docs/prereg.md section 2)";
        }
        if (o.estimate.empty()) {
            return "--estimate is required: a rehearsed plan's calls per batch come from θ0's "
                   "prediction";
        }
    }
    if (!o.partial) {
        for (std::size_t f = 0; f < 3; ++f) {
            if (o.b2[f].empty() || o.b1fit[f].empty()) {
                return "a full part plans with all six fitted planners: --b2_1 to --b2_3 and "
                       "--b1fit_1 to --b1fit_3 (--partial leaves some out)";
            }
        }
        if (o.vdsp == "none") {
            return "a full part times vDSP's setup: --vdsp dft or fft-else-dft (--partial leaves "
                   "it out)";
        }
    }
    return "";
}

void count_left_out(const planner::model::b3m_result &b3, const planner::model::b4_result &b4,
                    part_data &d)
{
    d.b3m_no_time = b3.untimed.size();
    d.b4_no_time = b4.untimed.size();
    d.b4_no_plan = b4.no_plan;
}

aa::key_values part_start_record(const options &o, const binary_facts &bin,
                                 const micro::host_facts &host, const run_data &d,
                                 const std::vector<check> &checks,
                                 const std::vector<std::string> &inputs, const std::string &home)
{
    aa::key_values kv = record_head(o, bin, home);
    kv.emplace_back("n", std::to_string(o.n));
    kv.emplace_back("following_part", o.following_part ? "1" : "0");
    add_launcher_lines(kv, o);
    add_input_lines(kv, o, inputs, home);
    kv.emplace_back("vdsp_rule", o.vdsp);
    kv.emplace_back("partial", o.partial ? "1" : "0");
    for (auto &v : values_lines(o, 1)) {
        kv.push_back(std::move(v));
    }
    const in_context::timer_config tc;
    kv.emplace_back("timer_batches", std::to_string(tc.batches));
    kv.emplace_back("timer_max_reruns", std::to_string(tc.max_reruns));
    kv.emplace_back("timer_pause_s", fmt(tc.pause_s, 3));
    kv.emplace_back("timer_probe_min_ns", fmt(tc.probe_min_ns, 0));
    // Entry 15: the flags a piece's batches take, which the reader checks each try against.
    kv.emplace_back("timer_piece_flags",
                    flag_numbers(in_context::flags_of(in_context::procedure::piece)));
    // Entry 16: the load check and the wait, with flag 4's h (max_host_load, above).
    kv.emplace_back("timer_load_window_s", fmt(tc.load_window_s, 3));
    kv.emplace_back("timer_wait_window_s", fmt(tc.wait_window_s, 3));
    kv.emplace_back("timer_quiet_windows", std::to_string(tc.quiet_windows));
    kv.emplace_back("timer_wait_max_s", fmt(tc.wait_max_s, 3));
    kv.emplace_back("timer_timings", std::to_string(tc.timings));
    kv.emplace_back("rehearsal_ns_per_count", o.eval ? "none (eval mode rehearses no plan)"
                                                     : sig(in_context::kRehearsalNsPerCount));
    kv.emplace_back("planning_runs", std::to_string(kPlanningRuns));
    kv.emplace_back("battery_every_s", fmt(kBatteryEveryS, 3)); // entry 17
    kv.emplace_back("time_limit_s", o.time_limit_s > 0 ? fmt(o.time_limit_s, 3) : "none");
    kv.emplace_back("placement", "forward, out of place");
    kv.emplace_back("length_rule",
                    !o.eval ? "a train length of results/prereg/lengths.tsv (rehearsal); "
                              "B3m and B4 in rehearsal mode"
                            : std::string("a test-") + (o.slot == slot_id::t0 ? "B" : "A") +
                                  " length of results/prereg/lengths.tsv (eval); B3m and B4 time "
                                  "every plan they ask about");
    kv.emplace_back("void_rule", "(d) alone (docs/prereg.md section 3, Void)");
    kv.emplace_back("ledger_file_cap_bytes", std::to_string(kLedgerFileCap));
    add_preflight_lines(kv, checks, d, home);
    add_host_lines(kv, host);
    return kv;
}

aa::key_values part_end_record(const part_data &d, std::uint64_t n, const std::string &ended_utc,
                               double wall_s, int exit)
{
    std::size_t planners = 0;
    for (const planning_row &r : d.planning) {
        planners += r.role == "b3m" || r.role == "b4_own" || r.role == "b4" ? 0 : 1;
    }
    bool b3m_plan = false;
    for (const list_row &r : d.plans) {
        b3m_plan = b3m_plan || r.role == "b3m";
    }
    return {{"n", std::to_string(n)},
            {"started", d.started ? "1" : "0"},
            {"done", d.done ? "1" : "0"},
            {"stopped", field(d.stopped)},
            {"planners_planned", std::to_string(planners)},
            {"b3m_plan", b3m_plan ? "1" : "0"},
            {"b3m_pieces", std::to_string(d.b3m_pieces)},
            {"b3m_no_time", std::to_string(d.b3m_no_time)},
            {"b4_timed_plans", std::to_string(d.b4_plans)},
            {"b4_no_time", std::to_string(d.b4_no_time)},
            {"b4_no_plan", std::to_string(d.b4_no_plan)},
            {"b4_choice_rank", d.b4_choice > 0 ? std::to_string(d.b4_choice) : "none"},
            {"b4_checks",
             std::to_string(std::count_if(d.checks.begin(), d.checks.end(),
                                          [](const check_row &c) { return c.role == "b4"; }))},
            {"ledger_lines", std::to_string(d.ledger_lines)},
            {"timed", std::to_string(d.timed)},
            {"rehearsed", std::to_string(d.rehearsed)},
            {"spins", std::to_string(d.spins)},
            {"batch_reruns", std::to_string(d.batch_reruns)},
            {"timed_again", std::to_string(d.timed_again)},
            {"waits", std::to_string(d.waits)},
            {"wait_ms", std::to_string(d.wait_ms)},
            {"wait_timeouts", std::to_string(d.wait_timeouts)},
            {"ended_utc", ended_utc},
            {"wall_s", fmt(wall_s, 3)},
            {"slept_s", std::isnan(d.run.slept_s) ? kNA : fmt(d.run.slept_s, 3)},
            {"exit", std::to_string(exit)}};
}

aa::key_values part_void_lines(const part_data &d)
{
    if (!d.started) {
        return {{"void_d", "no attempt started"},
                {"void_d_reason", field(d.stopped)},
                {"void_b_c", "not judged: an E0 or T0 part is void only under (d)"}};
    }
    return {{"void_d", d.void_d ? "yes" : "no"},
            {"void_d_reason", d.void_d ? field(d.stopped) : "-"},
            {"void_b_c", "not judged: an E0 or T0 part is void only under (d)"}};
}

std::size_t spins_of(const in_context::ledger_line &l)
{
    return l.what == "whole" && l.rehearsed.empty() && l.t.probe_doublings > 0
               ? 1 + l.t.tries.size()
               : 0;
}

std::size_t reruns_of(const in_context::ledger_line &l)
{
    return static_cast<std::size_t>(
        std::count_if(l.t.tries.begin(), l.t.tries.end(),
                      [](const in_context::batch_try &b) { return b.attempt > 0; }));
}

// ---- The part -----------------------------------------------------------------------------------

int run_part(const length_table &t, const options &o, const std::string &home,
             std::uint64_t t_origin, const hooks &h, const part_hooks &p, part_data &d)
{
    auto say = [&](const std::string &s) {
        if (h.say) {
            h.say(clockdiag::redact_home(s, home));
        }
    };
    if (!h.alive) {
        // Entry 16's waits end no batch and write no ledger line: each window beats through it.
        throw std::logic_error("run_part: a part needs hooks::alive");
    }
    const std::uint64_t asleep_at_open = h.asleep ? h.asleep() : 0;
    ref::SplitMix64 rng(seed_of(o));
    opened op;
    const start_values start = [&](const opened &got, aa::key_values &kv, std::string &why) {
        std::vector<std::string> shas;
        for (const auto &[opt, path] : input_files(o)) {
            std::string hex;
            if (!h.file_sha256(path, hex, why)) {
                why = "cannot hash " + opt + "'s file: " + why;
                return false;
            }
            shas.push_back(hex);
        }
        kv = part_start_record(o, h.binary(), h.host(), d.run, got.checks, shas, home);
        return true;
    };
    // The limit counts from the process's start, its preflight included, less the accuracy check:
    // the rehearsal that sets it (§2) cannot make that check.
    std::uint64_t limit_from = t_origin;
    std::string refusal = part_refusal(t, o);
    if (refusal.empty() && o.eval) {
        const std::uint64_t before = h.env.now();
        refusal = freeze_refusal(h, {});
        limit_from += h.env.now() - before;
    }
    if (const int exit = open_attempt(t, o, refusal, home, h, d.run, rng, op, start); exit != 0) {
        d.stopped = op.stop; // no attempt started
        return exit;
    }
    d.started = true;

    const std::uint64_t n = o.n;
    const std::string N = std::to_string(n);
    std::uint64_t last_read = 0;
    auto read = [&](const char *kind, int pos, std::uint64_t of) {
        read_battery(h, d.run, t_origin, kind, pos, of);
        last_read = h.env.now();
    };
    // Between two timings, planner calls, windows or checks: entry 17's battery read when one is
    // due, written at once so that a part that is killed leaves its reads; then the time limit.
    auto between = [&] {
        const std::uint64_t now = h.env.now();
        if (h.to_ns(now - last_read) / 1e9 >= kBatteryEveryS) {
            read("during", 1, n);
            p.flush(d);
        }
        if (o.time_limit_s > 0 && h.to_ns(now - limit_from) / 1e9 > o.time_limit_s) {
            throw past_limit("past its time limit of " + fmt(o.time_limit_s, 3) + " s");
        }
    };
    auto ns_since = [&](std::uint64_t a) { return h.to_ns(h.env.now() - a); };
    read("length_start", 1, n);
    // B4's rows wait for its checks, which give their plan.
    std::vector<planning_row> after_checks;
    // The timer outlives the steps, so that a part that stops still counts what it ran.
    std::size_t spins = 0;
    std::int64_t wait_ms = 0;
    std::optional<in_context::timer> tm;
    int exit = 0;
    try {
        // Each planner's planning: an untimed call, then kPlanningRuns timed ones.
        for (const named_planner &pl : p.planners) {
            planning_row row;
            row.n = n;
            row.role = pl.role;
            std::string first;
            for (int k = 0; k <= kPlanningRuns; ++k) {
                std::vector<std::uint8_t> bytes;
                std::string note;
                const std::uint64_t a = h.env.now();
                try {
                    bytes = format::serialize(pl.plan(n).second);
                } catch (const planner::unlowerable &e) {
                    note = std::string("no plan (") + e.what() + ")";
                }
                const double ns = ns_since(a);
                const std::string sha = bytes.empty() ? "" : sha256_hex(bytes);
                if (k == 0) {
                    first = sha;
                    row.note = note;
                } else {
                    if (sha != first) {
                        throw std::logic_error(at(pl.role, n) + " gave other bytes on call " +
                                               std::to_string(k + 1));
                    }
                    row.ns.push_back(ns);
                }
                between();
            }
            row.sha256 = first.empty() ? "-" : first;
            if (!row.note.empty()) {
                d.notes.push_back(at(pl.role, n) + ": " + row.note);
            }
            d.planning.push_back(std::move(row));
        }
        if (p.vdsp) {
            planning_row row;
            row.n = n;
            row.role = std::string(kVdspKey);
            std::string first;
            for (int k = 0; k <= kPlanningRuns; ++k) {
                const std::uint64_t a = h.env.now();
                const std::string entry = p.vdsp();
                const double ns = ns_since(a);
                if (k == 0) {
                    first = entry;
                } else {
                    if (entry != first) {
                        throw std::logic_error(at(row.role, n) + " took another entry point");
                    }
                    if (!entry.empty()) {
                        row.ns.push_back(ns);
                    }
                }
                between();
            }
            row.note = first.empty() ? "vDSP takes neither entry point here" : "vdsp:" + first;
            if (first.empty()) {
                d.notes.push_back(at(row.role, n) + ": " + row.note);
            }
            d.planning.push_back(std::move(row));
        }
        say("fcp_slot: n " + N + ": " + std::to_string(d.planning.size()) + " planners planned, " +
            std::to_string(d.notes.size()) + " with no plan");
        p.flush(d);

        // B3m, then B4, through one timer: B4 shares the pieces B3m timed.
        in_context::timer_options to;
        to.table = &t;
        to.rehearsal = o.rehearsal;
        to.inverse = false;
        to.wholes = in_context::procedure::piece;
        to.ref = d.run.sp.ref;
        to.cfg.th = session_of(o).th; // the start record's thresholds, flag 4's h among them
        in_context::timer_hooks th;
        th.env = h.env;
        th.make_factory = p.make_factory;
        th.estimate_ns = p.estimate_ns;
        th.ledger = [&](const in_context::ledger_line &l) {
            ++d.ledger_lines;
            spins += spins_of(l);
            d.spins += spins_of(l);
            d.batch_reruns += reruns_of(l);
            if (l.wait.end != "none") {
                const std::int64_t ms = std::llround(l.wait.seconds * 1000.0);
                wait_ms += ms;
                d.wait_ms += ms;
                ++d.waits;
                d.wait_timeouts += l.wait.end == "timeout" ? 1 : 0;
            }
            d.timed_again += l.counts ? 0 : 1;
            p.ledger(l);
            between();
        };
        // Entry 16: no batch ends during a wait, so each window counts as one for the watchdog,
        // and the time limit is checked as at a ledger line.
        th.window = [&](const quiet_window &) {
            if (h.alive) {
                h.alive();
            }
            between();
        };
        tm.emplace(n, to, th, rng);

        std::uint64_t a = h.env.now();
        const pm::b3m_result b3 = pm::b3m(n, false, false, *tm);
        planning_row r3;
        r3.n = n;
        r3.role = "b3m";
        r3.ns.push_back(ns_since(a));
        r3.spins = spins;
        r3.wait_ms = wait_ms;
        d.b3m_pieces = b3.pieces;
        if (b3.planned) {
            r3.sha256 = sha256_hex(format::serialize(b3.plan));
        } else {
            r3.note = "no plan (" + b3.none + ")";
            d.notes.push_back(at("b3m", n) + ": " + r3.note);
        }
        d.planning.push_back(r3);
        say("fcp_slot: n " + N + ": B3m planned, " + std::to_string(b3.pieces) + " pieces" +
            (b3.planned ? "" : ", no plan"));
        p.flush(d);

        spins = 0;
        wait_ms = 0;
        tm->set_wholes(in_context::procedure::whole);
        a = h.env.now();
        const pm::b4_result b4 = pm::b4(n, false, false, *tm);
        planning_row r4;
        r4.n = n;
        r4.role = "b4_own";
        r4.ns.push_back(ns_since(a));
        r4.spins = spins;
        r4.wait_ms = wait_ms;
        planning_row rb;
        rb.n = n;
        rb.role = "b4";
        rb.ns.push_back(r3.ns.front() + r4.ns.front());
        rb.spins = r3.spins + r4.spins;
        rb.wait_ms = r3.wait_ms + r4.wait_ms;
        d.b4_plans = b4.ranked.size();
        count_left_out(b3, b4, d);
        after_checks = {r4, rb};
        say("fcp_slot: n " + N + ": B4 planned, " + std::to_string(b4.ranked.size()) +
            " plans timed");

        // §4's checks: B3m's choice, then B4's plans in time order until one passes.
        auto line_of = [&](const std::string &role, const planner::tree &chosen,
                           const format::plan &plan) {
            list_row r{n, role, planner::to_text(chosen), ""};
            const std::string own = sha256_hex(format::serialize(plan));
            r.sha256 = sha256_hex(blob_of(r));
            if (r.sha256 != own) {
                throw std::logic_error("the tree of " + at(role, n) +
                                       ", written as text and read back, lowers to other bytes "
                                       "than its plan");
            }
            return r;
        };
        if (b3.planned) {
            // §5: if B3m's choice fails §4, B3m has no plan at n.
            d.checks.push_back({n, "b3m", 0, p.check(b3.chosen)});
            if (d.checks.back().a.verdict == "pass") {
                d.plans.push_back(line_of("b3m", b3.chosen, b3.plan));
            } else {
                d.notes.push_back(at("b3m", n) + ": its choice fails section 4 (" +
                                  d.checks.back().a.verdict + "), so B3m has no plan here");
            }
            between();
        }
        for (std::size_t k = 0; k < b4.ranked.size(); ++k) {
            const pm::b4_plan &bp = b4.ranked[k];
            d.checks.push_back({n, "b4", static_cast<int>(k + 1), p.check(bp.chosen)});
            between();
            if (d.checks.back().a.verdict == "pass") {
                d.plans.push_back(
                    line_of("b4", bp.chosen, planner::lower(bp.chosen, false, false)));
                d.b4_choice = static_cast<int>(k + 1);
                for (planning_row &r : after_checks) {
                    r.sha256 = d.plans.back().sha256;
                }
                break;
            }
        }
        if (d.b4_choice == 0) {
            const std::string why = b4.ranked.empty()
                                        ? "no timed plan"
                                        : "none of its " + std::to_string(b4.ranked.size()) +
                                              " timed plans passes section 4";
            for (planning_row &r : after_checks) {
                r.note = why;
            }
            d.notes.push_back(at("b4", n) + ": " + why);
        }
        say("fcp_slot: n " + N + ": " + std::to_string(d.checks.size()) +
            " plans checked; B4's choice " + (d.b4_choice > 0 ? "found" : "none"));
        d.done = true;
    } catch (const past_limit &e) {
        d.stopped = e.what();
        d.void_d = true;
        exit = kTimeLimitExit;
    } catch (const std::exception &e) {
        d.stopped = e.what();
        d.void_d = true;
        exit = 3;
    }
    for (planning_row &r : after_checks) {
        d.planning.push_back(std::move(r));
    }
    if (tm) {
        d.timed = tm->timed();
        d.rehearsed = tm->rehearsed();
    }

    read("final", 0, 0);
    report_power(h, d.run, op.gate, asleep_at_open);
    p.flush(d);
    if (exit != 0) {
        say("fcp_slot: n " + N + ": the part stopped: " + d.stopped + "; void under (d)");
    } else {
        say("fcp_slot: n " + N + ": the part ran; ledger lines " + std::to_string(d.ledger_lines) +
            " (timed " + std::to_string(d.timed) + ", rehearsed " + std::to_string(d.rehearsed) +
            "), batch re-runs " + std::to_string(d.batch_reruns));
    }
    return exit;
}

} // namespace fcp::bench::slot
