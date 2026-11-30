// System probes for the benchmark harness (docs/plan.md §4, docs/prereg.md §3): the counters the
// per-batch and per-round flags read, and the preflight checks. macOS only. Nothing here times a
// transform.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace fcp::bench {

// Process-wide counters at one instant. The harness's work runs on one thread. Its battery reader
// (bench/power.hpp) leaves one parked thread after its first call, which does no work between
// reads, so the process's counts are the bench thread's.
struct counters {
    std::uint64_t cycles = 0;       // ri_cycles: all cores
    std::uint64_t pcycles = 0;      // ri_pcycles: P-cores only
    std::uint64_t instructions = 0; // ri_instructions
    std::uint64_t csw = 0;          // task context switches (TASK_EVENTS_INFO)
    std::uint64_t pageouts = 0;     // host pageouts (HOST_VM_INFO64)
    bool ok = false;                // every read above succeeded
};
counters read_counters();

// Busy and total ticks summed over every CPU (host_processor_info, 10 ms ticks), and the
// calling thread's own CPU time (thread_info), read together.
struct cpu_ticks {
    std::uint64_t busy = 0; // user + system + nice
    std::uint64_t total = 0;
    unsigned ncpu = 0;
    std::uint64_t thread_ns = 0; // the calling thread's user + system time
    bool ok = false;             // every read above succeeded
};
cpu_ticks read_cpu_ticks();

// Pins the calling thread to QOS_CLASS_USER_INTERACTIVE. Without it the bench thread ran on the
// E-cores at 2.2 GHz (docs/plan.md §4). Returns false on failure.
bool set_interactive_qos();

struct check {
    std::string name;
    bool ok = false;
    std::string detail;
};

struct preflight_options {
    double max_load15 = 1.0;       // 15-minute load average; the final value is fixed at model-v1
    double pageout_window_s = 2.0; // no pageouts may happen in this window
    std::string lock_path;         // bench lock file that the fuzz launcher respects
};

struct power_sample; // bench/power.hpp

// The preflight of docs/plan.md §4 (without the prereg's plan-hash check, which needs the
// planners): AC power and an idle battery (deviation 5's battery_idle, in place of a battery that
// is not draining), Low Power Mode off, thermal pressure nominal, no pageouts, no fuzz processes,
// the load average, and the bench lock. The lock stays held until the process exits. When battery
// is given, it receives the sample the battery check read.
std::vector<check> preflight(const preflight_options &opt, power_sample *battery = nullptr);

} // namespace fcp::bench
