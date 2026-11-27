// The reference DFT and the accuracy check of docs/prereg.md §4.
//
// The reference is computed in double-double from exact rational angles, and shares no code with
// the planner's twiddle tables, so a wrong twiddle cannot make a plan and its reference agree.
//
// Three functions compute it. dft_naive is the O(n^2) sum that §4 names for n <= 16384.
// dft_naive_many is the same sum for several inputs of one n in one pass, bit for bit. dft_dd_fft
// is the O(n log n) double-double FFT that §4 uses above 16384. tests/ref_test.cpp holds the first
// two to each other's bits, and the third to the first within 2^-80 on non-test n up to 2047 and
// the stress lengths up to 4095, with two closed forms at 65537. §4's own condition on the FFT,
// agreement on every n <= 16384 in lengths.tsv, is left to the exit sweep's exit-full tier (M2):
// exit-full buckets for the train and stress lengths, and one fixed aggregate case with its own
// timeout for the test lengths, both run before any result at 65537 is claimed.
#pragma once

#include "dd.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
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

// dft_naive of several inputs of one length n >= 1, in one pass: the twiddle table is built once,
// and each sweep over j accumulates several outputs k at once, which the CPU overlaps. Each output
// is still computed by dft_naive's own operations in dft_naive's order, so dft_naive_many(xs,
// sign)[i] is bit-identical, hi and lo, to dft_naive(xs[i], sign). That holds on every target
// because fcp_ref is compiled with -ffp-contract=off, without fast-math and with double evaluated
// as double (reference.cpp checks FLT_EVAL_METHOD == 0): no fusing, no reassociation, no wider
// intermediates, so the same operations give the same bits however they are scheduled or
// vectorised. Empty xs gives an empty result.
std::vector<vec_dd> dft_naive_many(std::span<const vec> xs, int sign);

// The DFT of dft_naive in O(n log n), for n in [1, 2^21]: Bluestein's algorithm in double-double
// over a radix-2 double-double FFT of length M, the smallest power of two >= 2n - 1. The chirp
// exp(sign * pi*i * m^2/n) = cis(m^2 mod 2n, 2n), with m^2 mod 2n stepped in integers, and the FFT
// twiddles cis(t, M) are exact angles reduced before rounding. docs/prereg.md §4 makes it the
// reference above n = 16384, provided it agrees with the naive sum to 2^-80 in §4's norm on every
// n <= 16384 in lengths.tsv. Like dft_naive, it shares no code with the planner.
vec_dd dft_dd_fft(const vec &x, int sign);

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
