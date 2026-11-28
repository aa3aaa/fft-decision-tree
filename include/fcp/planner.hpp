// The planner (untrusted C++). This header declares M1's: Stockham autosort Cooley-Tukey over the
// fixed radices, lowered as in docs/lowerings/stockham-ct.md, and plan(), which takes a fixed
// radix order. plan() and plan_blob() stay as they are through M2, because fcp_aa times their
// plans.
//
// M2 adds the other families and the model-v1 op-count planners, one header each under
// fcp/planner/, all included here: number theory, the kernel FFT, the direct DFT, the plan-tree
// IR and its validator, Good-Thomas, Rader, Bluestein, the lowering of whole trees, exact op
// counts, and B1', B1 and B0 with their registry (baselines.hpp). An entry point whose PR has not
// landed throws not_implemented, and a tree format v1 cannot express throws unlowerable
// (fcp/planner/errors.hpp).
//
// Every blob comes out through format::serialize and goes into the core through fcp_load, which
// verifies it. Nothing here is trusted: a planner bug gives a plan the verifier rejects, or a
// verified plan with wrong numbers, which the accuracy tests catch.
#pragma once

#include "fcp/plan.hpp"
#include "fcp/planner/b0.hpp"
#include "fcp/planner/b1.hpp"
#include "fcp/planner/b1prime.hpp"
#include "fcp/planner/baselines.hpp"
#include "fcp/planner/bluestein.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/counts.hpp"
#include "fcp/planner/direct.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/goodthomas.hpp"
#include "fcp/planner/kernel_fft.hpp"
#include "fcp/planner/numtheory.hpp"
#include "fcp/planner/rader.hpp"
#include "fcp/planner/tree.hpp"
#include "fcp/planner/validate.hpp"

#include <complex>
#include <cstdint>
#include <span>
#include <vector>

namespace fcp::planner {

// omega_n^m = exp(s * 2*pi*i * m/n), s = -1 forward and +1 inverse, for n >= 1. The angle is
// reduced to an octant with integer arithmetic first, so the four quarter turns and the
// diagonals are exact and the rest are within a few ulp. It shares no code with fcp::ref::cis,
// so a wrong twiddle cannot agree with the reference by construction.
std::complex<double> omega(std::uint64_t n, std::uint64_t m, bool inverse);

// ---- Radix orders (stockham-ct.md section 1; tools/lowerings/lower_stockham.py) --------------

// n >= 1 has no prime factor above 7.
bool is_smooth7(std::uint64_t n);
// Largest fixed radix first: 3000 -> {8, 5, 5, 5, 3}; 512 -> {16, 16, 2}.
std::vector<unsigned> greedy_desc(std::uint64_t n);
// The radices of greedy_desc, smallest first.
std::vector<unsigned> greedy_asc(std::uint64_t n);
// One pass per prime factor, smallest first: 12 -> {2, 2, 3}.
std::vector<unsigned> primes_asc(std::uint64_t n);
// The three throw std::invalid_argument for n == 0 or n not 7-smooth.

// ---- The lowering ----------------------------------------------------------------------------

enum class twiddles { dit, dif }; // TW_IN (inputs of passes 2..k) or TW_OUT (outputs of 1..k-1)
enum class odd_last { in_place, copy }; // IN_PLACE with odd k: last pass in place, or a COPY

struct stockham_options {
    bool inverse = false;
    bool in_place = false;
    twiddles tw = twiddles::dit;
    odd_last odd = odd_last::in_place;
    // Run the twiddle-free pass with the GENERIC codelet even when its radix is fixed.
    bool generic_pass = false;
};

// The Stockham plan for n with this radix order (product n; every radix fixed, except one in
// [2, 64] on the twiddle-free pass). n == 1 takes no radices and is one COPY. Throws
// std::invalid_argument for anything the lowering cannot express.
format::plan stockham(std::uint64_t n, std::span<const unsigned> radices,
                      const stockham_options &opt);

// ---- What the IR validator asserts (docs/plan.md section 3) ----------------------------------

// Every op with a loop has stride 1 along its innermost loop (dimension 0) on SRC or on DST,
// so a codelet vectorised over that loop has one unit-stride stream; a DFT op the executor
// stages (GENERIC, or an INDEXED DST or SRC) is exempt, since no codelet runs on its strides
// (decision D15). Throws ir_violation, a std::logic_error, naming the op otherwise. It is the IR
// validator's rule, check_unit_streams (fcp/planner/validate.hpp), and a planner invariant, not
// a safety check: fcp_load does those.
void check_innermost_stride(const format::plan &p);

// ---- M1's planner ----------------------------------------------------------------------------

// The plan M1 runs for a 7-smooth n: Stockham DIT over greedy_desc(n), checked by
// check_innermost_stride. Throws std::invalid_argument for other n.
format::plan plan(std::uint64_t n, bool inverse, bool in_place);
std::vector<std::uint8_t> plan_blob(std::uint64_t n, bool inverse, bool in_place);

// The L of the accuracy bound 8*u*L (docs/plan.md section 3) for a Stockham plan of length n:
// one transform node, so ceil(log2 n); 0 for n == 1.
unsigned accuracy_depth(std::uint64_t n);

} // namespace fcp::planner
