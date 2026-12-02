// The values in a convolution plan's COMPLEX tables, shared by the two lowerings that define them
// (rader.cpp, bluestein.cpp, where they are implemented) and the composer (compose.cpp), so that a
// nested Rader or Bluestein block reads the same numbers as a whole-plan one.
#pragma once

#include <complex>
#include <cstdint>
#include <vector>

namespace fcp::planner {

// rader.md section 2: K_k = (1/N) sum_{u<N} h_u omega_N^(-u k), h_u = omega_q^(power[u mod (q -
// 1)]) with power = rader_input_map(q) (g^mu mod q), in the direction of the plan; the sum is the
// DFT of the other direction. N is q - 1 (form (a)) or the padded M (form (b)).
std::vector<std::complex<double>> rader_kernel(std::uint64_t q, std::uint64_t N,
                                               const std::vector<std::uint32_t> &power,
                                               bool inverse);

// bluestein.md sections 2 and 3: c_j = omega_2n^(j^2 mod 2n), j < n, in the direction of the plan.
std::vector<std::complex<double>> bluestein_chirp(std::uint64_t n, bool inverse);
// F(h)/M, the spectrum of the cyclic kernel of conj(c), for c = bluestein_chirp(n, inverse).
std::vector<std::complex<double>> bluestein_kernel(const std::vector<std::complex<double>> &c,
                                                   std::uint64_t M, bool inverse);

} // namespace fcp::planner
