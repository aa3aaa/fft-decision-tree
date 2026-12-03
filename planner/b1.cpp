// B1 (include/fcp/planner/b1.hpp): the DP over N that minimises the report's formulas
// (report_costs.hpp). docs/planners/b1.md derives it.
#include "fcp/planner/b1.hpp"

#include "builder.hpp"
#include "candidates.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/numtheory.hpp"
#include "report_costs.hpp"

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fcp::planner {

namespace {

constexpr std::uint64_t kMaxLength = std::uint64_t{1} << 28; // docs/format.md, rule H3
constexpr std::uint64_t kLargestModule = 8;

std::vector<std::uint64_t> prime_powers(std::uint64_t n)
{
    std::vector<std::uint64_t> out;
    std::uint64_t last = 0;
    for (const std::uint64_t p : factor(n)) {
        if (p == last) {
            out.back() *= p;
        } else {
            out.push_back(p);
        }
        last = p;
    }
    return out;
}

// The state is the length alone: the formulas charge a node the same wherever it stands.
class report_dp {
  public:
    std::uint64_t cost(std::uint64_t n)
    {
        return at(n).cost;
    }

    tree best(std::uint64_t n)
    {
        const choice c = at(n);
        switch (c.kind) {
        case candidate::codelet:
            return codelet_node(n);
        case candidate::direct:
            return direct_node(n);
        case candidate::cooley_tukey: {
            std::vector<tree> passes;
            for (std::uint64_t left = n; left > 1;) {
                const std::uint64_t r = left == n ? c.part : stages(left).part;
                passes.push_back(pass(r));
                left /= r;
            }
            return join_split(std::move(passes));
        }
        case candidate::rader_padded:
            return join_rader(c.kind, n, c.part, best(c.part));
        case candidate::good_thomas: // offered, but never the cheapest (b1.md section 3)
        case candidate::bluestein:
        case candidate::rader_unpadded: // never offered
        case candidate::adapter:
            break;
        }
        throw std::logic_error("fcp::planner::b1: a choice that is never the cheapest");
    }

  private:
    struct choice {
        std::uint64_t cost;
        candidate kind;
        std::uint64_t part; // the first radix of a split, the length of a convolution
    };
    struct first_stage {
        std::uint64_t cost; // of all the stages
        std::uint64_t part; // the radix of the first
    };

    // Keeps the first of the cheapest, so the order of the calls breaks the ties.
    static void offer(std::optional<choice> &best, const choice &c)
    {
        if (!best || c.cost < best->cost) {
            best = c;
        }
    }

    // Whether a split may have a pass of radix r, and what one of its transforms costs without the
    // twiddles: the report's butterfly where one op can run it, and above that a prime's own plan.
    std::optional<std::uint64_t> pass_cost(std::uint64_t r)
    {
        if (r <= kRadixMax) {
            return report::butterfly(r);
        }
        if (is_prime(r)) {
            return cost(r);
        }
        return std::nullopt;
    }

    tree pass(std::uint64_t r)
    {
        if (r > kRadixMax) {
            return best(r);
        }
        return is_fixed_radix(static_cast<unsigned>(r)) ? codelet_node(r) : direct_node(r);
    }

    std::optional<first_stage> stage_first(std::uint64_t n, std::uint64_t r)
    {
        const std::optional<std::uint64_t> transform = pass_cost(r);
        if (!transform) {
            return std::nullopt;
        }
        const std::uint64_t rest = n == r ? 0 : r * stages(n / r).cost;
        return first_stage{n / r * (*transform + report::twiddles(r)) + rest, r};
    }

    // The cheapest split of n into two stages or more, the largest first radix first where they
    // tie. None for a prime.
    std::optional<first_stage> split(std::uint64_t n)
    {
        std::optional<first_stage> least;
        for (const std::uint64_t r : proper_divisors(n)) {
            const std::optional<first_stage> c = stage_first(n, r);
            if (c && (!least || c->cost < least->cost)) {
                least = c;
            }
        }
        return least;
    }

    // The same with one stage of radix n as well: what may follow a first stage. n > 1.
    first_stage stages(std::uint64_t n)
    {
        if (const auto known = stages_.find(n); known != stages_.end()) {
            return known->second;
        }
        std::optional<first_stage> least = split(n);
        if (const std::optional<first_stage> one = stage_first(n, n);
            one && (!least || one->cost < least->cost)) {
            least = one;
        }
        stages_.emplace(n, least.value()); // there is one: every prime has a pass
        return *least;
    }

    choice at(std::uint64_t n)
    {
        if (const auto known = choices_.find(n); known != choices_.end()) {
            return known->second;
        }
        std::optional<choice> least;
        if (n <= kLargestModule) {
            const bool codelet = is_fixed_radix(static_cast<unsigned>(n));
            least = choice{n == 1 ? 0 : stages(n).cost,
                           codelet ? candidate::codelet : candidate::direct, 0};
        } else if (is_prime(n)) {
            if (n <= kRadixMax) {
                offer(least, {report::direct_dft(n), candidate::direct, 0});
            }
            if (const std::uint64_t l = report::rader_length(n); l <= kMaxLength) {
                offer(least, {report::rader_padded(n), candidate::rader_padded, l});
            }
            if (const std::uint64_t m = report::bluestein_length(n); m <= kMaxLength) {
                offer(least, {report::bluestein(n), candidate::bluestein, m});
            }
            if (!least) {
                throw unlowerable(v1_limit::work_elems, "fcp::planner::b1: every convolution for " +
                                                            std::to_string(n) +
                                                            " is longer than 2^28");
            }
        } else {
            const first_stage c = split(n).value();
            offer(least, {c.cost, candidate::cooley_tukey, c.part});
            const std::vector<std::uint64_t> coprime = prime_powers(n);
            if (coprime.size() > 1) {
                offer(least, {report::good_thomas(coprime), candidate::good_thomas, 0});
            }
        }
        choices_.emplace(n, least.value());
        return *least;
    }

    // Looked up, never iterated.
    std::unordered_map<std::uint64_t, first_stage> stages_;
    std::unordered_map<std::uint64_t, choice> choices_;
};

} // namespace

costed_tree b1_tree(std::uint64_t n)
{
    if (n == 0 || n > kMaxLength) {
        throw std::invalid_argument("fcp::planner::b1: n = " + std::to_string(n) +
                                    " is not in [1, 2^28]");
    }
    report_dp dp;
    const std::uint64_t cost = dp.cost(n);
    return {with_kernel_depths(dp.best(n)), cost};
}

planned_tree b1(std::uint64_t n, bool inverse, bool in_place)
{
    tree chosen = b1_tree(n).chosen;
    format::plan lowered = lower(chosen, inverse, in_place);
    return {std::move(chosen), std::move(lowered)};
}

} // namespace fcp::planner
