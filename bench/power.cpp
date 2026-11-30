#include "power.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/ps/IOPSKeys.h>
#include <IOKit/ps/IOPowerSources.h>
#include <libkern/OSThermalNotification.h>
#include <libproc.h>
#include <notify.h>
#include <unistd.h>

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

// Stubs: the interface of deviation 5's rule, before its tests.
check battery_idle(const power_sample &, const battery_rule_values &)
{
    return check{"battery_idle", false, ""};
}

bool battery_in_condition(const power_sample &, const battery_rule_values &)
{
    return false;
}

battery_report summarise_battery(const power_sample &, const std::vector<power_row> &,
                                 const battery_rule_values &)
{
    return {};
}

std::vector<std::string> battery_report_lines(const battery_report &)
{
    return {};
}

} // namespace fcp::bench
