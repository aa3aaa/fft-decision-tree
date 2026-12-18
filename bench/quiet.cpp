// The wait for a quiet Mac (bench/quiet.hpp).
#include "quiet.hpp"

#include <cstdio>

namespace fcp::bench {

namespace {

std::string fixed(double v, int decimals)
{
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", decimals, v);
    return buf;
}

} // namespace

std::vector<std::pair<std::string, std::string>> retry_lines(int tries, double max_load)
{
    return {{"length_tries", std::to_string(tries)},
            {"quiet_window_s", fixed(kQuietWindowS, 0)},
            {"quiet_windows", std::to_string(kQuietWindows)},
            {"quiet_max_host_load", fixed(max_load, 2)},
            {"quiet_wait_max_s", fixed(kQuietWaitMaxS, 0)},
            {"quiet_wait_total_s", fixed(kQuietWaitTotalS, 0)},
            {"retry_warm_s", fixed(kRetryWarmS, 1)}};
}

quiet_wait wait_quiet(const bench_env &env, const std::function<void(double seconds)> &sleep,
                      const std::function<double(std::uint64_t)> &to_ns, double max_s,
                      double max_load, const std::function<void(const quiet_window &)> &each)
{
    quiet_wait w;
    const std::uint64_t t0 = env.now();
    int quiet = 0;
    for (;;) {
        const cpu_ticks c0 = env.cpu();
        sleep(kQuietWindowS);
        const cpu_ticks c1 = env.cpu();
        ++w.windows;
        const double load = host_load(c0, c1);
        quiet = load <= max_load ? quiet + 1 : 0;
        w.seconds = to_ns(env.now() - t0) / 1e9;
        if (each) {
            each({w.windows, load, quiet});
        }
        if (quiet >= kQuietWindows) {
            w.end = "quiet";
            return w;
        }
        if (w.seconds >= max_s) {
            w.end = "timeout";
            return w;
        }
    }
}

std::string try_row::header()
{
    return "pos\tgroup\tn\tattempt\twait_end\twait_s\twindows\tt_us\toutcome";
}

std::string try_row::format() const
{
    return std::to_string(pos) + "\t" + std::to_string(group) + "\t" + std::to_string(n) + "\t" +
           std::to_string(attempt) + "\t" + wait_end + "\t" + fixed(wait_s, 3) + "\t" +
           std::to_string(windows) + "\t" + fixed(t_us, 3) + "\t" +
           (stopped ? "stopped"
            : lost  ? "lost"
                    : "timed");
}

} // namespace fcp::bench
