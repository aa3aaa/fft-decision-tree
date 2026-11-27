// A stub until M2 PR P1 writes the planner's kernel FFT: every entry point throws not_implemented.
#include "fcp/planner/kernel_fft.hpp"
#include "fcp/planner/errors.hpp"

#include <complex>
#include <cstdint>
#include <span>
#include <vector>

namespace fcp::planner {

std::vector<std::complex<double>> kernel_fft(std::span<const std::complex<double>>, bool)
{
    throw not_implemented("fcp::planner::kernel_fft: not implemented yet (M2 PR P1)");
}

unsigned kernel_fft_depth(std::uint64_t)
{
    throw not_implemented("fcp::planner::kernel_fft_depth: not implemented yet (M2 PR P1)");
}

} // namespace fcp::planner
