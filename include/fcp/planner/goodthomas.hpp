// Good-Thomas (prime-factor) lowerings (M2, PR P4): the C++ form of
// tools/lowerings/lower_goodthomas.py, derived in docs/lowerings/good-thomas.md. A first sketch.
#pragma once

#include "fcp/plan.hpp"
#include "fcp/planner/tree.hpp"

#include <cstdint>

namespace fcp::planner {

// lower_gt: n = n1 * n2, gcd(n1, n2) = 1, 2 <= n1, n2 <= 64, in the given variant (the direct
// variant has no IN_PLACE form). Throws std::invalid_argument for anything else.
format::plan good_thomas(std::uint64_t n1, std::uint64_t n2, gt_variant variant, bool inverse,
                         bool in_place);

// lower_gt_ct: n = n1 * p * q with n2 = p * q > 64 coprime to n1, the n2-point DFTs done by a
// two-pass Cooley-Tukey sub-plan batched over k1.
format::plan good_thomas_ct(std::uint64_t n1, std::uint64_t p, std::uint64_t q, bool inverse,
                            bool in_place);

} // namespace fcp::planner
