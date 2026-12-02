// Good-Thomas (prime-factor) lowerings (M2, PR P4): the C++ form of
// tools/lowerings/lower_goodthomas.py, derived in docs/lowerings/good-thomas.md. Each function
// writes the bytes the model writes for the same arguments, except COMPLEX table values, which
// the two compute with different libm calls (tests/goodthomas_test.cpp holds them to 4e-15).
//
// n = n1 * n2 with gcd(n1, n2) = 1. Every table and the scratch store the n1 x n2 grid
// row-major, cell (a, b) at q = n2*a + b (good-thomas.md section 3).
#pragma once

#include "fcp/plan.hpp"
#include "fcp/planner/tree.hpp"

#include <cstdint>
#include <vector>

namespace fcp::planner {

// ---- The index maps (good-thomas.md section 4) ------------------------------------------------
//
// With u1 = n2^-1 mod n1, u2 = n1^-1 mod n2, e1 = n2*u1 and e2 = n1*u2:
//   ruritanian_map: R[n2*a + b] = (n2*a + n1*b) mod n, where input cell (a, b) is in IN;
//   crt_map:        C[n2*a + b] = (e1*a + e2*b) mod n = CRT(a, b), the k < n with k = a mod n1
//                   and k = b mod n2: where output cell (a, b) goes in OUT.
// Both are bijections of [0, n). Each throws std::invalid_argument unless n1, n2 >= 2,
// gcd(n1, n2) = 1 and n1*n2 <= 2^32 - 1.
std::vector<std::uint32_t> ruritanian_map(std::uint64_t n1, std::uint64_t n2);
std::vector<std::uint32_t> crt_map(std::uint64_t n1, std::uint64_t n2);

// ---- The lowerings ----------------------------------------------------------------------------

// lower_gt: n = n1 * n2, gcd(n1, n2) = 1, 2 <= n1, n2 <= 64, two ops (good-thomas.md sections 5
// and 6):
//   scratch  op 0 gathers through R into a SCRATCH of n elements, op 1 scatters through C into
//            OUT; with or without IN_PLACE;
//   direct   op 0 gathers through R and scatters through C into OUT, op 1 runs in place on OUT
//            through C; no IN_PLACE form (A1 would reject op 0);
//   rotated  C on input and output, each factor's DFT rotated (the generic DFT with roots
//            omega_r^(u*m), a codelet only when u = 1); with or without IN_PLACE.
// A factor r gets its codelet when r is in {2, 3, 4, 5, 7, 8, 16} and the DFT is unrotated, and
// the GENERIC DFT otherwise. Throws std::invalid_argument for anything else, the direct variant
// with in_place included.
format::plan good_thomas(std::uint64_t n1, std::uint64_t n2, gt_variant variant, bool inverse,
                         bool in_place);

// lower_gt_ct: n = n1 * n2 with n2 = p * q > 64 coprime to n1, and 2 <= n1, p, q <= 64; the
// n2-point DFTs done by a two-pass Cooley-Tukey (DIT) sub-plan batched over k1
// (good-thomas.md section 7): op 0 the n1-point DFTs, gathering through R into a SCRATCH S of n
// elements; op 1 the p-point DFTs in place on S; then the q-point DFTs with the twiddles
// omega_n2^(jb*ka), scattering through C into OUT: one TW_IN op for a fixed q, or an in-place
// CMUL on S and a GENERIC op for any other q. Op 1 and the CMUL have their stride-1 loop first
// (docs/plan.md section 3). With or without IN_PLACE. Throws std::invalid_argument for anything
// else.
format::plan good_thomas_ct(std::uint64_t n1, std::uint64_t p, std::uint64_t q, bool inverse,
                            bool in_place);

// ---- Their trees (tree.hpp) ------------------------------------------------------------------
//
// The tree good_thomas(n1, n2, variant, ...) lowers: gt n variant, with one leaf per factor,
// n1 first: codelet r where the op is a codelet, direct r where it is the GENERIC DFT (rotated
// or not; the node's variant says which). Its accuracy depth is ceil(log2 n). Throws
// std::invalid_argument where good_thomas does for every placement.
tree good_thomas_tree(std::uint64_t n1, std::uint64_t n2, gt_variant variant);

// The tree good_thomas_ct(n1, p, q, ...) lowers: gt n scratch, with the leaf of n1 (as above,
// unrotated) and the DIT split stockham n2 dit [p q] without a child (pass 1 is p's codelet or
// its GENERIC DFT, tree.hpp). Throws std::invalid_argument where good_thomas_ct does.
tree good_thomas_ct_tree(std::uint64_t n1, std::uint64_t p, std::uint64_t q);

} // namespace fcp::planner
