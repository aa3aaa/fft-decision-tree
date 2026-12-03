// The report's cost formulas (report_costs.hpp).
#include "report_costs.hpp"

#include "fcp/planner/numtheory.hpp"

#include <bit>

namespace fcp::planner::report {

namespace {

constexpr std::uint64_t kComplexMul = 6; // 4 real multiplications and 2 real additions
constexpr std::uint64_t kComplexAdd = 2;

// A forward and an inverse radix-2 transform of length m, a power of two, 5 m log2(m) each, and the
// m products between them. The kernel's own transform, 1/m folded in, is computed in advance and
// not charged.
std::uint64_t convolution(std::uint64_t m)
{
    const auto log2_m = static_cast<std::uint64_t>(std::countr_zero(m));
    return 2 * log2_m * stage(m, 2) + kComplexMul * m;
}

} // namespace

std::uint64_t butterfly(std::uint64_t r)
{
    return kComplexAdd * r * (r - 1);
}

std::uint64_t twiddles(std::uint64_t r)
{
    return kComplexMul * (r - 1);
}

std::uint64_t stage(std::uint64_t n, std::uint64_t r)
{
    return n / r * (butterfly(r) + twiddles(r));
}

std::uint64_t direct_dft(std::uint64_t n)
{
    return kComplexMul * n * n + kComplexAdd * n * (n - 1);
}

std::uint64_t good_thomas(std::span<const std::uint64_t> factors)
{
    std::uint64_t n = 1;
    for (const std::uint64_t f : factors) {
        n *= f;
    }
    std::uint64_t sum = 0;
    for (const std::uint64_t f : factors) {
        sum += n / f * direct_dft(f);
    }
    return sum;
}

std::uint64_t rader_length(std::uint64_t p)
{
    return next_pow2(2 * p - 3);
}

std::uint64_t bluestein_length(std::uint64_t n)
{
    return next_pow2(2 * n - 1);
}

std::uint64_t rader_padded(std::uint64_t p)
{
    return convolution(rader_length(p)) + 4 * p - 4; // x_0 added to p - 1 outputs, and X_0
}

std::uint64_t bluestein(std::uint64_t n)
{
    return convolution(bluestein_length(n)) + 2 * kComplexMul * n; // the chirp, before and after
}

} // namespace fcp::planner::report
