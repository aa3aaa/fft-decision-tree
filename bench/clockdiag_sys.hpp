// fcp_clockdiag's system readers (bench/clockdiag_main.cpp only): battery and adapter power from
// IOKit, the thermal pressure level, the process's energy counters, one per-CPU tick sample, the
// CPU cluster map and a few sysctl strings. None needs privileges, and none is read inside a timed
// region: the session driver reads them between batches and units.
#pragma once

#include "clockdiag.hpp"

#include <cstdint>
#include <string>
#include <utility>

namespace fcp::bench::clockdiag::sys {

// AppleSmartBattery's properties and its PowerTelemetryData, plus the external adapter's watts
// (IOPSCopyExternalPowerAdapterDetails). Missing keys read NaN; IOKit units as reported, except
// the battery temperature, which IOKit reports in hundredths of a degree.
struct power_sample {
    double instant_amperage_ma = kNaN, amperage_ma = kNaN, voltage_mv = kNaN;
    double battery_temp_c = kNaN, external_connected = kNaN, is_charging = kNaN;
    double adapter_watts_ips = kNaN, adapter_watts_battery = kNaN;
    double system_load = kNaN, system_power_in = kNaN, battery_power = kNaN;
    double acc_system_load = kNaN, acc_count = kNaN, acc_system_energy = kNaN;
    double acc_system_power_in = kNaN, acc_battery_power = kNaN, acc_adapter_eff_loss = kNaN;
    // The battery's own clock of its last update (UpdateTime, s), its state of charge and the
    // charger's state (ChargerData), for fcp_clockdiag2; fcp_clockdiag writes none of them.
    double update_time = kNaN, current_capacity = kNaN, fully_charged = kNaN;
    double charging_current = kNaN, not_charging_reason = kNaN, charger_inhibit_reason = kNaN;
};
power_sample read_power();

// The process's thread count (proc_pidinfo PROC_PIDTASKINFO); -1 if unread. The harness's flags
// read process-wide counters, so a thread doing work during a timed batch would show in them.
// IOPSCopyExternalPowerAdapterDetails leaves one parked thread after its first call, so a pass
// records 2 from its gate read on; the thread does no work between battery reads.
int read_thread_count();

// The thermal pressure level (notify, kOSThermalNotificationPressureLevelName); NaN if unread.
double read_thermal_level();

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
