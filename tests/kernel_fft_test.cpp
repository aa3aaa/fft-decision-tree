// M2 PR P1 replaces this file with the tests of the kernel FFT. Until then its stub must refuse.
#include "fcp/planner/errors.hpp"
#include "fcp/planner/kernel_fft.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <complex>
#include <cstdint>
#include <vector>

namespace {

using namespace fcp::planner;

TEST(Scaffold, KernelFftIsNotImplemented)
{
    constexpr std::uint64_t n = 33; // a train length
    fcp::prereg::require_non_test(n);
    const std::vector<std::complex<double>> x(n, {1.0, 0.0});
    EXPECT_THROW(kernel_fft(x, false), not_implemented);
    EXPECT_THROW(kernel_fft_depth(n), not_implemented);
}

} // namespace
