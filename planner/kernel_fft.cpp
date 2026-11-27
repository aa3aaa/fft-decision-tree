// A skeleton until M2 PR P1 writes the planner's kernel FFT.
#include "fcp/planner/kernel_fft.hpp"

#include <complex>
#include <cstdint>
#include <span>
#include <vector>

namespace fcp::planner {

std::vector<std::complex<double>> kernel_fft(std::span<const std::complex<double>>, bool)
{
    return {};
}

unsigned kernel_fft_depth(std::uint64_t)
{
    return 0;
}

} // namespace fcp::planner
