// The candidates of docs/plan.md section 3 (candidates.hpp).
#include "candidates.hpp"

#include "builder.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/numtheory.hpp"

#include <algorithm>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <utility>

namespace fcp::planner {

namespace {

constexpr std::uint64_t kMaxPlanLength = std::uint64_t{1} << 28; // docs/format.md, rule H3

} // namespace

std::vector<std::uint64_t> proper_divisors(std::uint64_t n)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t d = 2; d <= n / d; ++d) {
        if (n % d == 0) {
            out.push_back(d);
            if (d != n / d) {
                out.push_back(n / d);
            }
        }
    }
    std::sort(out.rbegin(), out.rend());
    return out;
}

bool offers_padded(std::uint64_t n)
{
    return !is_smooth7(n);
}

std::vector<std::uint64_t> convolution_lengths(candidate kind, std::uint64_t n)
{
    const auto smooth_from = [](std::uint64_t lo) {
        return smooth7_in(lo, std::min(next_pow2(lo), kMaxPlanLength));
    };
    switch (kind) {
    case candidate::rader_unpadded:
        if (n > 2 && is_prime(n)) {
            return {n - 1};
        }
        return {};
    case candidate::rader_padded:
        if (offers_padded(n) && is_prime(n)) {
            return smooth_from(2 * n - 3);
        }
        return {};
    case candidate::bluestein:
        if (offers_padded(n)) {
            return smooth_from(2 * n - 1);
        }
        return {};
    case candidate::codelet:
    case candidate::direct:
    case candidate::cooley_tukey:
    case candidate::good_thomas:
    case candidate::adapter:
        break;
    }
    throw std::invalid_argument("fcp::planner::convolution_lengths: not a convolution");
}

tree join_split(std::vector<tree> passes)
{
    std::vector<unsigned> radices;
    for (const tree &p : passes) {
        radices.push_back(static_cast<unsigned>(p.n));
    }
    return stockham_passes_node(std::move(radices), split_order::dit, std::move(passes));
}

tree join_gt(std::vector<tree> factors)
{
    std::vector<tree> flat;
    for (tree &f : factors) {
        if (f.kind == candidate::good_thomas && f.variant == gt_variant::scratch) {
            std::move(f.children.begin(), f.children.end(), std::back_inserter(flat));
        } else {
            flat.push_back(std::move(f));
        }
    }
    return gt_node(gt_variant::scratch, std::move(flat));
}

bool can_fuse(const tree &second)
{
    return second.kind == candidate::cooley_tukey && second.order == split_order::dit &&
           second.radices[0] <= kRadixMax && is_fixed_radix(second.radices[0]) &&
           (second.children.empty() || second.children[0].kind == candidate::codelet);
}

tree join_rader(candidate form, std::uint64_t p, std::uint64_t m, const tree &transform)
{
    const bool fuse = can_fuse(transform);
    return form == candidate::rader_unpadded
               ? rader_a_node(p, transform, transform, std::nullopt, fuse)
               : rader_b_node(p, m, transform, transform, std::nullopt, fuse);
}

tree join_bluestein(std::uint64_t n, std::uint64_t m, const tree &transform)
{
    return bluestein_node(n, m, transform, transform);
}

} // namespace fcp::planner
