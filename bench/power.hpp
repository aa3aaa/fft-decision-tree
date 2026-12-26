// The battery and adapter reader of the benchmark harness, and the power row a session writes to
// power.tsv (docs/clock-diag-2.md; docs/prereg-deviations.md entry 5). macOS only. None needs
// privileges, and none is read inside a timed region: a session reads them between lengths.
#pragma once

#include "sysprobe.hpp"

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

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

// One battery read of a session: the gate's (the preflight's), one before each length, those
// during an E0 or T0 part (entry 17), and the final one, as power.tsv records them.
struct power_row {
    int sample = 0;
    std::string kind; // gate, length_start, length_retry (fcp_stageb), during (a part) or final
    int pos = 0;      // the length about to run, or running; 0 for gate and final
    std::uint64_t n = 0;
    double t_us = kUnread;
    power_sample p;
    double thermal = kUnread;
    int threads = -1;
    double read_us = kUnread;
    static std::string header();
    std::string format() const;
};

// ---- Deviation 5's battery rule (docs/prereg-deviations.md entry 5) ---------------------------

// The gate of docs/clock-diag-2.md's idle passes, fixed before any of its passes ran, and its
// band during a session. Every bound is inclusive.
struct battery_rule_values {
    double gate_min_ma = 0; // InstantAmperage at the preflight
    double gate_max_ma = 100;
    double during_lo_ma = -100; // InstantAmperage during a session
    double during_hi_ma = 100;
};
inline constexpr battery_rule_values kBatteryRule{};

// The preflight's battery check on one sample: ExternalConnected is 1, InstantAmperage is from
// gate_min_ma to gate_max_ma, and the battery is full or holding (FullyCharged is 1, or IsCharging
// is 0). InstantAmperage or ExternalConnected unread, or FullyCharged and IsCharging both unread,
// fails: a Mac with no battery reads them all unread. The detail shows the fields and the
// adapter's watts; the watts are recorded, not checked. ac_power checks the providing power
// source.
check battery_idle(const power_sample &p, const battery_rule_values &v = kBatteryRule);

// A read during a session is in condition when ExternalConnected is 1 and InstantAmperage is from
// during_lo_ma to during_hi_ma. An unread field is out of condition. The watts are not part of it.
bool battery_in_condition(const power_sample &p, const battery_rule_values &v = kBatteryRule);

// The report at a session's end on its reads: the one before each length (kind length_start, with
// its pos and n), those during a part (kind during, with its t_us) and the final one (kind final),
// in order. It never changes a session's result.
struct battery_report {
    int reads = 0;
    // Distinct battery updates: reads with the same UpdateTime are one update, and the first read
    // of each decides; a read with no UpdateTime counts on its own.
    int updates = 0;
    int updates_in = 0; // of them, in condition
    double share_in = kUnread;
    // One line per read out of condition, but one for each stretch of such reads during a part, and
    // one per change of the adapter's watts from the read before it (the gate's, the preflight's,
    // for the first), in order.
    std::vector<std::string> out_of_condition;
    std::vector<std::string> watts_changes;
};
battery_report summarise_battery(const power_sample &gate, const std::vector<power_row> &reads,
                                 const battery_rule_values &v = kBatteryRule);
// The report as printed: a "battery: ..." line, then the out-of-condition lines, then the watts
// changes.
std::vector<std::string> battery_report_lines(const battery_report &r);

} // namespace fcp::bench
