#include "harness.hpp"

#include <libproc.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <sys/resource.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace fcp::bench {

namespace {

const mach_timebase_info_data_t &timebase()
{
    static const mach_timebase_info_data_t tb = [] {
        mach_timebase_info_data_t t{};
        mach_timebase_info(&t);
        return t;
    }();
    return tb;
}

struct rusage_counts {
    std::uint64_t cycles = 0, pcycles = 0, instructions = 0;
    bool ok = false;
};

rusage_counts read_rusage()
{
    rusage_info_v6 ru{};
    rusage_counts c;
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V6, reinterpret_cast<rusage_info_t *>(&ru)) == 0) {
        c.cycles = ru.ri_cycles;
        c.pcycles = ru.ri_pcycles;
        c.instructions = ru.ri_instructions;
        c.ok = true;
    }
    return c;
}

} // namespace

std::uint64_t now_ticks()
{
    return mach_absolute_time();
}

std::uint64_t asleep_ticks()
{
    const std::uint64_t awake = mach_absolute_time(); // read first, so the difference is never < 0
    return mach_continuous_time() - awake;
}

double ticks_to_ns(std::uint64_t ticks)
{
    const auto &tb = timebase();
    return static_cast<double>(ticks) * tb.numer / tb.denom;
}

double batch::ns_per_call() const
{
    return m == 0 ? 0.0 : ticks_to_ns(ticks) / static_cast<double>(m);
}

batch time_batch(const instance &inst, std::uint64_t m)
{
    batch b;
    b.m = m;
    counters e0 = read_counters(); // context switches and pageouts: outside the rusage bracket
    std::uint64_t ta = now_ticks();
    rusage_counts r0 = read_rusage();
    std::uint64_t t0 = now_ticks();
    for (std::uint64_t i = 0; i < m; ++i) {
        inst.run(inst.ctx);
    }
    std::uint64_t t1 = now_ticks();
    rusage_counts r1 = read_rusage();
    std::uint64_t tb = now_ticks();
    counters e1 = read_counters();
    b.ticks = t1 - t0;
    b.cycles = r1.cycles - r0.cycles;
    b.pcycles = r1.pcycles - r0.pcycles;
    b.instructions = r1.instructions - r0.instructions;
    b.csw = e1.csw - e0.csw;
    b.pageouts = e1.pageouts - e0.pageouts;
    b.counters_ok = e0.ok && e1.ok && r0.ok && r1.ok && b.cycles > 0;
    // The rusage samples fall somewhere inside [ta, t0] and [t1, tb]; take their midpoints.
    double span_ns = ticks_to_ns(t1 - t0) + 0.5 * (ticks_to_ns(t0 - ta) + ticks_to_ns(tb - t1));
    b.frequency_hz = span_ns > 0 ? static_cast<double>(b.cycles) / (span_ns * 1e-9) : 0.0;
    return b;
}

std::uint64_t probe_m(const instance &inst, double min_ns)
{
    for (std::uint64_t m = 1; m != 0; m <<= 1) {
        batch b = time_batch(inst, m);
        if (ticks_to_ns(b.ticks) >= min_ns) {
            return m;
        }
    }
    return 0;
}

batch build_and_time(const candidate &c, ref::SplitMix64 &rng, const session_config &cfg,
                     const bench_env &e)
{
    instance inst = c.make(rng);
    inst.run(inst.ctx); // the untimed call of the same candidate
    // Deviation 4: a spin, never a sleep, so that the timed batch starts at the top clock. Only
    // one clock read lies between it and the timed calls.
    std::uint64_t t_ps = 0, t_pe = 0;
    if (cfg.batch_pause_s > 0) {
        t_ps = e.now();
        e.spin(cfg.batch_pause_s);
        t_pe = e.now();
    }
    batch b = e.time(inst, c.m);
    if (inst.release) {
        inst.release();
    }
    b.pause_us = ticks_to_ns(t_pe - t_ps) / 1e3;
    b.layout = std::move(inst.layout);
    return b;
}

std::uint64_t probe_after_pause(const candidate &c, ref::SplitMix64 &rng, const session_config &cfg,
                                const bench_env &e, const probe_sink &sink)
{
    instance inst = c.make(rng);
    inst.run(inst.ctx);
    std::uint64_t t_ps = 0, t_pe = 0;
    if (cfg.probe_pause_s > 0) {
        t_ps = e.now();
        e.spin(cfg.probe_pause_s); // deviation 4: one spin; the doublings then run back to back
        t_pe = e.now();
    }
    std::uint64_t found = 0;
    int doubling = 0;
    for (std::uint64_t m = 1; m != 0 && found == 0; m <<= 1, ++doubling) {
        batch b = e.time(inst, m);
        if (ticks_to_ns(b.ticks) >= cfg.probe_min_ns) {
            found = m;
        }
        if (sink) {
            // Outside the timed calls, like the ledger fields build_and_time sets.
            b.pause_us = doubling == 0 ? ticks_to_ns(t_pe - t_ps) / 1e3 : 0.0;
            b.layout = inst.layout;
            sink(doubling, b);
        }
    }
    if (inst.release) {
        inst.release();
    }
    return found;
}

ledger_row probe_row(std::uint64_t n, const std::string &id, int doubling, const batch &b)
{
    ledger_row r;
    r.n = n;
    r.round = kProbeRound;
    r.round_try = 0;
    r.id = id;
    r.batch_try = doubling;
    r.b = b;
    r.accepted = false;
    return r;
}

void warm_up(double seconds)
{
    volatile double sink = 1.0;
    std::uint64_t end = now_ticks() + static_cast<std::uint64_t>(seconds * 1e9 * timebase().denom /
                                                                 timebase().numer);
    while (now_ticks() < end) {
        double x = sink;
        for (int i = 0; i < 4096; ++i) {
            x = x * 1.0000001 + 1e-9;
        }
        sink = x;
    }
}

double host_load(const cpu_ticks &begin, const cpu_ticks &end)
{
    if (!begin.ok || !end.ok || end.ncpu == 0 || end.total <= begin.total) {
        return std::numeric_limits<double>::infinity(); // unknown: above every threshold
    }
    // host_processor_info counts 10 ms ticks, so 1e7 ns of thread time is one tick.
    double busy = static_cast<double>(end.busy - begin.busy);
    double bench = static_cast<double>(end.thread_ns - begin.thread_ns) / 1e7;
    double one_core = static_cast<double>(end.total - begin.total) / end.ncpu;
    return std::max(0.0, busy - bench) / one_core;
}

unsigned batch_flags(const batch &b, const reference &ref, const thresholds &th)
{
    unsigned f = 0;
    if (!b.counters_ok || b.pcycles != b.cycles) {
        f |= kFlagOffPCore;
    }
    if (ref.frequency_hz > 0 &&
        std::fabs(b.frequency_hz - ref.frequency_hz) > th.frequency_tol * ref.frequency_hz) {
        f |= kFlagFrequency;
    }
    if (b.csw > th.max_csw) {
        f |= kFlagContext;
    }
    if (b.pageouts != 0) {
        f |= kFlagPageout;
    }
    return f;
}

bool sentinel_off(double ns, double ref_ns, double tol)
{
    return std::fabs(ns - ref_ns) > tol * ref_ns;
}

double median(std::vector<double> v)
{
    if (v.empty()) {
        return 0.0;
    }
    std::size_t mid = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(mid), v.end());
    double hi = v[mid];
    if (v.size() % 2 == 1) {
        return hi;
    }
    double lo = *std::max_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(mid));
    return 0.5 * (lo + hi);
}

sentinel_preflight run_sentinel_preflight(candidate &sentinel, ref::SplitMix64 &rng,
                                          const session_config &cfg, int count)
{
    return run_sentinel_preflight(sentinel, rng, cfg, bench_env{}, count);
}

sentinel_preflight run_sentinel_preflight(candidate &sentinel, ref::SplitMix64 &rng,
                                          const session_config &cfg, const bench_env &e, int count)
{
    sentinel_preflight out;
    if (sentinel.m == 0) {
        sentinel.m = probe_after_pause(sentinel, rng, cfg, e);
    }
    // No reference frequency yet, so flag 2 is not decided here.
    reference none;
    std::vector<double> freq;
    std::vector<double> ns;
    for (int i = 0; i < count; ++i) {
        bool accepted = false;
        for (int t = 0; t <= cfg.max_reruns && !accepted; ++t) {
            batch b = build_and_time(sentinel, rng, cfg, e);
            b.flags = batch_flags(b, none, cfg.th);
            out.batches.push_back(b);
            if (b.flags == 0) {
                accepted = true;
                freq.push_back(b.frequency_hz);
                ns.push_back(b.ns_per_call());
            }
        }
        if (!accepted) {
            return out;
        }
    }
    out.ref.frequency_hz = median(freq);
    out.ref.sentinel_ns = median(ns);
    out.ref.sentinel_m = sentinel.m;
    // Flag 2 is skipped while the reference frequency is 0, so a session without one never
    // starts.
    out.ok = out.ref.frequency_hz > 0 && out.ref.sentinel_ns > 0;
    return out;
}

length_result run_length(std::uint64_t n, std::vector<candidate> &cands, candidate &sentinel,
                         const reference &ref, const session_config &cfg, ref::SplitMix64 &rng,
                         const std::function<void(const ledger_row &)> &ledger)
{
    return run_length(n, cands, sentinel, ref, cfg, rng, ledger, bench_env{});
}

length_result run_length(std::uint64_t n, std::vector<candidate> &cands, candidate &sentinel,
                         const reference &ref, const session_config &cfg, ref::SplitMix64 &rng,
                         const std::function<void(const ledger_row &)> &ledger, const bench_env &e)
{
    length_result res;
    res.n = n;
    // The probes run once per (session, N, candidate), before round 1, and are not data.
    for (auto &c : cands) {
        if (c.m == 0) {
            c.m = probe_after_pause(c, rng, cfg, e, [&](int doubling, const batch &b) {
                if (ledger) {
                    ledger(probe_row(n, c.id, doubling, b));
                }
            });
        }
    }
    res.cells.resize(cands.size());
    for (std::size_t i = 0; i < cands.size(); ++i) {
        res.cells[i].id = cands[i].id;
        res.cells[i].m = cands[i].m;
    }
    std::vector<bool> cell_missing(cands.size(), false);

    // Host load (flag 4) is measured over a window that ends with the round and lasts the longer
    // of the round and load_window_s (docs/prereg.md section 3). The history restarts with each
    // length, so the length opens with a spin of load_window_s after its first sample: every
    // round then has a sample at least that old. If none qualifies anyway, the round is flagged;
    // a shorter window is never used (the 10 ms tick counters cannot measure one).
    struct sample {
        std::uint64_t t;
        cpu_ticks c;
    };
    std::vector<sample> history{{e.now(), e.cpu()}};
    e.spin(cfg.load_window_s);
    auto window_start = [&](std::uint64_t t_end, std::uint64_t t_round_start) -> const sample * {
        double need_ns = cfg.load_window_s * 1e9;
        const sample *best = nullptr;
        for (const auto &s : history) {
            if (s.t <= t_round_start && ticks_to_ns(t_end - s.t) >= need_ns) {
                best = &s; // the latest sample that still gives a long enough window
            }
        }
        return best;
    };

    for (int r = 0; r < cfg.rounds && !res.all_missing; ++r) {
        // The candidates of this round: all of them, or with stop_missing those whose cell can
        // still be kept.
        std::vector<std::size_t> live;
        for (std::size_t i = 0; i < cands.size(); ++i) {
            if (!cfg.stop_missing || !cell_missing[i]) {
                live.push_back(i);
            }
        }
        if (cfg.stop_missing && live.empty()) {
            res.batches_not_run += (cfg.rounds - r) * static_cast<int>(cands.size());
            break;
        }
        bool round_ok = false;
        for (int rt = 0; rt <= cfg.max_reruns && !round_ok; ++rt) {
            if (rt > 0) {
                ++res.round_reruns;
                // The pause spins instead of sleeping: after a 1 s sleep the scheduler put the
                // thread back on an E-core at 1.08 GHz and took seconds to promote it, so every
                // batch of the re-run was flagged and every re-run paused again (the first A/A
                // run, results/dev/m1-aa-1). A spin keeps the P-core and its frequency.
                e.spin(cfg.round_pause_s);
            }
            std::uint64_t t_start = e.now();
            history.push_back({t_start, e.cpu()});
            unsigned round_flags = 0;

            // The opening sentinel batch. Its own batch flags are re-run like any batch, and flag
            // 6 is judged only on a batch-clean try.
            bool sentinel_ok = false;
            for (int bt = 0; bt <= cfg.max_reruns && !sentinel_ok; ++bt) {
                batch b = build_and_time(sentinel, rng, cfg, e);
                b.flags = batch_flags(b, ref, cfg.th);
                ++res.batches;
                sentinel_ok = (b.flags & kBatchFlags) == 0;
                if (sentinel_ok &&
                    sentinel_off(b.ns_per_call(), ref.sentinel_ns, cfg.th.sentinel_tol)) {
                    b.flags |= kFlagSentinel;
                    round_flags |= kFlagSentinel;
                }
                if (bt > 0) {
                    ++res.batch_reruns;
                }
                ledger({n, r, rt, "sentinel", bt, b, sentinel_ok});
            }
            if (!sentinel_ok) {
                // A sentinel still flagged after its re-runs has no clean time to judge, so the
                // round carries flag 6 and is re-run like any round with flag 6. §3's text lacks
                // this rule; deviation 4 records it (the harness has done it since 4d99c20).
                round_flags |= kFlagSentinel;
                ++res.sentinel_flagged_after_reruns;
            }

            std::vector<std::size_t> order = live;
            shuffle(order, rng);
            std::vector<double> got(cands.size(), 0.0);
            std::vector<bool> got_missing(cands.size(), false);
            for (std::size_t k : order) {
                bool accepted = false;
                for (int bt = 0; bt <= cfg.max_reruns && !accepted; ++bt) {
                    batch b = build_and_time(cands[k], rng, cfg, e);
                    b.flags = batch_flags(b, ref, cfg.th);
                    ++res.batches;
                    if (bt > 0) {
                        ++res.batch_reruns;
                    }
                    accepted = b.flags == 0;
                    if (accepted) {
                        got[k] = b.ns_per_call();
                    }
                    ledger({n, r, rt, cands[k].id, bt, b, accepted});
                }
                if (!accepted) {
                    got_missing[k] = true;
                    ++res.flagged_after_reruns;
                }
            }
            // Every round try runs the sentinel and every live candidate, so it adds
            // 1 + live.size() logical batches to void rule (b)'s count (deviation 4), whether it
            // is kept or not.
            res.logical_batches += 1 + static_cast<int>(live.size());
            res.batches_not_run += static_cast<int>(cands.size() - live.size());
            std::uint64_t t_end = e.now();
            cpu_ticks c_end = e.cpu();
            const sample *w = window_start(t_end, t_start);
            if (w == nullptr || host_load(w->c, c_end) > cfg.th.max_host_load) {
                round_flags |= kFlagHostLoad;
            }
            history.push_back({t_end, c_end});
            // A round flag also marks the sentinel's ledger row of this round try.
            if (round_flags != 0) {
                batch marker;
                marker.flags = round_flags;
                ledger({n, r, rt, "round", 0, marker, false});
                continue;
            }
            round_ok = true;
            for (std::size_t k : live) {
                if (got_missing[k]) {
                    cell_missing[k] = true;
                } else {
                    res.cells[k].ns.push_back(got[k]);
                }
            }
        }
        if (!round_ok) {
            res.all_missing = true;
        }
    }
    for (std::size_t k = 0; k < cands.size(); ++k) {
        cell &c = res.cells[k];
        c.missing = res.all_missing || cell_missing[k] ||
                    c.ns.size() != static_cast<std::size_t>(cfg.rounds);
        if (!c.missing) {
            c.T = median(c.ns);
        }
    }
    return res;
}

aa_summary summarise_aa(const std::vector<double> &a, std::uint64_t seed, double bound, int reps)
{
    aa_summary out;
    out.lengths = a.size();
    if (a.empty() || reps < 40) {
        return out; // pass stays false: no data, or too few resamples for a 95% interval
    }
    for (double v : a) {
        out.mean += v;
        out.mean_abs += std::fabs(v);
        out.max_abs = std::max(out.max_abs, std::fabs(v));
    }
    out.mean /= static_cast<double>(a.size());
    out.mean_abs /= static_cast<double>(a.size());
    ref::SplitMix64 bs(seed);
    std::vector<double> means, abs_means;
    means.reserve(static_cast<std::size_t>(reps));
    abs_means.reserve(static_cast<std::size_t>(reps));
    for (int b = 0; b < reps; ++b) {
        double sum = 0, sum_abs = 0;
        for (std::size_t i = 0; i < a.size(); ++i) {
            const double v = a[static_cast<std::size_t>(bs.below(a.size()))];
            sum += v;
            sum_abs += std::fabs(v);
        }
        means.push_back(sum / static_cast<double>(a.size()));
        abs_means.push_back(sum_abs / static_cast<double>(a.size()));
    }
    std::sort(means.begin(), means.end());
    std::sort(abs_means.begin(), abs_means.end());
    const std::size_t k = static_cast<std::size_t>(reps / 40);
    out.lo = means[k - 1];
    out.hi = means[static_cast<std::size_t>(reps) - k];
    out.abs_lo = abs_means[k - 1];
    out.abs_hi = abs_means[static_cast<std::size_t>(reps) - k];
    out.pass = out.lo >= -bound && out.hi <= bound && out.abs_hi <= bound;
    return out;
}

aa_coverage_result aa_coverage(const std::vector<std::uint64_t> &requested,
                               const std::vector<std::uint64_t> &present)
{
    auto band = [](std::uint64_t n) {
        return n < (1u << 8) ? 0 : n < (1u << 12) ? 1 : n < (1u << 16) ? 2 : 3;
    };
    std::size_t req[4] = {0, 0, 0, 0}, got[4] = {0, 0, 0, 0}, n_present = 0;
    for (std::uint64_t n : requested) {
        ++req[band(n)];
        if (std::find(present.begin(), present.end(), n) != present.end()) {
            ++got[band(n)];
            ++n_present;
        }
    }
    aa_coverage_result out;
    const std::size_t missing = requested.size() - n_present;
    if (n_present < 20) {
        out.why = std::to_string(n_present) + " lengths present, fewer than 20";
    } else if (10 * missing > requested.size()) {
        out.why = std::to_string(missing) + " of " + std::to_string(requested.size()) +
                  " lengths missing, more than 10%";
    } else {
        for (int b = 0; b < 4; ++b) {
            if (4 * (req[b] - got[b]) > req[b]) {
                out.why = std::to_string(req[b] - got[b]) + " of " + std::to_string(req[b]) +
                          " lengths missing in size band " + std::to_string(b) + ", more than 25%";
                return out;
            }
        }
        out.ok = true;
    }
    return out;
}

} // namespace fcp::bench
