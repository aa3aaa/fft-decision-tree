#include "aa_config.hpp"

#include "power.hpp"

#include <cinttypes>
#include <cmath>
#include <cstdio>

namespace fcp::bench::aa {

namespace {

std::string num(double v)
{
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.10g", v);
    return buf;
}

std::string hex64(std::uint64_t v)
{
    char buf[24];
    std::snprintf(buf, sizeof buf, "0x%016" PRIx64, v);
    return buf;
}

} // namespace

key_values values_in_force(const session_config &cfg, const run_settings &run)
{
    key_values kv;
    auto add = [&](const std::string &k, const std::string &v) { kv.emplace_back(k, v); };
    add("frequency_tol", num(cfg.th.frequency_tol));
    add("sentinel_tol", num(cfg.th.sentinel_tol));
    add("max_csw", std::to_string(cfg.th.max_csw));
    add("max_host_load", num(cfg.th.max_host_load));
    add("rounds", std::to_string(cfg.rounds));
    add("max_reruns", std::to_string(cfg.max_reruns));
    // Deviation 4's pauses: bench_env has no sleep, and build_and_time and probe_after_pause fix
    // where each spin goes.
    add("batch_pause_s", num(cfg.batch_pause_s));
    add("batch_pause_kind", "spin");
    add("batch_pause_place", "untimed_then_pause_then_timed");
    add("probe_pause_s", num(cfg.probe_pause_s));
    add("probe_pause_place", "once_before_first_doubling");
    add("probe_min_ns", num(cfg.probe_min_ns));
    add("round_pause_s", num(cfg.round_pause_s) + " (spin)");
    add("load_window_s", num(cfg.load_window_s) + " (spin opens each length)");
    add("ref_batches", std::to_string(kRefBatches));
    add("ref_warm_s", num(kRefWarmS));
    add("ref_frequency_guard", num(kRefFrequencyHz / 1e9) + "e9 " + num(kRefFrequencyTol));
    add("sentinel_n", std::to_string(kSentinelN));
    // The rules deviation 4 records: a sentinel still flagged after its re-runs raises round
    // flag 6, and void rule (b) counts logical batches with the sentinel.
    add("flag6_extra_trigger", "1");
    add("void_b", "logical_batches_with_sentinel");
    add("seed", hex64(run.seed));
    add("bootstrap_seed", hex64(kBootstrapSeed));
    add("bootstrap_reps", std::to_string(kBootstrapReps));
    add("bound", num(kBound));
    // aa_coverage's thresholds and size bands, which it holds as integer rules.
    add("coverage_min_present", "20");
    add("coverage_max_missing", "0.10");
    add("coverage_max_band_missing", "0.25");
    add("bands", "8,256,4096,65536,1048576");
    add("max_load15", num(run.max_load15));
    add("lengths", std::to_string(run.lengths));
    add("lengths_sha256", run.lengths_sha256);
    // Deviation 5's battery rule (bench/power.hpp): the preflight's gate, and the band and reads
    // of the report at the end, which never changes the result.
    add("battery_gate",
        "AC Power, ExternalConnected 1, InstantAmperage " + num(kBatteryRule.gate_min_ma) + " to " +
            num(kBatteryRule.gate_max_ma) +
            " mA, FullyCharged 1 or IsCharging 0, InstantAmperage or ExternalConnected unread "
            "fails, FullyCharged and IsCharging both unread fails, adapter watts "
            "recorded not checked");
    add("battery_during", "ExternalConnected 1 and InstantAmperage " +
                              num(kBatteryRule.during_lo_ma) + " to " +
                              num(kBatteryRule.during_hi_ma) +
                              " mA, read before each length and at the end, one per UpdateTime, "
                              "listed with no threshold");
    add("deviation", "5"); // the latest docs/prereg-deviations.md entry this procedure follows
    return kv;
}

std::string values_line(const key_values &kv)
{
    std::string out = "values ";
    for (std::size_t i = 0; i < kv.size(); ++i) {
        out += (i == 0 ? "" : "; ") + kv[i].first + " " + kv[i].second;
    }
    return out;
}

bool ref_frequency_ok(double frequency_hz, double nominal_hz, double tol)
{
    return frequency_hz > 0 && !(std::fabs(frequency_hz / nominal_hz - 1) > tol);
}

} // namespace fcp::bench::aa
