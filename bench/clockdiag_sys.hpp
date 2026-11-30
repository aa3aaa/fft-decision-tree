// fcp_clockdiag's system readers (bench/clockdiag_main.cpp only): the process's energy counters,
// one per-CPU tick sample, the CPU cluster map and a few sysctl strings, with the battery,
// adapter and thermal readers of bench/power.hpp. None needs privileges, and none is read inside
// a timed region: the session driver reads them between batches and units.
#pragma once

#include "clockdiag.hpp"
#include "power.hpp"

#include <cstdint>
#include <string>
#include <utility>

namespace fcp::bench::clockdiag::sys {

// The battery and adapter reader, the thread count and the thermal level moved into the bench
// library (bench/power.hpp, deviation 5), unchanged, so that fcp_aa reads them too.
using fcp::bench::power_sample;
using fcp::bench::read_power;
using fcp::bench::read_thermal_level;
using fcp::bench::read_thread_count;

// ri_energy_nj and ri_penergy_nj (proc_pid_rusage, RUSAGE_INFO_V6).
energy_sample read_energy();

// One host_processor_info call: the aggregate exactly as read_cpu_ticks computes it, with the
// calling thread's CPU time, and the per-CPU busy and total ticks.
cpu_sample read_cpu_sample();

// read_cpu_sample against read_cpu_ticks, read back to back: the same CPU count, per-CPU sums
// equal to the aggregate, and busy and total within two ticks per CPU. detail says what differed.
struct reader_check {
    bool ok = false;
    std::string detail;
};
reader_check check_cpu_reader();

// 'E' or 'P' per logical CPU: from IODeviceTree:/cpus (cluster-type by logical-cpu-id), or else
// from hw.perflevel1/0.logicalcpu with the E-cores first.
struct cluster_map_result {
    std::string map;
    std::string source; // devicetree, perflevel or none
};
cluster_map_result cpu_cluster_map();

struct sys_info {
    std::string macos_version, macos_build, hw_model, cpu_brand;
    int p_cores = -1, e_cores = -1;
};
sys_info sysinfo();

// Fills the measurement fields of a context row; deltas are against the previous call.
class context_sampler {
  public:
    explicit context_sampler(std::string cluster_map) : map_(std::move(cluster_map)) {}
    void fill(context_row &r);

  private:
    std::string map_;
    bool have_prev_ = false;
    cpu_sample prev_cpu_;
    std::uint64_t prev_pageouts_ = 0;
    double prev_acc_load_ = kNaN, prev_acc_count_ = kNaN;
};

} // namespace fcp::bench::clockdiag::sys
