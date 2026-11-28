// The planner's own FFT, for the kernel spectra Rader and Bluestein store in their plans (M2):
// they compute them at planning time with it, in double precision.
//
// It is a mixed-radix decimation in time, smallest prime factor first, O(N log N) for any N >= 1:
// - a prime factor p up to kKernelFftDirectMax = 64 is a direct p-point sum (radix 2 a butterfly);
// - a larger prime factor p runs Bluestein's algorithm inside the FFT: the chirp
//   b_j = omega(2p, j^2 mod 2p), a cyclic convolution of length M = the power of two >= 2p - 1
//   through this same FFT, its kernel spectrum computed once per prime and scaled by 1/M, which
//   is exact; so 785032 = 8 * 98129 is eight 98129-point Bluestein transforms of length 2^18.
// Every root comes from omega() (fcp/planner.hpp), and nothing here is shared with fcp::ref, so a
// wrong kernel cannot agree with the reference by construction.
#pragma once

#include <complex>
#include <cstdint>
#include <span>
#include <vector>

namespace fcp::planner {

inline constexpr std::uint64_t kKernelFftDirectMax = 64;

// The unscaled DFT of x: y_k = sum_j x_j omega_N^(j*k), N = x.size(), in the direction `inverse`.
// Throws std::invalid_argument for N == 0 or N > 2^28.
std::vector<std::complex<double>> kernel_fft(std::span<const std::complex<double>> x, bool inverse);

// The L that kernel_fft's own tree for length n adds to an accuracy bound, by decision D3 (the
// critique's C5): ceil(log2 n) for the mixed-radix node, plus the largest extra of its prime
// factors, where a factor up to 64 is a leaf (extra 0) and a larger p is a Bluestein node whose
// extra is d(forward M) + K + d(inverse M), K = kernel_fft_depth(M) for its kernel spectrum, each
// log2 M. So 785032 gives 20 + 3*18 = 74. Rader and Bluestein record it as the K of their own
// nodes. Throws std::invalid_argument for n == 0 or n > 2^28.
unsigned kernel_fft_depth(std::uint64_t n);

} // namespace fcp::planner
