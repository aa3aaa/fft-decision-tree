// The generic direct DFT as a whole plan (M2, PR P1; docs/plan.md section 3, candidate 2). A first
// sketch.
#pragma once

#include "fcp/plan.hpp"

#include <cstdint>

namespace fcp::planner {

// One GENERIC DFT op of radix n, 1 <= n <= 64: stockham(n, {n}) with generic_pass set, so n in
// {2, 3, 4, 5, 7, 8, 16} gets the generic op too, not the codelet. Throws std::invalid_argument
// for other n.
format::plan direct(std::uint64_t n, bool inverse, bool in_place);

} // namespace fcp::planner
