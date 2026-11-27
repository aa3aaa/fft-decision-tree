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
// 7-smooth train lengths, the only ones M1's planner plans.
//
//     fcp_aa [--out DIR] [--max-n N] [--lengths a,b,...] [--seed S] [--max-load15 X]
#include "fcp/planner.hpp"
#include "harness.hpp"
#include "lengths.hpp"
#include "plan_instance.hpp"
#include "rng.hpp"
#include "sysprobe.hpp"

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::bench;

constexpr std::uint64_t kDefaultSeed = 0x4643504141545731ULL;   // 'FCPAATW1'
constexpr std::uint64_t kBootstrapSeed = 0x4643504141425331ULL; // 'FCPAABS1'
constexpr std::uint64_t kSentinelN = 1024;                      // a train length
constexpr double kBound = 0.01;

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
    for (const auto &c : preflight(popt)) {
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
    if (!out_dir.empty()) {
        ledger = std::fopen((out_dir + "/ledger.tsv").c_str(), "wx");
        summary = std::fopen((out_dir + "/summary.tsv").c_str(), "wx");
        if (ledger == nullptr || summary == nullptr) {
            std::fprintf(stderr,
                         "fcp_aa: cannot create %s/ledger.tsv and summary.tsv (they may "
                         "exist already; results are never overwritten)\n",
                         out_dir.c_str());
            return 1;
        }
        std::fprintf(ledger,
                     "n\tround\tround_try\tid\tbatch_try\tm\tticks\tns_per_call\tcycles\t"
                     "pcycles\tinstructions\tcsw\tpageouts\tfrequency_hz\tflags\taccepted\n");
        std::fprintf(summary, "n\tm\tT_plan_ns\tT_twin_ns\ta\tmissing\tbatch_reruns\t"
                              "round_reruns\tbatches\n");
    }
    auto write_row = [&](const ledger_row &r) {
        if (ledger == nullptr) {
            return;
        }
        std::fprintf(ledger,
                     "%" PRIu64 "\t%d\t%d\t%s\t%d\t%" PRIu64 "\t%" PRIu64 "\t%.3f\t%" PRIu64
                     "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%.0f\t%u\t%d\n",
                     r.n, r.round, r.round_try, r.id.c_str(), r.batch_try, r.b.m, r.b.ticks,
                     r.b.m != 0 ? r.b.ns_per_call() : 0.0, r.b.cycles, r.b.pcycles,
                     r.b.instructions, r.b.csw, r.b.pageouts, r.b.frequency_hz, r.b.flags,
                     r.accepted ? 1 : 0);
    };

    std::printf("seed 0x%016" PRIx64 "  lengths %zu  sentinel %" PRIu64 "  lengths table %s\n",
                seed, lengths.size(), kSentinelN, std::string(builtin_lengths_sha256()).c_str());
    ref::SplitMix64 rng(seed);
    session_config cfg;
    warm_up(0.3);
    candidate sentinel{"sentinel", plan_factory(blob_for(kSentinelN)), 0};
    const sentinel_preflight sp = run_sentinel_preflight(sentinel, rng, cfg);
    if (!sp.ok) {
        std::fprintf(stderr, "fcp_aa: a sentinel batch stayed flagged in the preflight\n");
        return 1;
    }
    std::printf("sentinel m %" PRIu64 "  %.1f ns/call  %.3f GHz\n", sp.ref.sentinel_m,
                sp.ref.sentinel_ns, sp.ref.frequency_hz / 1e9);

    shuffle(lengths, rng);
    std::vector<double> a;
    std::vector<std::uint64_t> a_n;
    int missing = 0;
    for (std::uint64_t n : lengths) {
        auto blob = blob_for(n);
        candidate plan{"plan", plan_factory(blob), 0};
        {
            instance inst = plan.make(rng);
            inst.run(inst.ctx);
            plan.m = probe_m(inst);
            inst.release();
        }
        // The twin uses the plan's m (docs/prereg.md §3, Unit).
        std::vector<candidate> cands{plan, candidate{"twin", plan_factory(blob), plan.m}};
        const length_result r = run_length(n, cands, sentinel, sp.ref, cfg, rng, write_row);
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

    const aa_coverage_result cov = aa_coverage(lengths, a_n);
    if (!cov.ok) {
        std::printf("A/A coverage: %s\n", cov.why.c_str());
    }
    if (a.empty()) {
        std::printf("A/A: every length missing\n");
        if (summary != nullptr) {
            std::fprintf(summary, "# every length missing\tFAIL\n");
            std::fclose(summary);
        }
        return 1;
    }
    const aa_summary st = summarise_aa(a, kBootstrapSeed, kBound);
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
                     "coverage\t%s\t%s\n",
                     mean, lo, hi, floor_m, st.abs_lo, st.abs_hi, worst, missing,
                     cov.ok ? "ok" : "FAIL", pass ? "PASS" : "FAIL");
        std::fclose(summary);
    }
    if (ledger != nullptr) {
        std::fclose(ledger);
    }
    return pass ? 0 : 1;
}
