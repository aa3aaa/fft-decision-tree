#include "clockdiag_sys.hpp"

#include "sysprobe.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/ps/IOPSKeys.h>
#include <IOKit/ps/IOPowerSources.h>
#include <libkern/OSThermalNotification.h>
#include <libproc.h>
#include <mach/mach.h>
#include <notify.h>
#include <pthread.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include <cmath>
#include <cstdlib>
#include <map>
#include <vector>

namespace fcp::bench::clockdiag::sys {

namespace {

double number(CFTypeRef v)
{
    if (v == nullptr) {
        return kNaN;
    }
    if (CFGetTypeID(v) == CFBooleanGetTypeID()) {
        return CFBooleanGetValue(static_cast<CFBooleanRef>(v)) ? 1.0 : 0.0;
    }
    if (CFGetTypeID(v) != CFNumberGetTypeID()) {
        return kNaN;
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
        return kNaN;
    }
    CFStringRef k = CFStringCreateWithCString(kCFAllocatorDefault, key, kCFStringEncodingUTF8);
    const double v = number(CFDictionaryGetValue(static_cast<CFDictionaryRef>(dict), k));
    CFRelease(k);
    return v;
}

std::string sysctl_string(const char *name)
{
    std::size_t len = 0;
    if (sysctlbyname(name, nullptr, &len, nullptr, 0) != 0 || len == 0) {
        return "NA";
    }
    std::vector<char> buf(len + 1, '\0');
    if (sysctlbyname(name, buf.data(), &len, nullptr, 0) != 0) {
        return "NA";
    }
    return std::string(buf.data());
}

int sysctl_int(const char *name)
{
    int v = -1;
    std::size_t len = sizeof v;
    return sysctlbyname(name, &v, &len, nullptr, 0) == 0 ? v : -1;
}

// The first byte of a CFData, or the value of a CFNumber; -1 if neither.
long long data_or_number(CFTypeRef v, bool as_char)
{
    if (v == nullptr) {
        return -1;
    }
    if (CFGetTypeID(v) == CFDataGetTypeID()) {
        CFDataRef d = static_cast<CFDataRef>(v);
        const CFIndex n = CFDataGetLength(d);
        const UInt8 *p = CFDataGetBytePtr(d);
        if (n <= 0 || p == nullptr) {
            return -1;
        }
        if (as_char) {
            return p[0];
        }
        unsigned long long x = 0; // little-endian, up to 8 bytes
        for (CFIndex i = n < 8 ? n - 1 : 7; i >= 0; --i) {
            x = (x << 8) | p[i];
        }
        return static_cast<long long>(x);
    }
    if (CFGetTypeID(v) == CFNumberGetTypeID()) {
        long long x = 0;
        CFNumberGetValue(static_cast<CFNumberRef>(v), kCFNumberLongLongType, &x);
        return x;
    }
    return -1;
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
        return kNaN;
    }
    std::uint64_t level = 0;
    if (notify_get_state(token, &level) != NOTIFY_STATUS_OK) {
        return kNaN;
    }
    return static_cast<double>(level);
}

energy_sample read_energy()
{
    rusage_info_v6 ru{};
    energy_sample e;
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V6, reinterpret_cast<rusage_info_t *>(&ru)) == 0) {
        e.nj = static_cast<double>(ru.ri_energy_nj);
        e.pnj = static_cast<double>(ru.ri_penergy_nj);
        e.ok = true;
    }
    return e;
}

cpu_sample read_cpu_sample()
{
    cpu_sample s;
    natural_t ncpu = 0;
    processor_info_array_t info = nullptr;
    mach_msg_type_number_t ninfo = 0;
    if (host_processor_info(mach_host_self(), PROCESSOR_CPU_LOAD_INFO, &ncpu, &info, &ninfo) !=
        KERN_SUCCESS) {
        return s;
    }
    auto *load = reinterpret_cast<processor_cpu_load_info_t>(info);
    for (natural_t i = 0; i < ncpu; ++i) {
        const unsigned int *tk = load[i].cpu_ticks;
        const std::uint64_t busy =
            std::uint64_t{tk[CPU_STATE_USER]} + tk[CPU_STATE_SYSTEM] + tk[CPU_STATE_NICE];
        const std::uint64_t total = busy + tk[CPU_STATE_IDLE];
        s.agg.busy += busy;
        s.agg.total += total;
        s.busy.push_back(busy);
        s.total.push_back(total);
    }
    s.agg.ncpu = ncpu;
    vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(info),
                  static_cast<vm_size_t>(ninfo) * sizeof(integer_t));
    thread_basic_info_data_t tb{};
    mach_msg_type_number_t tn = THREAD_BASIC_INFO_COUNT;
    if (thread_info(pthread_mach_thread_np(pthread_self()), THREAD_BASIC_INFO,
                    reinterpret_cast<thread_info_t>(&tb), &tn) == KERN_SUCCESS) {
        auto us = [](const time_value_t &v) {
            return static_cast<std::uint64_t>(v.seconds) * 1000000u +
                   static_cast<std::uint64_t>(v.microseconds);
        };
        s.agg.thread_ns = (us(tb.user_time) + us(tb.system_time)) * 1000u;
        s.agg.ok = ncpu > 0;
    }
    return s;
}

reader_check check_cpu_reader()
{
    reader_check r;
    const cpu_sample a = read_cpu_sample();
    const cpu_ticks b = read_cpu_ticks();
    std::uint64_t sum_busy = 0, sum_total = 0;
    for (std::size_t i = 0; i < a.busy.size(); ++i) {
        sum_busy += a.busy[i];
        sum_total += a.total[i];
    }
    auto diff = [](std::uint64_t x, std::uint64_t y) { return x > y ? x - y : y - x; };
    const std::uint64_t db = diff(a.agg.busy, b.busy), dt = diff(a.agg.total, b.total);
    const std::uint64_t slack = 2u * b.ncpu;
    r.ok = a.agg.ok && b.ok && a.agg.ncpu == b.ncpu && a.busy.size() == b.ncpu &&
           sum_busy == a.agg.busy && sum_total == a.agg.total && db <= slack && dt <= slack;
    r.detail = std::string(r.ok ? "ok" : "MISMATCH") + " ncpu " + std::to_string(a.agg.ncpu) + "/" +
               std::to_string(b.ncpu) + " dbusy " + std::to_string(db) + " dtotal " +
               std::to_string(dt);
    return r;
}

cluster_map_result cpu_cluster_map()
{
    cluster_map_result r;
    r.source = "none";
    io_registry_entry_t cpus = IORegistryEntryFromPath(kIOMainPortDefault, "IODeviceTree:/cpus");
    if (cpus != 0) {
        io_iterator_t it = 0;
        std::map<long long, char> by_id;
        bool bad = false;
        if (IORegistryEntryGetChildIterator(cpus, kIODeviceTreePlane, &it) == KERN_SUCCESS) {
            io_registry_entry_t child = 0;
            while ((child = IOIteratorNext(it)) != 0) {
                CFTypeRef ct = IORegistryEntryCreateCFProperty(child, CFSTR("cluster-type"),
                                                               kCFAllocatorDefault, 0);
                CFTypeRef id = IORegistryEntryCreateCFProperty(child, CFSTR("logical-cpu-id"),
                                                               kCFAllocatorDefault, 0);
                const long long c = data_or_number(ct, true);
                const long long n = data_or_number(id, false);
                if ((c == 'E' || c == 'P') && n >= 0 && by_id.count(n) == 0) {
                    by_id[n] = static_cast<char>(c);
                } else if (ct != nullptr || id != nullptr) {
                    bad = true;
                }
                if (ct != nullptr) {
                    CFRelease(ct);
                }
                if (id != nullptr) {
                    CFRelease(id);
                }
                IOObjectRelease(child);
            }
            IOObjectRelease(it);
        }
        IOObjectRelease(cpus);
        const int ncpu = static_cast<int>(read_cpu_sample().busy.size());
        bool dense = !bad && !by_id.empty() && static_cast<int>(by_id.size()) == ncpu;
        for (long long i = 0; dense && i < ncpu; ++i) {
            dense = by_id.count(i) == 1;
        }
        if (dense) {
            for (const auto &kv : by_id) {
                r.map += kv.second;
            }
            r.source = "devicetree";
            return r;
        }
    }
    const int p = sysctl_int("hw.perflevel0.logicalcpu");
    const int e = sysctl_int("hw.perflevel1.logicalcpu");
    if (p > 0 && e >= 0) {
        r.map = std::string(static_cast<std::size_t>(e), 'E') +
                std::string(static_cast<std::size_t>(p), 'P');
        r.source = "perflevel";
    }
    return r;
}

sys_info sysinfo()
{
    sys_info s;
    s.macos_version = sysctl_string("kern.osproductversion");
    s.macos_build = sysctl_string("kern.osversion");
    s.hw_model = sysctl_string("hw.model");
    s.cpu_brand = sysctl_string("machdep.cpu.brand_string");
    s.p_cores = sysctl_int("hw.perflevel0.logicalcpu");
    s.e_cores = sysctl_int("hw.perflevel1.logicalcpu");
    return s;
}

void context_sampler::fill(context_row &r)
{
    const power_sample p = read_power();
    r.instant_amperage_ma = p.instant_amperage_ma;
    r.amperage_ma = p.amperage_ma;
    r.voltage_mv = p.voltage_mv;
    r.battery_temp_c = p.battery_temp_c;
    r.external_connected = p.external_connected;
    r.is_charging = p.is_charging;
    r.adapter_watts_ips = p.adapter_watts_ips;
    r.adapter_watts_battery = p.adapter_watts_battery;
    r.system_load = p.system_load;
    r.system_power_in = p.system_power_in;
    r.battery_power = p.battery_power;
    r.acc_system_load = p.acc_system_load;
    r.acc_count = p.acc_count;
    r.acc_system_energy = p.acc_system_energy;
    r.acc_system_power_in = p.acc_system_power_in;
    r.acc_battery_power = p.acc_battery_power;
    r.acc_adapter_eff_loss = p.acc_adapter_eff_loss;
    const double dcount = p.acc_count - prev_acc_count_;
    r.avg_system_load_interval = dcount > 0 ? (p.acc_system_load - prev_acc_load_) / dcount : kNaN;
    prev_acc_load_ = p.acc_system_load;
    prev_acc_count_ = p.acc_count;
    r.thermal_level = read_thermal_level();
    double la[3] = {kNaN, kNaN, kNaN};
    if (getloadavg(la, 3) == 3) {
        r.load1 = la[0];
        r.load5 = la[1];
        r.load15 = la[2];
    }
    const cpu_sample c = read_cpu_sample();
    const counters k = read_counters();
    if (have_prev_) {
        r.host_load = host_load(prev_cpu_.agg, c.agg);
        const auto busy = cluster_busy(prev_cpu_, c, map_);
        r.p_other_busy = busy.first;
        r.e_busy = busy.second;
        r.pageouts_delta = k.ok ? static_cast<double>(k.pageouts - prev_pageouts_) : kNaN;
    }
    r.bench_cpu_s = c.agg.ok ? static_cast<double>(c.agg.thread_ns) / 1e9 : kNaN;
    prev_cpu_ = c;
    prev_pageouts_ = k.pageouts;
    have_prev_ = c.agg.ok && k.ok;
}

} // namespace fcp::bench::clockdiag::sys
