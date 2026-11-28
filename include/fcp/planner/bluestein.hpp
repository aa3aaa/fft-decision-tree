// Bluestein's algorithm (M2, PR P6): the C++ form of tools/lowerings/lower_bluestein.py, derived
// in docs/lowerings/bluestein.md. A first sketch.
#pragma once

#include "fcp/plan.hpp"

#include <cstdint>

namespace fcp::planner {

// The plan for a length-n DFT through a cyclic convolution of length m >= 2n - 1: m <= 64 runs
// as generic DFT ops, a 7-smooth m as Stockham passes. m == 0 picks the smallest 7-smooth length
// >= 2n - 1. Throws std::invalid_argument for an m that cannot be used.
format::plan bluestein(std::uint64_t n, std::uint64_t m, bool inverse, bool in_place);

} // namespace fcp::planner
