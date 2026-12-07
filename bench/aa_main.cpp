// fcp_aa: the harness's A/A check on train lengths (M1's exit criterion "A/A CI within ±1%").
//
// For each length it times the planner's plan against its A/A twin, a second copy of the same
// plan with its own buffers at its own offsets that is never shared (docs/prereg.md §3), over 31
// shuffled rounds, and takes a_N = ln T(twin) - ln T(plan). The plan and the twin are
// exchangeable, so the mean of a_N is near zero however noisy the harness is; "A/A CI within
// ±1%" is read as a bound on the harness's precision. The check passes when all of these hold:
//   - coverage: at least 20 lengths present, at most 10% missing overall and at most 25% in any
//     size band (aa_coverage, the thresholds of the prereg's void rule (c));
//   - precision: the upper end of the 95% bootstrap interval of mean |a_N|, the A/A floor M_s of
//     docs/prereg.md section 5, is at most 0.01 (about 1%);
//   - bias: the 95% bootstrap interval of the mean of a_N lies inside ±0.01.
// This reading was fixed on 2026-11-27, before any A/A value had been observed (run 1 had every
// length missing, run 2 never passed its preflight).
//
// It runs the preflight first and refuses to start if any check fails, and it times only lengths
// the pre-registered table lets dev mode time (train, stress or unlisted): the defaults are the
// 7-smooth train lengths, the only ones M1's planner plans. Before the first sentinel batch it
// prints every value in force on one line beginning "values " and writes them to config.tsv. It
// also refuses to start, before any length is timed, if the preflight's reference frequency is
// more than 1% from 4.415 GHz (deviation 4's guard). At the end it prints void rule (b)'s share as
// deviation 4 defines it, as information: it is not part of the pass.
//
// Deviation 5: the preflight's battery check is battery_idle (bench/power.hpp), an idle battery on
// external power. With --out, power.tsv records the preflight's battery read, one read before each
// length (outside run_length, before the length's blob and probe) and one at the end. At the end
// fcp_aa prints the battery report: the distinct battery updates in condition, every read out of
// condition and every change of the adapter's watts. The report never changes the result.
//
// docs/prereg.md §3 (Memory and Unit), as M4 fixed them: every blob, the sentinel's included, is
// written once to a scratch directory (blob_dir, removed at the end) and read back from its file
// before each batch, so no blob stays in memory between batches. The plan's probe is in the ledger:
// one row per doubling, with round "probe", batch_try the doubling (m = 2^batch_try) and accepted
// 0. The twin takes the plan's m, so it has no probe of its own.
//
//     fcp_aa [--out DIR] [--max-n N] [--lengths a,b,...] [--seed S] [--max-load15 X]
#include "aa_config.hpp"
#include "fcp/planner.hpp"
#include "harness.hpp"
#include "lengths.hpp"
#include "plan_instance.hpp"
#include "power.hpp"
#include "rng.hpp"
#include "sysprobe.hpp"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::bench;
using namespace fcp::bench::aa;

void usage(const char *argv0)
{
    std::fprintf(stderr,
                 "usage: %s [--out DIR] [--max-n N] [--lengths a,b,...] [--seed S] "
                 "[--max-load15 X]\n",
                 argv0);
}

std::vector<std::uint64_t> parse_list(const char *s)
{
    std::vector<std::uint64_t> out;
    while (*s != '\0') {
        char *end = nullptr;
        out.push_back(std::strtoull(s, &end, 0));
        if (end == s) {
            return {};
        }
        s = *end == ',' ? end + 1 : end;
    }
    return out;
}

std::shared_ptr<const std::vector<std::uint8_t>> blob_for(std::uint64_t n)
{
    return std::make_shared<const std::vector<std::uint8_t>>(planner::plan_blob(n, false, false));
}

} // namespace

int main(int argc, char **argv)
{
    const auto t_origin = std::chrono::steady_clock::now(); // power.tsv's t_us counts from here
    std::string out_dir;
    std::uint64_t max_n = std::uint64_t{1} << 20;
    std::uint64_t seed = kDefaultSeed;
    std::vector<std::uint64_t> lengths;
    preflight_options popt;
    const char *home = std::getenv("HOME");
    popt.lock_path = std::string(home != nullptr ? home : "/tmp") + "/.fcp-bench.lock";
    for (int i = 1; i < argc; ++i) {
        const bool more = i + 1 < argc;
        if (std::strcmp(argv[i], "--out") == 0 && more) {
            out_dir = argv[++i];
        } else if (std::strcmp(argv[i], "--max-n") == 0 && more) {
            max_n = std::strtoull(argv[++i], nullptr, 0);
        } else if (std::strcmp(argv[i], "--lengths") == 0 && more) {
            lengths = parse_list(argv[++i]);
            if (lengths.empty()) {
                usage(argv[0]);
                return 2;
            }
        } else if (std::strcmp(argv[i], "--seed") == 0 && more) {
            seed = std::strtoull(argv[++i], nullptr, 0);
        } else if (std::strcmp(argv[i], "--max-load15") == 0 && more) {
            popt.max_load15 = std::strtod(argv[++i], nullptr);
        } else {
            usage(argv[0]);
            return 2;
        }
    }

    const length_table &table = length_table::builtin();
    if (lengths.empty()) {
        for (std::uint64_t n = 1; n <= max_n; ++n) {
            if (table.of(n) == split::train && planner::is_smooth7(n)) {
                lengths.push_back(n);
            }
        }
    }
    for (std::uint64_t n : lengths) {
        if (!table.dev_may_time(n) || !planner::is_smooth7(n)) {
            std::fprintf(stderr, "fcp_aa: refusing %" PRIu64 ": %s\n", n,
                         table.dev_may_time(n) ? "not 7-smooth (M1's planner)"
                                               : "a test length, which only eval mode times");
            return 2;
        }
    }
    if (table.of(kSentinelN) != split::train) {
        std::fprintf(stderr, "fcp_aa: the sentinel length is not a train length\n");
        return 2;
    }

    bool ok = true;
    power_sample gate; // the battery read of the preflight's check
    for (const auto &c : preflight(popt, &gate)) {
        std::printf("preflight %s %-22s %s\n", c.ok ? "ok  " : "FAIL", c.name.c_str(),
                    c.detail.c_str());
        ok = ok && c.ok;
    }
    if (!ok) {
        std::fprintf(stderr, "fcp_aa: preflight failed; nothing timed\n");
        return 1;
    }
    if (!set_interactive_qos()) {
        std::fprintf(stderr, "fcp_aa: could not set QOS_CLASS_USER_INTERACTIVE\n");
        return 1;
    }

    FILE *ledger = nullptr;
    FILE *summary = nullptr;
    FILE *config = nullptr;
    FILE *power = nullptr;
    if (!out_dir.empty()) {
        // One file at a time, stopping at the first that cannot be created. The files this run
        // created before it ("wx": new and empty) are closed and removed, so a refusal leaves
        // --out as it was: an earlier run's directory, with a ledger.tsv and a summary.tsv but no
        // config.tsv, gains no empty file.
        const char *const names[] = {"ledger.tsv", "summary.tsv", "config.tsv", "power.tsv"};
        FILE **const files[] = {&ledger, &summary, &config, &power};
        for (std::size_t i = 0; i < std::size(names); ++i) {
            const std::string path = out_dir + "/" + names[i];
            *files[i] = std::fopen(path.c_str(), "wx");
            if (*files[i] != nullptr) {
                continue;
            }
            const int err = errno;
            std::fprintf(stderr,
                         "fcp_aa: cannot create %s (%s; results are never overwritten); nothing "
                         "timed\n",
                         path.c_str(), std::strerror(err));
            for (std::size_t j = 0; j < i; ++j) {
                std::fclose(*files[j]);
                const std::string made = out_dir + "/" + names[j];
                if (std::remove(made.c_str()) != 0) {
                    std::fprintf(stderr, "fcp_aa: could not remove %s, which this run created\n",
                                 made.c_str());
                }
            }
            return 1;
        }
        // pause_us is the batch's spin as the clock measured it (0 for a round's marker row), and
        // layout its instance's allocations (plan_instance.hpp gives the format; NA on a marker
        // row). Both come after the earlier columns, which keep their positions.
        std::fprintf(ledger, "n\tround\tround_try\tid\tbatch_try\tm\tticks\tns_per_call\tcycles\t"
                             "pcycles\tinstructions\tcsw\tpageouts\tfrequency_hz\tflags\taccepted\t"
                             "pause_us\tlayout\n");
        std::fprintf(summary, "n\tm\tT_plan_ns\tT_twin_ns\ta\tmissing\tbatch_reruns\t"
                              "round_reruns\tbatches\n");
        std::fprintf(power, "%s\n", power_row::header().c_str());
    }
    // power.tsv's rows are written and flushed between lengths only, so none of its writes falls
    // inside a round.
    int power_samples = 0;
    std::vector<power_row> reads; // the reads before each length and the final one
    bool power_bad = false;       // a power.tsv write failed: reported, never a change of result
    auto write_power = [&](const power_row &r) {
        if (power != nullptr) {
            power_bad = std::fprintf(power, "%s\n", r.format().c_str()) < 0 || power_bad;
            power_bad = std::fflush(power) != 0 || power_bad;
        }
    };
    // Closes power.tsv and says on stderr if any of its writes failed. Every return after the
    // gate row calls it, the early ones included.
    auto close_power = [&] {
        if (power == nullptr) {
            return;
        }
        power_bad = std::ferror(power) != 0 || power_bad;
        power_bad = std::fclose(power) != 0 || power_bad;
        power = nullptr;
        if (power_bad) {
            std::fprintf(stderr,
                         "fcp_aa: a write to %s/power.tsv failed, so it is incomplete; "
                         "the A/A's result does not depend on it\n",
                         out_dir.c_str());
        }
    };
    {
        power_row g; // the preflight's read: its time is inside the preflight, so t_us is NA
        g.sample = power_samples++;
        g.kind = "gate";
        g.p = gate;
        g.threads = read_thread_count();
        write_power(g);
    }
    auto since_us = [&](std::chrono::steady_clock::time_point t) {
        return std::chrono::duration<double, std::micro>(t - t_origin).count();
    };
    auto read_battery = [&](const char *kind, int pos, std::uint64_t n) {
        power_row r;
        r.sample = power_samples++;
        r.kind = kind;
        r.pos = pos;
        r.n = n;
        r.t_us = since_us(std::chrono::steady_clock::now());
        r.p = read_power();
        r.thermal = read_thermal_level();
        r.threads = read_thread_count();
        r.read_us = since_us(std::chrono::steady_clock::now()) - r.t_us;
        write_power(r);
        reads.push_back(r);
    };
    auto write_row = [&](const ledger_row &r) {
        if (ledger == nullptr) {
            return;
        }
        const std::string round = r.round == kProbeRound ? "probe" : std::to_string(r.round);
        std::fprintf(
            ledger,
            "%" PRIu64 "\t%s\t%d\t%s\t%d\t%" PRIu64 "\t%" PRIu64 "\t%.3f\t%" PRIu64 "\t%" PRIu64
            "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%.0f\t%u\t%d\t%.3f\t%s\n",
            r.n, round.c_str(), r.round_try, r.id.c_str(), r.batch_try, r.b.m, r.b.ticks,
            r.b.m != 0 ? r.b.ns_per_call() : 0.0, r.b.cycles, r.b.pcycles, r.b.instructions,
            r.b.csw, r.b.pageouts, r.b.frequency_hz, r.b.flags, r.accepted ? 1 : 0, r.b.pause_us,
            r.b.layout.empty() ? "NA" : r.b.layout.c_str());
    };

    std::printf("seed 0x%016" PRIx64 "  lengths %zu  sentinel %" PRIu64 "  lengths table %s\n",
                seed, lengths.size(), kSentinelN, std::string(builtin_lengths_sha256()).c_str());
    session_config cfg;
    // Every value in force, before the first sentinel batch (docs/prereg.md §3: every start
    // record prints them).
    run_settings run;
    run.seed = seed;
    run.max_load15 = popt.max_load15;
    run.lengths = lengths.size();
    run.lengths_sha256 = std::string(builtin_lengths_sha256());
    const key_values values = values_in_force(cfg, run);
    std::printf("%s\n", values_line(values).c_str());
    std::fflush(stdout);
    if (config != nullptr) {
        std::fprintf(config, "key\tvalue\n");
        for (const auto &kv : values) {
            std::fprintf(config, "%s\t%s\n", kv.first.c_str(), kv.second.c_str());
        }
        // config.tsv is the file record of the values in force: if it is not whole, nothing is
        // timed. fclose is where the buffered lines reach the disk.
        const bool bad = std::ferror(config) != 0;
        if (std::fclose(config) != 0 || bad) {
            std::fprintf(stderr, "fcp_aa: cannot write %s/config.tsv; nothing timed\n",
                         out_dir.c_str());
            close_power();
            return 1;
        }
    }
    ref::SplitMix64 rng(seed);
    // The spin before the preflight's sentinel batches stays here, outside
    // run_sentinel_preflight, so fcp_clockdiag's std reference, which spins first itself, gets
    // no second one.
    // Scratch files for the blobs, removed when main returns. A file is read back before each
    // batch.
    std::unique_ptr<blob_dir> blobs;
    candidate sentinel;
    try {
        blobs = std::make_unique<blob_dir>();
        const auto sb = blob_for(kSentinelN);
        sentinel = candidate{"sentinel",
                             plan_file_factory(blobs->write("sentinel.blob", *sb), sb->size()), 0};
    } catch (const std::exception &ex) {
        std::fprintf(stderr, "fcp_aa: %s; nothing timed\n", ex.what());
        close_power();
        return 1;
    }
    warm_up(kRefWarmS);
    const sentinel_preflight sp = run_sentinel_preflight(sentinel, rng, cfg, kRefBatches);
    if (!sp.ok) {
        std::fprintf(stderr, "fcp_aa: a sentinel batch stayed flagged in the preflight\n");
        close_power();
        return 1;
    }
    std::printf("sentinel m %" PRIu64 "  %.1f ns/call  %.3f GHz\n", sp.ref.sentinel_m,
                sp.ref.sentinel_ns, sp.ref.frequency_hz / 1e9);
    if (!ref_frequency_ok(sp.ref.frequency_hz)) {
        std::fprintf(stderr,
                     "fcp_aa: the preflight's reference frequency, %.4f GHz, is more than %.0f%% "
                     "from %.3f GHz (deviation 4's guard); no length timed\n",
                     sp.ref.frequency_hz / 1e9, kRefFrequencyTol * 100, kRefFrequencyHz / 1e9);
        close_power();
        return 1;
    }

    shuffle(lengths, rng);
    std::vector<double> a;
    std::vector<std::uint64_t> a_n;
    int missing = 0;
    long logical = 0, still_flagged = 0; // void rule (b), over every length
    int pos = 0;
    for (std::uint64_t n : lengths) {
        read_battery("length_start", ++pos, n);
        std::string path;
        std::uint64_t size = 0;
        try {
            const auto blob = blob_for(n); // freed once written: the batches read the file
            path = blobs->write(std::to_string(n) + ".blob", *blob);
            size = blob->size();
        } catch (const std::exception &ex) {
            std::fprintf(stderr, "fcp_aa: %s; the run stops before n = %" PRIu64 "\n", ex.what(),
                         n);
            close_power();
            return 1;
        }
        candidate plan{"plan", plan_file_factory(path, size), 0};
        plan.m = probe_after_pause(plan, rng, cfg, bench_env{}, [&](int doubling, const batch &b) {
            write_row(probe_row(n, plan.id, doubling, b));
        });
        // The twin uses the plan's m (docs/prereg.md §3, Unit).
        std::vector<candidate> cands{plan,
                                     candidate{"twin", plan_file_factory(path, size), plan.m}};
        const length_result r = run_length(n, cands, sentinel, sp.ref, cfg, rng, write_row);
        logical += r.logical_batches;
        still_flagged += r.flagged_after_reruns + r.sentinel_flagged_after_reruns;
        const cell &p = r.cells[0];
        const cell &t = r.cells[1];
        const bool miss = p.missing || t.missing;
        double an = 0;
        if (miss) {
            ++missing;
        } else {
            an = std::log(t.T) - std::log(p.T);
            a.push_back(an);
            a_n.push_back(n);
        }
        std::printf("n %8" PRIu64 "  m %6" PRIu64 "  plan %12.1f ns  twin %12.1f ns  a %+.4f%s  "
                    "reruns %d/%d\n",
                    n, plan.m, p.T, t.T, an, miss ? "  MISSING" : "", r.batch_reruns,
                    r.round_reruns);
        std::fflush(stdout);
        if (summary != nullptr) {
            std::fprintf(summary, "%" PRIu64 "\t%" PRIu64 "\t%.3f\t%.3f\t%.6f\t%d\t%d\t%d\t%d\n", n,
                         plan.m, p.T, t.T, an, miss ? 1 : 0, r.batch_reruns, r.round_reruns,
                         r.batches);
        }
    }

    read_battery("final", 0, 0);
    close_power();
    for (const std::string &line : battery_report_lines(summarise_battery(gate, reads))) {
        std::printf("%s\n", line.c_str());
    }

    // Void rule (b)'s share as deviation 4 defines it: logical batches, the sentinel included,
    // still flagged after their re-runs. The A/A pass rule fixed on 27 Nov does not use it.
    char void_b[32];
    if (logical > 0) {
        std::snprintf(void_b, sizeof void_b, "%.6f",
                      static_cast<double>(still_flagged) / static_cast<double>(logical));
    } else {
        std::snprintf(void_b, sizeof void_b, "NA");
    }
    std::printf("void (b): %ld of %ld logical batches still flagged after their re-runs, share %s "
                "(information; not part of the A/A pass)\n",
                still_flagged, logical, void_b);
    const aa_coverage_result cov = aa_coverage(lengths, a_n);
    if (!cov.ok) {
        std::printf("A/A coverage: %s\n", cov.why.c_str());
    }
    if (a.empty()) {
        std::printf("A/A: every length missing\n");
        if (summary != nullptr) {
            std::fprintf(summary, "# every length missing\tFAIL\tvoid_b\t%s\n", void_b);
            std::fclose(summary);
        }
        return 1;
    }
    const aa_summary st = summarise_aa(a, kBootstrapSeed, kBound, kBootstrapReps);
    const double mean = st.mean, lo = st.lo, hi = st.hi, floor_m = st.mean_abs, worst = st.max_abs;
    const bool pass = st.pass && cov.ok;
    std::printf("A/A over %zu lengths (%d missing): mean a %+.5f, 95%% CI [%+.5f, %+.5f], "
                "mean |a| %.5f, 95%% CI [%.5f, %.5f], max |a| %.5f, coverage %s: %s "
                "(bound %.2f)\n",
                a.size(), missing, mean, lo, hi, floor_m, st.abs_lo, st.abs_hi, worst,
                cov.ok ? "ok" : "FAIL", pass ? "PASS" : "FAIL", kBound);
    if (summary != nullptr) {
        std::fprintf(summary,
                     "# mean_a\t%.6f\tci_lo\t%.6f\tci_hi\t%.6f\tmean_abs_a\t%.6f\t"
                     "abs_ci_lo\t%.6f\tabs_ci_hi\t%.6f\tmax_abs_a\t%.6f\tmissing\t%d\t"
                     "coverage\t%s\t%s\tvoid_b\t%s\n",
                     mean, lo, hi, floor_m, st.abs_lo, st.abs_hi, worst, missing,
                     cov.ok ? "ok" : "FAIL", pass ? "PASS" : "FAIL", void_b);
        std::fclose(summary);
    }
    if (ledger != nullptr) {
        std::fclose(ledger);
    }
    return pass ? 0 : 1;
}
