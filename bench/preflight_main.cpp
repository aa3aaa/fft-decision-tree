// fcp_preflight: run the benchmark preflight and print one line per check. Exits 0 only if every
// check passes. It reads system state and times nothing, so it may run at any time.
//
//     fcp_preflight [--max-load15 X] [--lock PATH]
#include "sysprobe.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

int main(int argc, char **argv)
{
    fcp::bench::preflight_options opt;
    const char *home = std::getenv("HOME");
    opt.lock_path = std::string(home != nullptr ? home : "/tmp") + "/.fcp-bench.lock";
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--max-load15") == 0 && i + 1 < argc) {
            opt.max_load15 = std::strtod(argv[++i], nullptr);
        } else if (std::strcmp(argv[i], "--lock") == 0 && i + 1 < argc) {
            opt.lock_path = argv[++i];
        } else {
            std::fprintf(stderr, "usage: %s [--max-load15 X] [--lock PATH]\n", argv[0]);
            return 2;
        }
    }
    bool all = true;
    for (const auto &c : fcp::bench::preflight(opt)) {
        std::printf("%s %-22s %s\n", c.ok ? "ok  " : "FAIL", c.name.c_str(), c.detail.c_str());
        all = all && c.ok;
    }
    std::printf("qos  %s\n", fcp::bench::set_interactive_qos() ? "user-interactive" : "FAILED");
    return all ? 0 : 1;
}
