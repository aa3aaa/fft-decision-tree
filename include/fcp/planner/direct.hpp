// The generic direct DFT as a whole plan (M2; docs/plan.md section 3, candidate 2).
#pragma once

#include "fcp/plan.hpp"

#include <cstdint>

namespace fcp::planner {

// One GENERIC DFT op of radix n, 2 <= n <= 64, from IN (or buffer 1 in place) to OUT, with AUX the
// roots omega_n^m of the plan's direction: stockham(n, {n}) with generic_pass set, so that n in
// {2, 3, 4, 5, 7, 8, 16} gets the generic op too, not its codelet. n == 1 is the identity, one
// COPY, as stockham(1, {}) gives it. Its accuracy depth is ceil(log2 n), one transform node.
// Throws std::invalid_argument for n == 0 or n > 64.
format::plan direct(std::uint64_t n, bool inverse, bool in_place);

} // namespace fcp::planner
