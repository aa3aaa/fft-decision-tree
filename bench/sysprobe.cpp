#include "sysprobe.hpp"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/ps/IOPSKeys.h>
#include <IOKit/ps/IOPowerSources.h>
#include <fcntl.h>
#include <libkern/OSThermalNotification.h>
#include <libproc.h>
#include <mach/mach.h>
#include <notify.h>
#include <pthread.h>
#include <pthread/qos.h>
#include <sys/file.h>
#include <sys/resource.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace fcp::bench {

counters read_counters()
{
    counters c;
    bool ok = true;
    rusage_info_v6 ru{};
    if (proc_pid_rusage(getpid(), RUSAGE_INFO_V6, reinterpret_cast<rusage_info_t *>(&ru)) == 0) {
        c.cycles = ru.ri_cycles;
        c.pcycles = ru.ri_pcycles;
        c.instructions = ru.ri_instructions;
    } else {
        ok = false;
    }
    task_events_info_data_t ev{};
    mach_msg_type_number_t n = TASK_EVENTS_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_EVENTS_INFO, reinterpret_cast<task_info_t>(&ev), &n) ==
        KERN_SUCCESS) {
        c.csw = static_cast<std::uint64_t>(ev.csw);
    } else {
        ok = false;
    }
    vm_statistics64_data_t vm{};
    mach_msg_type_number_t vn = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64, reinterpret_cast<host_info64_t>(&vm),
                          &vn) == KERN_SUCCESS) {
        c.pageouts = vm.pageouts;
    } else {
        ok = false;
    }
    c.ok = ok;
    return c;
}

cpu_ticks read_cpu_ticks()
{
    cpu_ticks t;
    natural_t ncpu = 0;
    processor_info_array_t info = nullptr;
    mach_msg_type_number_t ninfo = 0;
    if (host_processor_info(mach_host_self(), PROCESSOR_CPU_LOAD_INFO, &ncpu, &info, &ninfo) !=
        KERN_SUCCESS) {
        return t;
    }
    auto *load = reinterpret_cast<processor_cpu_load_info_t>(info);
    for (natural_t i = 0; i < ncpu; ++i) {
        const unsigned int *tk = load[i].cpu_ticks;
        std::uint64_t busy =
            std::uint64_t{tk[CPU_STATE_USER]} + tk[CPU_STATE_SYSTEM] + tk[CPU_STATE_NICE];
        t.busy += busy;
        t.total += busy + tk[CPU_STATE_IDLE];
    }
    t.ncpu = ncpu;
    vm_deallocate(mach_task_self(), reinterpret_cast<vm_address_t>(info),
                  static_cast<vm_size_t>(ninfo) * sizeof(integer_t));
    // pthread_mach_thread_np takes no new port right, unlike mach_thread_self.
    thread_basic_info_data_t tb{};
    mach_msg_type_number_t tn = THREAD_BASIC_INFO_COUNT;
    if (thread_info(pthread_mach_thread_np(pthread_self()), THREAD_BASIC_INFO,
                    reinterpret_cast<thread_info_t>(&tb), &tn) == KERN_SUCCESS) {
        auto us = [](const time_value_t &v) {
            return static_cast<std::uint64_t>(v.seconds) * 1000000u +
                   static_cast<std::uint64_t>(v.microseconds);
        };
        t.thread_ns = (us(tb.user_time) + us(tb.system_time)) * 1000u;
        t.ok = ncpu > 0;
    }
    return t;
}

bool set_interactive_qos()
{
    return pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) == 0;
}

namespace {

// The command's output; *ok is false if it could not be run or exited non-zero.
std::string run_command(const char *cmd, bool *ok)
{
    std::string out;
    *ok = false;
    FILE *p = popen(cmd, "r");
    if (p == nullptr) {
        return out;
    }
    char buf[4096];
    std::size_t got = 0;
    while ((got = std::fread(buf, 1, sizeof buf, p)) > 0) {
        out.append(buf, got);
    }
    *ok = pclose(p) == 0;
    return out;
}

check ac_power()
{
    check c{"ac_power", false, ""};
    CFTypeRef info = IOPSCopyPowerSourcesInfo();
    if (info == nullptr) {
        c.detail = "IOPSCopyPowerSourcesInfo failed";
        return c;
    }
    CFStringRef type = IOPSGetProvidingPowerSourceType(info);
    c.ok = type != nullptr && CFStringCompare(type, CFSTR(kIOPMACPowerKey), 0) == kCFCompareEqualTo;
    c.detail = c.ok ? "AC Power" : "not on AC power";
    CFRelease(info);
    return c;
}

// The battery's InstantAmperage must not be negative: a weak charger can drain the battery even
// while macOS reports AC power, and the CPU then throttles.
check battery_not_draining()
{
    check c{"battery_not_draining", false, ""};
    io_service_t svc =
        IOServiceGetMatchingService(kIOMainPortDefault, IOServiceMatching("AppleSmartBattery"));
    if (svc == 0) {
        c.ok = true;
        c.detail = "no battery";
        return c;
    }
    CFTypeRef v =
        IORegistryEntryCreateCFProperty(svc, CFSTR("InstantAmperage"), kCFAllocatorDefault, 0);
    IOObjectRelease(svc);
    if (v == nullptr || CFGetTypeID(v) != CFNumberGetTypeID()) {
        c.detail = "InstantAmperage unreadable";
        if (v != nullptr) {
            CFRelease(v);
        }
        return c;
    }
    long long amps = 0;
    CFNumberGetValue(static_cast<CFNumberRef>(v), kCFNumberLongLongType, &amps);
    CFRelease(v);
    c.ok = amps >= 0;
    c.detail = "InstantAmperage " + std::to_string(amps) + " mA";
    return c;
}

check low_power_mode_off()
{
    // Fails closed: if pmset cannot be run, or its output has neither key, the state is unknown.
    // "lowpowermode 0" is off; "powermode" (on Macs that have a High Power Mode) is 1 for low
    // power, 0 for automatic and 2 for high power.
    check c{"low_power_mode_off", false, ""};
    bool ran = false;
    std::string out = run_command("/usr/bin/pmset -g", &ran);
    if (!ran) {
        c.detail = "pmset -g failed";
        return c;
    }
    auto value_after = [&](const char *key, std::string &line) -> int {
        std::size_t pos = 0;
        while ((pos = out.find(key, pos)) != std::string::npos) {
            const bool at_word = pos == 0 || out[pos - 1] == ' ' || out[pos - 1] == '\n';
            const std::size_t eol = out.find('\n', pos);
            line = out.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos);
            const std::size_t digit = line.find_first_of("0123456789");
            if (at_word && digit != std::string::npos) {
                return line[digit] - '0';
            }
            pos += 1;
        }
        return -1;
    };
    std::string line;
    int v = value_after("lowpowermode", line);
    if (v >= 0) {
        c.ok = v == 0;
    } else if ((v = value_after("powermode", line)) >= 0) {
        c.ok = v != 1;
    } else {
        line = "neither lowpowermode nor powermode in pmset -g";
    }
    c.detail = line;
    return c;
}

check thermal_nominal()
{
    check c{"thermal_nominal", false, ""};
    int token = 0;
    if (notify_register_check(kOSThermalNotificationPressureLevelName, &token) !=
        NOTIFY_STATUS_OK) {
        c.detail = "notify_register_check failed";
        return c;
    }
    std::uint64_t level = 0;
    bool got = notify_get_state(token, &level) == NOTIFY_STATUS_OK;
    notify_cancel(token);
    c.ok = got && level == kOSThermalPressureLevelNominal;
    c.detail = got ? "pressure level " + std::to_string(level) : "notify_get_state failed";
    return c;
}

check no_pageouts(double window_s)
{
    check c{"no_pageouts", false, ""};
    std::uint64_t before = read_counters().pageouts;
    std::this_thread::sleep_for(std::chrono::duration<double>(window_s));
    std::uint64_t after = read_counters().pageouts;
    c.ok = after == before;
    c.detail = std::to_string(after - before) + " pageouts in " + std::to_string(window_s) + " s";
    return c;
}

check no_fuzz_processes()
{
    check c{"no_fuzz_processes", true, "none"};
    int n = proc_listpids(PROC_ALL_PIDS, 0, nullptr, 0);
    if (n <= 0) {
        c.ok = false;
        c.detail = "proc_listpids failed";
        return c;
    }
    std::vector<pid_t> pids(static_cast<std::size_t>(n) / sizeof(pid_t) + 16);
    n = proc_listpids(PROC_ALL_PIDS, 0, pids.data(), static_cast<int>(pids.size() * sizeof(pid_t)));
    std::size_t count = n > 0 ? static_cast<std::size_t>(n) / sizeof(pid_t) : 0;
    std::string found;
    for (std::size_t i = 0; i < count; ++i) {
        if (pids[i] == 0) {
            continue;
        }
        char name[2 * MAXCOMLEN + 1] = {};
        if (proc_name(pids[i], name, sizeof name) > 0 &&
            std::string(name).find("fuzz") != std::string::npos) {
            found += (found.empty() ? "" : ", ") + std::string(name);
        }
    }
    if (!found.empty()) {
        c.ok = false;
        c.detail = found;
    }
    return c;
}

check load_average(double max15)
{
    check c{"load_average", false, ""};
    double la[3] = {};
    if (getloadavg(la, 3) != 3) {
        c.detail = "getloadavg failed";
        return c;
    }
    c.ok = la[2] < max15;
    char buf[96];
    std::snprintf(buf, sizeof buf, "1/5/15 min %.2f %.2f %.2f (15-min limit %.2f)", la[0], la[1],
                  la[2], max15);
    c.detail = buf;
    return c;
}

check bench_lock(const std::string &path)
{
    check c{"bench_lock", false, ""};
    if (path.empty()) {
        c.detail = "no lock path";
        return c;
    }
    // Deliberately never closed: the lock is held until the process exits.
    int fd = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0644);
    if (fd < 0) {
        c.detail = "cannot open " + path;
        return c;
    }
    c.ok = flock(fd, LOCK_EX | LOCK_NB) == 0;
    c.detail = c.ok ? "held " + path : "another process holds " + path;
    if (!c.ok) {
        close(fd);
    }
    return c;
}

} // namespace

std::vector<check> preflight(const preflight_options &opt)
{
    std::vector<check> out;
    out.push_back(ac_power());
    out.push_back(battery_not_draining());
    out.push_back(low_power_mode_off());
    out.push_back(thermal_nominal());
    out.push_back(no_fuzz_processes());
    out.push_back(load_average(opt.max_load15));
    out.push_back(bench_lock(opt.lock_path));
    out.push_back(no_pageouts(opt.pageout_window_s));
    return out;
}

} // namespace fcp::bench
