// The reference DFT and the accuracy check of docs/prereg.md §4.
//
// The reference is computed in double-double from exact rational angles, and shares no code with
// the planner's twiddle tables, so a wrong twiddle cannot make a plan and its reference agree.
#pragma once

#include "dd.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace fcp::ref {

// cos and sin of 2*pi*k/n in double-double, for n >= 1. The argument is exact: k/n is reduced to
// an angle in [0, pi/4] with integer arithmetic before any rounding.
struct cis_dd {
    dd c;
    dd s;
};
cis_dd cis(std::uint64_t k, std::uint64_t n);

// A split-complex vector in double, the layout of the core's buffers.
struct vec {
    std::vector<double> re;
    std::vector<double> im;
};
// The same in double-double.
struct vec_dd {
    std::vector<dd> re;
    std::vector<dd> im;
};

// y_k = sum_j x_j exp(sign * 2*pi*i * j*k / n), summed naively in double-double. sign is -1
// (forward) or +1 (inverse, unscaled). O(n^2): docs/prereg.md §4 uses it for n <= 16384.
vec_dd dft_naive(const vec &x, int sign);

// ||yhat - y||_2 / ||y||_2, with the difference taken in double-double. 0 when both are zero.
double rel_error(const vec &yhat, const vec_dd &y);

// True when this library was compiled without contracting a*b+c into an fma, which the
// error-free transformations in dd.hpp rely on. A test asserts it, so a build that loses
// -ffp-contract=off fails instead of silently degrading the reference.
bool built_without_contraction();

// The accuracy bound 8 * u * L with u = 2^-53 (docs/plan.md §3).
inline double error_bound(unsigned L)
{
    return 8.0 * 0x1p-53 * static_cast<double>(L);
}

// The four accuracy inputs of docs/prereg.md §4 for one (plan, n): SplitMix64 restarted at
// 0x4643504143435531 ('FCPACCU1'), drawing vector 1 (all re, then all im), vector 2, vector 3,
// then the impulse index below(n). Input 3 (the fourth) is the impulse.
inline constexpr std::uint64_t kAccuracySeed = 0x4643504143435531ULL;
inline constexpr int kAccuracyInputs = 4;
std::vector<vec> accuracy_inputs(std::size_t n);

} // namespace fcp::ref
