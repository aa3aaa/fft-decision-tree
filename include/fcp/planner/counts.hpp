// Exact operation counts of a plan (M2, PR P8): what B1' minimises (decision D4: the executed
// counts of the lowered plan, trivial twiddle multiplies included). A first sketch.
#pragma once

#include "fcp/plan.hpp"

#include <cstdint>

namespace fcp::planner {

struct op_count {
    std::uint64_t add = 0;
    std::uint64_t mul = 0;
    std::uint64_t fma = 0;
};

// The sum over the plan's ops of (product of its loop counts) x (its kernel's add, mul and fma
// per invocation): codelets from the generated table, CMUL 4 mul + 2 add, SUM and ADDB 2r add,
// COPY and ZERO nothing, GENERIC 4r^2 mul + 4r^2 add (core/exec.c).
op_count op_counts(const format::plan &p);

} // namespace fcp::planner
