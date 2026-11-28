// The planner's own FFT (M2, PR P1), for the kernel spectra of Rader and Bluestein. A first
// sketch.
//
// Double precision, O(N log N) for any N: mixed radix, with an internal Bluestein for large prime
// factors (785032 = 8 * 98129 must work). Its roots come from omega(), and it shares no code with
// fcp::ref, so a wrong kernel cannot agree with the reference by construction.
#pragma once

#include <complex>
#include <cstdint>
#include <span>
#include <vector>

namespace fcp::planner {

// The unscaled DFT of x: sum_j x[j] omega_N^(j k), N = x.size(), in the direction `inverse`.
std::vector<std::complex<double>> kernel_fft(std::span<const std::complex<double>> x, bool inverse);

// The L its own tree adds to an accuracy bound for length n (critique C5, decision D3).
unsigned kernel_fft_depth(std::uint64_t n);

} // namespace fcp::planner
