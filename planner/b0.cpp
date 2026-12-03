// B0 (include/fcp/planner/b0.hpp): the questions of the report's decision tree, in order.
// docs/planners/b0.md states them.
#include "fcp/planner/b0.hpp"

#include "builder.hpp"
#include "candidates.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/numtheory.hpp"

#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fcp::planner {

namespace {

constexpr std::uint64_t kMaxLength = std::uint64_t{1} << 28; // docs/format.md, rule H3
constexpr std::uint64_t kLargestModule = 8;

tree module_node(std::uint64_t n) // n <= 8: the codelet, or the direct DFT for 1 and 6
{
    return is_fixed_radix(static_cast<unsigned>(n)) ? codelet_node(n) : direct_node(n);
}

tree tree_for(std::uint64_t n);

// N = p^k above 8: N1 = p and N2 = N / p, and N2 is asked again. The split N1 x N2 runs the passes
// of N2 first and the N1 butterflies over them last (DIT).
tree split_prime_power(std::uint64_t n, std::uint64_t p)
{
    std::uint64_t first = n; // what is left once no N2 is split any more
    while (first > kLargestModule && first != p) {
        first /= p;
    }
    std::vector<tree> passes{tree_for(first)};
    for (std::uint64_t done = first; done < n; done *= p) {
        passes.push_back(tree_for(p));
    }
    return join_split(std::move(passes));
}

tree tree_for(std::uint64_t n)
{
    if (n <= kLargestModule) {
        return module_node(n);
    }
    const std::uint64_t p = factor(n).front();
    if (p == n) {
        if (is_smooth7(n - 1)) {
            return join_rader(candidate::rader_unpadded, n, n - 1, tree_for(n - 1));
        }
        const std::uint64_t m = next_pow2(2 * n - 1);
        if (m > kMaxLength) {
            throw unlowerable(v1_limit::work_elems,
                              "fcp::planner::b0: Bluestein for " + std::to_string(n) +
                                  " needs M = " + std::to_string(m) + ", above 2^28");
        }
        return join_bluestein(n, m, tree_for(m));
    }
    std::uint64_t power = p; // the whole power of the smallest prime
    while (n / power % p == 0) {
        power *= p;
    }
    if (power == n) {
        return split_prime_power(n, p);
    }
    return gt_node(gt_variant::scratch, {tree_for(power), tree_for(n / power)});
}

} // namespace

tree b0_tree(std::uint64_t n)
{
    if (n == 0 || n > kMaxLength) {
        throw std::invalid_argument("fcp::planner::b0: n = " + std::to_string(n) +
                                    " is not in [1, 2^28]");
    }
    return with_kernel_depths(tree_for(n));
}

planned_tree b0(std::uint64_t n, bool inverse, bool in_place)
{
    tree chosen = b0_tree(n);
    format::plan lowered = lower(chosen, inverse, in_place);
    return {std::move(chosen), std::move(lowered)};
}

} // namespace fcp::planner
