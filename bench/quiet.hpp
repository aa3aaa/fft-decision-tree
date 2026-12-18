// The wait for a quiet Mac before a length lost whole is timed again: fcp_stageb's rule
// (docs/stage-b.md §10) and, under deviation 13, fcp_slot's for S1-S3, E1-E3 and T1-T3
// (docs/slot.md §4). Both drive it through their hooks, so the tests time nothing.
//
// A length is lost whole when every try of one round carried a round flag (4 or 6), so every
// candidate of it is missing (length_result::all_missing). It is then timed again, from its
// probes, after the session has slept in windows of kQuietWindowS until kQuietWindows of them in a
// row had host load at most flag 4's h, or until the wait has lasted its limit, and then spun
// kRetryWarmS. Runs 1 and 2 of Stage B lost most of their lengths to two of Spotlight's tasks
// (docs/stage-b.md §9). A length is timed at most kLengthTries times. A wait ends after the window
// that reaches its limit, the lesser of kQuietWaitMaxS and what is left of kQuietWaitTotalS for
// the session; once less than a window of that is left, a lost length is not timed again. Only the
// last try's cells count. The wait decides nothing: the flags of the next try do. Smoke times each
// length once.
#pragma once

#include "harness.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace fcp::bench {

inline constexpr int kLengthTries = 3;
inline constexpr double kQuietWindowS = 30;
inline constexpr int kQuietWindows = 10;
inline constexpr double kQuietWaitMaxS = 3 * 3600.0;
inline constexpr double kQuietWaitTotalS = 8 * 3600.0;
// After a sleep the scheduler puts the thread on an E-core and can take seconds to move it back
// (bench/harness.hpp, round_pause_s), so a try after a wait opens with a longer spin than
// fcp_aa's kRefWarmS.
inline constexpr double kRetryWarmS = 10;

// The rule's values as a record's lines: the tries of a length (1 in smoke), the windows, flag 4's
// h (max_load), the limits and the spin.
std::vector<std::pair<std::string, std::string>> retry_lines(int tries, double max_load);

struct quiet_wait {
    std::string end = "none"; // none, quiet or timeout
    double seconds = 0;
    int windows = 0;
};

// One window of a wait, once it has ended.
struct quiet_window {
    int index = 0;        // from 1
    double host_load = 0; // over the window
    int quiet = 0;        // the quiet windows in a row, this one included
};

// Sleeps in windows of kQuietWindowS until kQuietWindows in a row had host load at most max_load,
// or until it has lasted max_s; a window that ends past max_s still counts. each, when set, gets
// every window as it ends.
quiet_wait wait_quiet(const bench_env &env, const std::function<void(double seconds)> &sleep,
                      const std::function<double(std::uint64_t)> &to_ns, double max_s,
                      double max_load, const std::function<void(const quiet_window &)> &each = {});

// tries.tsv's row: one per try of a length. The wait is the one before the try: none before a
// length's first try, else quiet (kQuietWindows quiet windows in a row) or timeout
// (kQuietWaitMaxS, or what was left of kQuietWaitTotalS). A try's ledger rows are those of its
// group from its t_us to the next try's.
struct try_row {
    int pos = 0, group = -1;
    std::uint64_t n = 0;
    int attempt = 0; // 0 is the length's first try
    std::string wait_end = "none";
    double wait_s = 0;
    int windows = 0;
    double t_us = 0;   // the try's start, before its battery read
    bool lost = false; // every candidate missing, by a round flag
    // The try was cut short: a blob could not be written or read back (exit 3), or a person stopped
    // fcp_stageb (its exit 9).
    bool stopped = false;
    static std::string header();
    std::string format() const;
};

} // namespace fcp::bench
