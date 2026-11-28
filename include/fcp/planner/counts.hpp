// Exact operation counts of a plan (M2, PR P8): what B1' minimises.
//
// These are EXECUTED counts, not textbook counts (decision D4, docs/plan.md section 3: the cost
// is recomputed from the lowered op list). They count the real additions (subtractions
// included), multiplications and fused multiply-adds the core runs for the plan, op by op, as
// core/codelets/codelets.c and core/exec.c write them. The core is built with -ffp-contract=off,
// so the compiler neither fuses nor splits them. In particular:
//   - a twiddled codelet multiplies by every twiddle it is given, trivial ones included: pass 2
//     of a Stockham DIT plan multiplies its j = 0 inputs by w^0 = 1 like any other;
//   - a GENERIC DFT costs what exec.c's direct sum runs, whatever its roots are.
// A textbook count skips the trivial multiplies, so it is lower (docs/plan.md, the appendix on
// where exact counts differ from the report's model); tests/counts_test.cpp pins that convention
// on its own, on a counting type. Negations, loads, stores and integer address arithmetic are
// not counted.
#pragma once

#include "fcp/plan.hpp"

#include <cstdint>
#include <iosfwd>
#include <span>

namespace fcp::planner {

struct op_count {
    std::uint64_t add = 0; // additions and subtractions
    std::uint64_t mul = 0;
    std::uint64_t fma = 0;
    friend bool operator==(const op_count &, const op_count &) = default;
};

// "{add A, mul M, fma F}", which GoogleTest also uses to print a failed comparison.
std::ostream &operator<<(std::ostream &os, const op_count &c);

// a + b, and k * a, per field. Both throw std::overflow_error past 2^64 - 1.
op_count operator+(const op_count &a, const op_count &b);
op_count operator*(std::uint64_t k, const op_count &a);

// add + mul + 2*fma, the integer objective of B1' (D4). Throws std::overflow_error past 2^64 - 1.
std::uint64_t objective(const op_count &c);

// One codelet of core/codelets/codelets.c and what one invocation of it executes. tw is the
// op_flags twiddle bits: 0, format::kDftTwIn or format::kDftTwOut. The in-place form of a
// codelet runs the same arithmetic, so it has no row of its own.
struct codelet_count {
    unsigned radix = 0;
    std::uint8_t tw = 0;
    bool inverse = false;
    op_count per_invocation;
};

// Every codelet, radix by radix (smallest first), then tw (none, in, out), then forward before
// inverse: tools/gen_codelets.py writes the rows into planner/codelet_counts.inc from the same
// graphs it emits the code from, and its --selftest recounts each function body.
std::span<const codelet_count> codelet_table();

// The table's row for (radix, tw, inverse). Throws std::invalid_argument if there is none.
op_count codelet_counts(unsigned radix, std::uint8_t tw, bool inverse);

// What one invocation of o executes, in a plan of direction `inverse`:
//   - DFT of a fixed radix, untwiddled or with TW_IN or TW_OUT: the codelet's row. An INDEXED
//     slot changes how the executor stages the invocation, not the codelet it runs;
//   - GENERIC DFT of radix r: 4r^2 add and 4r^2 mul. exec_generic forms each of its r outputs
//     from all r inputs, and each (j, k) term costs 4 mul and 2 add for the complex product plus
//     2 add to accumulate it, the first into 0.0 as well;
//   - CMUL: 4 mul and 2 add;
//   - SUM of r elements: 2r add (the accumulation starts from 0.0); ADDB of r: 2r add;
//   - COPY and ZERO: nothing.
// Throws std::invalid_argument for an opcode, radix and op_flags that fcp_load's rule O1
// rejects. It checks nothing else: it is not a verifier.
op_count per_invocation(const format::op &o, bool inverse);

// The product of o's four loop counts (the executor runs all four loops) times
// per_invocation(o, inverse). Throws std::overflow_error past 2^64 - 1.
op_count op_counts(const format::op &o, bool inverse);

// The sum over p's ops of op_counts(op, inverse), in the direction of p's header.
op_count op_counts(const format::plan &p);

} // namespace fcp::planner
