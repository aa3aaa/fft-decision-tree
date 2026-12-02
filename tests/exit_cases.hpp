// Which case of the exit sweep runs which N (docs/plan.md, the M2 row: every N from 2 to 4096 plus
// the stress set within the bound). One table drives the cases and the check that they cover
// everything (exit_test.cpp), so a length cannot leave the sweep unseen.
//
// Test lengths (docs/prereg.md section 2) are in test_lengths() alone, which one case runs.
#pragma once

#include "prereg_lengths.hpp"

#include "fcp/planner.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace fcp::exit_sweep {

// The sweep runs 1 to kLast, and the stress lengths above it.
inline constexpr std::uint64_t kLast = 4096;

struct sweep_case {
    std::string name; // the last part of its ctest name
    std::vector<std::uint64_t> ns;
};

// What runs today: M1's exit test (accuracy_test.cpp), which has only the 7-smooth N.
inline std::vector<sweep_case> non_test_cases()
{
    std::vector<sweep_case> out;
    for (std::uint64_t n = 1; n <= kLast; ++n) {
        if (planner::is_smooth7(n) && !prereg::is_test_length(n)) {
            out.push_back({"n" + std::to_string(n), {n}});
        }
    }
    return out;
}

// The lengths of the one case that runs test lengths.
inline std::vector<std::uint64_t> test_lengths()
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t n = 1; n <= kLast; ++n) {
        if (planner::is_smooth7(n) && prereg::is_test_length(n)) {
            out.push_back(n);
        }
    }
    return out;
}

} // namespace fcp::exit_sweep
