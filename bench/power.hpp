// The battery and adapter reader of the benchmark harness, and the power row a session writes to
// power.tsv (docs/clock-diag-2.md; docs/prereg-deviations.md entry 5). macOS only. None needs
// privileges, and none is read inside a timed region: a session reads them between lengths.
#pragma once

#include <cstdint>
#include <limits>
#include <string>

namespace fcp::bench {

// A field that could not be read.
inline constexpr double kUnread = std::numeric_limits<double>::quiet_NaN();

// AppleSmartBattery's properties and its PowerTelemetryData, plus the external adapter's watts
// (IOPSCopyExternalPowerAdapterDetails). Missing keys read NaN; IOKit units as reported, except
// the battery temperature, which IOKit reports in hundredths of a degree. Only numeric fields are
// kept: AdapterDetails also holds the adapter's serial string, which is never read.
struct power_sample {
    double instant_amperage_ma = kUnread, amperage_ma = kUnread, voltage_mv = kUnread;
    double battery_temp_c = kUnread, external_connected = kUnread, is_charging = kUnread;
    double adapter_watts_ips = kUnread, adapter_watts_battery = kUnread;
    double system_load = kUnread, system_power_in = kUnread, battery_power = kUnread;
    double acc_system_load = kUnread, acc_count = kUnread, acc_system_energy = kUnread;
    double acc_system_power_in = kUnread, acc_battery_power = kUnread;
    double acc_adapter_eff_loss = kUnread;
    // The battery's own clock of its last update (UpdateTime, s), its state of charge and the
    // charger's state (ChargerData). fcp_clockdiag writes none of them.
    double update_time = kUnread, current_capacity = kUnread, fully_charged = kUnread;
    double charging_current = kUnread, not_charging_reason = kUnread;
    double charger_inhibit_reason = kUnread;
};
power_sample read_power();

// The process's thread count (proc_pidinfo PROC_PIDTASKINFO); -1 if unread. The harness's flags
// read process-wide counters, so a thread doing work during a timed batch would show in them.
// IOPSCopyExternalPowerAdapterDetails leaves one parked thread after its first call, so a session
// records 2 from its first battery read on; the thread does no work between battery reads.
int read_thread_count();

// The thermal pressure level (notify, kOSThermalNotificationPressureLevelName); NaN if unread.
double read_thermal_level();

// One battery read of a session: the gate's (the preflight's), one before each length, and the
// final one, as power.tsv records them.
struct power_row {
    int sample = 0;
    std::string kind; // gate, length_start or final
    int pos = 0;      // the length about to run; 0 for gate and final
    std::uint64_t n = 0;
    double t_us = kUnread;
    power_sample p;
    double thermal = kUnread;
    int threads = -1;
    double read_us = kUnread;
    static std::string header();
    std::string format() const;
};

} // namespace fcp::bench
