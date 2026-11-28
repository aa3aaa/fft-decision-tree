// Rader's algorithm for prime lengths (M2, PR P5): the C++ form of tools/lowerings/lower_rader.py,
// derived in docs/lowerings/rader.md. A first sketch.
#pragma once

#include "fcp/plan.hpp"

#include <cstdint>

namespace fcp::planner {

enum class rader_form : std::uint8_t {
    a, // unpadded: the cyclic correlation of length p - 1
    b, // padded to a 7-smooth M >= 2p - 3, with the periodic kernel
};

struct rader_options {
    rader_form form = rader_form::a;
    bool inverse = false;
    bool in_place = false;
    bool fuse = false;   // fold the kernel CMUL into the second DFT's first pass (TW_IN)
    std::uint64_t m = 0; // form (b)'s M; 0: the smallest 7-smooth length >= 2p - 3
    rader_form child = rader_form::a; // the form of nested blocks (prime factors of p - 1 > 64)
};

// The plan for the length-p DFT, p an odd prime. Throws std::invalid_argument for other p or an M
// form (b) cannot use, and unlowerable (errors.hpp) where a format v1 limit is reached.
format::plan rader(std::uint64_t p, const rader_options &opt);

} // namespace fcp::planner
