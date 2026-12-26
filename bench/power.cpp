#include "power.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/ps/IOPSKeys.h>
#include <IOKit/ps/IOPowerSources.h>
#include <libkern/OSThermalNotification.h>
#include <libproc.h>
#include <notify.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace fcp::bench {

namespace {

double number(CFTypeRef v)
{
    if (v == nullptr) {
        return kUnread;
    }
    if (CFGetTypeID(v) == CFBooleanGetTypeID()) {
        return CFBooleanGetValue(static_cast<CFBooleanRef>(v)) ? 1.0 : 0.0;
    }
    if (CFGetTypeID(v) != CFNumberGetTypeID()) {
        return kUnread;
    }
    if (CFNumberIsFloatType(static_cast<CFNumberRef>(v))) {
        double d = 0;
        CFNumberGetValue(static_cast<CFNumberRef>(v), kCFNumberDoubleType, &d);
        return d;
    }
    long long x = 0; // signed: IOKit stores InstantAmperage as a two's-complement 64-bit value
    CFNumberGetValue(static_cast<CFNumberRef>(v), kCFNumberLongLongType, &x);
    return static_cast<double>(x);
}

double dict_number(CFTypeRef dict, const char *key)
{
    if (dict == nullptr || CFGetTypeID(dict) != CFDictionaryGetTypeID()) {
        return kUnread;
    }
    CFStringRef k = CFStringCreateWithCString(kCFAllocatorDefault, key, kCFStringEncodingUTF8);
    const double v = number(CFDictionaryGetValue(static_cast<CFDictionaryRef>(dict), k));
    CFRelease(k);
    return v;
}

// NA for NaN, else fixed-point with the given decimals (clockdiag::fmt's rule, which power.tsv
// has always used).
std::string fmt(double v, int decimals)
{
    if (std::isnan(v)) {
        return "NA";
    }
    if (std::isinf(v)) {
        return v > 0 ? "inf" : "-inf";
    }
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", decimals, v);
    return buf;
}

} // namespace

power_sample read_power()
{
    power_sample p;
    io_service_t svc =
        IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSmartBattery"));
    if (svc != 0) {
        auto prop = [&](const char *key) -> CFTypeRef {
            CFStringRef k =
                CFStringCreateWithCString(kCFAllocatorDefault, key, kCFStringEncodingUTF8);
            CFTypeRef v = IORegistryEntryCreateCFProperty(svc, k, kCFAllocatorDefault, 0);
            CFRelease(k);
            return v;
        };
        auto read = [&](const char *key) {
            CFTypeRef v = prop(key);
            const double x = number(v);
            if (v != nullptr) {
                CFRelease(v);
            }
            return x;
        };
        p.instant_amperage_ma = read("InstantAmperage");
        p.amperage_ma = read("Amperage");
        p.voltage_mv = read("Voltage");
        p.battery_temp_c = read("Temperature") / 100.0;
        p.external_connected = read("ExternalConnected");
        p.is_charging = read("IsCharging");
        p.update_time = read("UpdateTime");
        p.current_capacity = read("CurrentCapacity");
        p.fully_charged = read("FullyCharged");
        if (CFTypeRef cd = prop("ChargerData")) {
            p.charging_current = dict_number(cd, "ChargingCurrent");
            p.not_charging_reason = dict_number(cd, "NotChargingReason");
            p.charger_inhibit_reason = dict_number(cd, "ChargerInhibitReason");
            CFRelease(cd);
        }
        if (CFTypeRef ad = prop("AdapterDetails")) {
            p.adapter_watts_battery = dict_number(ad, "Watts");
            CFRelease(ad);
        }
        if (CFTypeRef pt = prop("PowerTelemetryData")) {
            p.system_load = dict_number(pt, "SystemLoad");
            p.system_power_in = dict_number(pt, "SystemPowerIn");
            p.battery_power = dict_number(pt, "BatteryPower");
            p.acc_system_load = dict_number(pt, "AccumulatedSystemLoad");
            p.acc_count = dict_number(pt, "SystemLoadAccumulatorCount");
            p.acc_system_energy = dict_number(pt, "AccumulatedSystemEnergyConsumed");
            p.acc_system_power_in = dict_number(pt, "AccumulatedSystemPowerIn");
            p.acc_battery_power = dict_number(pt, "AccumulatedBatteryPower");
            p.acc_adapter_eff_loss = dict_number(pt, "AccumulatedAdapterEfficiencyLoss");
            CFRelease(pt);
        }
        IOObjectRelease(svc);
    }
    if (CFDictionaryRef ad = IOPSCopyExternalPowerAdapterDetails()) {
        p.adapter_watts_ips = dict_number(ad, kIOPSPowerAdapterWattsKey);
        CFRelease(ad);
    }
    return p;
}

int read_thread_count()
{
    proc_taskinfo ti{};
    const int got = proc_pidinfo(getpid(), PROC_PIDTASKINFO, 0, &ti, sizeof ti);
    return got == static_cast<int>(sizeof ti) ? ti.pti_threadnum : -1;
}

double read_thermal_level()
{
    static int token = -1;
    if (token < 0 && notify_register_check(kOSThermalNotificationPressureLevelName, &token) !=
                         NOTIFY_STATUS_OK) {
        token = -1;
        return kUnread;
    }
    std::uint64_t level = 0;
    if (notify_get_state(token, &level) != NOTIFY_STATUS_OK) {
        return kUnread;
    }
    return static_cast<double>(level);
}

std::string power_row::header()
{
    return "sample\tkind\tpos\tn\tt_us\tia_ma\tamperage_ma\tvoltage_mv\ttemp_c\texternal\t"
           "charging\tfully_charged\tcurrent_capacity\tcharging_current\tnot_charging_reason\t"
           "charger_inhibit_reason\tupdate_time\tadapter_w\tadapter_w_battery\tsystem_power_in\t"
           "system_load\tbattery_power\tthermal_level\tthreads\tread_us";
}

std::string power_row::format() const
{
    return std::to_string(sample) + "\t" + kind + "\t" + std::to_string(pos) + "\t" +
           (n == 0 ? std::string("NA") : std::to_string(n)) + "\t" + fmt(t_us, 1) + "\t" +
           fmt(p.instant_amperage_ma, 0) + "\t" + fmt(p.amperage_ma, 0) + "\t" +
           fmt(p.voltage_mv, 0) + "\t" + fmt(p.battery_temp_c, 2) + "\t" +
           fmt(p.external_connected, 0) + "\t" + fmt(p.is_charging, 0) + "\t" +
           fmt(p.fully_charged, 0) + "\t" + fmt(p.current_capacity, 0) + "\t" +
           fmt(p.charging_current, 0) + "\t" + fmt(p.not_charging_reason, 0) + "\t" +
           fmt(p.charger_inhibit_reason, 0) + "\t" + fmt(p.update_time, 0) + "\t" +
           fmt(p.adapter_watts_ips, 0) + "\t" + fmt(p.adapter_watts_battery, 0) + "\t" +
           fmt(p.system_power_in, 0) + "\t" + fmt(p.system_load, 0) + "\t" +
           fmt(p.battery_power, 0) + "\t" + fmt(thermal, 0) + "\t" + std::to_string(threads) +
           "\t" + fmt(read_us, 1);
}

// ---- Deviation 5's battery rule ----------------------------------------------------------------

namespace {

std::string watts(double w)
{
    return std::isnan(w) ? std::string("NA") : fmt(w, 0) + " W";
}

bool same_watts(double a, double b)
{
    return (std::isnan(a) && std::isnan(b)) || a == b;
}

std::string hours(const power_row &r)
{
    return fmt(r.t_us / 3.6e9, 2) + " h";
}

// "before n N (length P)" for a read before a length; "H h into the attempt" for one during a part;
// "after the last length" for the final read.
std::string where(const power_row &r)
{
    if (r.kind == "final") {
        return "after the last length";
    }
    if (r.kind == "during") {
        return hours(r) + " into the attempt";
    }
    return "before n " + std::to_string(r.n) + " (length " + std::to_string(r.pos) + ")";
}

// "InstantAmperage A mA, ExternalConnected E" of one read or of several, "A to B" where they
// differ.
std::string fields_of(const std::vector<const power_row *> &rows)
{
    auto range = [&](auto get) {
        double lo = kUnread, hi = kUnread;
        bool unread = false;
        for (const power_row *r : rows) {
            const double x = get(*r);
            unread = unread || std::isnan(x);
            lo = std::fmin(lo, x); // a NaN beside a number gives the number
            hi = std::fmax(hi, x);
        }
        const std::string s = lo < hi ? fmt(lo, 0) + " to " + fmt(hi, 0) : fmt(lo, 0);
        return s + (unread && !std::isnan(lo) ? " or NA" : "");
    };
    return "InstantAmperage " + range([](const power_row &r) { return r.p.instant_amperage_ma; }) +
           " mA, ExternalConnected " +
           range([](const power_row &r) { return r.p.external_connected; });
}

} // namespace

check battery_idle(const power_sample &p, const battery_rule_values &v)
{
    check c{"battery_idle", false, ""};
    const double ia = p.instant_amperage_ma;
    // Full or holding; NaN compares false, so both unread is neither.
    const bool full_or_holding = p.fully_charged == 1 || p.is_charging == 0;
    c.ok = !std::isnan(ia) && p.external_connected == 1 && ia >= v.gate_min_ma &&
           ia <= v.gate_max_ma && full_or_holding;
    c.detail = "InstantAmperage " + fmt(ia, 0) + " mA, ExternalConnected " +
               fmt(p.external_connected, 0) + ", FullyCharged " + fmt(p.fully_charged, 0) +
               ", IsCharging " + fmt(p.is_charging, 0) + ", CurrentCapacity " +
               fmt(p.current_capacity, 0) + ", adapter " +
               (std::isnan(p.adapter_watts_ips) ? std::string("NA W")
                                                : fmt(p.adapter_watts_ips, 0) + " W");
    return c;
}

bool battery_in_condition(const power_sample &p, const battery_rule_values &v)
{
    const double ia = p.instant_amperage_ma;
    return !std::isnan(ia) && p.external_connected == 1 && ia >= v.during_lo_ma &&
           ia <= v.during_hi_ma;
}

battery_report summarise_battery(const power_sample &gate, const std::vector<power_row> &reads,
                                 const battery_rule_values &v)
{
    battery_report r;
    r.reads = static_cast<int>(reads.size());
    std::vector<double> seen; // UpdateTimes already counted
    double prev_w = gate.adapter_watts_ips;
    std::vector<const power_row *> stretch; // reads during a part, one after another, all out
    auto close_stretch = [&] {
        if (stretch.size() == 1) {
            r.out_of_condition.push_back("battery out of condition " + where(*stretch.front()) +
                                         ": " + fields_of(stretch));
        } else if (!stretch.empty()) {
            r.out_of_condition.push_back("battery out of condition from " +
                                         hours(*stretch.front()) + " to " + where(*stretch.back()) +
                                         ", " + std::to_string(stretch.size()) +
                                         " reads: " + fields_of(stretch));
        }
        stretch.clear();
    };
    for (const power_row &row : reads) {
        const bool in = battery_in_condition(row.p, v);
        if (in || row.kind != "during") {
            close_stretch();
        }
        if (!in && row.kind == "during") {
            stretch.push_back(&row);
        } else if (!in) {
            r.out_of_condition.push_back("battery out of condition " + where(row) + ": " +
                                         fields_of({&row}));
        }
        const double w = row.p.adapter_watts_ips;
        if (!same_watts(prev_w, w)) {
            r.watts_changes.push_back("adapter watts changed " + where(row) + ": " + watts(prev_w) +
                                      " to " + watts(w));
        }
        prev_w = w;
        const double u = row.p.update_time;
        if (!std::isnan(u)) {
            if (std::find(seen.begin(), seen.end(), u) != seen.end()) {
                continue; // the first read of this update decided
            }
            seen.push_back(u);
        }
        ++r.updates;
        r.updates_in += in ? 1 : 0;
    }
    close_stretch();
    if (r.updates > 0) {
        r.share_in = static_cast<double>(r.updates_in) / r.updates;
    }
    return r;
}

std::vector<std::string> battery_report_lines(const battery_report &r)
{
    std::vector<std::string> out;
    out.push_back("battery: " + std::to_string(r.reads) + " reads, " + std::to_string(r.updates) +
                  " distinct updates, " + std::to_string(r.updates_in) + " in condition, share " +
                  (std::isnan(r.share_in) ? std::string("NA") : fmt(r.share_in, 4)) +
                  " (information; no threshold applies)");
    out.insert(out.end(), r.out_of_condition.begin(), r.out_of_condition.end());
    out.insert(out.end(), r.watts_changes.begin(), r.watts_changes.end());
    return out;
}

} // namespace fcp::bench
