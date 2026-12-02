// B1' (include/fcp/planner/b1prime.hpp): the closed forms of the executed counts, and the DP over N
// that minimises them. docs/planners/b1prime.md derives both.
#include "fcp/planner/b1prime.hpp"

#include "b1prime_dp.hpp"
#include "builder.hpp"
#include "candidates.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/validate.hpp"

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fcp::planner {

// ---- The closed forms ---------------------------------------------------------------------------

count_rules executed_rules()
{
    count_rules rules;
    for (const unsigned r : kFixedRadices) {
        rules.codelet[r] = codelet_counts(r, 0, false);
        rules.twiddled[r] = codelet_counts(r, format::kDftTwIn, false);
    }
    rules.generic_term = {4, 4, 0};
    rules.cmul = {2, 4, 0};
    rules.addb = {2, 0, 0};
    return rules;
}

namespace {

op_count direct_count(std::uint64_t n, const count_rules &rules)
{
    return n == 1 ? op_count{} : (n * n) * rules.generic_term; // n = 1 is a COPY
}

// A split. The twiddle-free pass is the first under DIT and the last under DIF; `fused`: a Rader
// kernel is folded into it, so it is twiddled like the others (pass 1 is then a codelet).
op_count split_count(const tree &t, const count_rules &rules, bool fused)
{
    const std::size_t k = t.radices.size();
    const std::size_t free_pass = t.order == split_order::dit ? 0 : k - 1;
    op_count sum;
    for (std::size_t i = 0; i < k; ++i) {
        const std::uint64_t r = t.radices[i];
        const tree *own = nullptr; // the pass's tree, if t writes it out (tree.hpp: 0, 1 or k are)
        if (t.children.size() == k) {
            own = &t.children[i];
        } else if (t.children.size() == 1 && i == free_pass) {
            own = &t.children[0];
        }
        const bool codelet = own != nullptr ? own->kind == candidate::codelet
                                            : is_fixed_radix(static_cast<unsigned>(r));
        const bool twiddled = fused || i != free_pass;
        op_count pass;
        if (codelet) {
            pass = twiddled ? rules.twiddled[r] : rules.codelet[r];
        } else {
            pass = own != nullptr ? tree_count(*own, rules) : direct_count(r, rules);
            if (twiddled) {
                pass = pass + r * rules.cmul;
            }
        }
        sum = sum + (t.n / r) * pass;
    }
    return sum;
}

} // namespace

op_count tree_count(const tree &t, const count_rules &rules)
{
    const auto count = [&](std::size_t child) { return tree_count(t.children[child], rules); };
    switch (t.kind) {
    case candidate::codelet:
        return rules.codelet[t.n];
    case candidate::direct:
        return direct_count(t.n, rules);
    case candidate::cooley_tukey:
        return split_count(t, rules, false);
    case candidate::good_thomas: {
        op_count sum;
        for (const tree &c : t.children) {
            sum = sum + (t.n / c.n) * tree_count(c, rules);
        }
        return sum;
    }
    case candidate::rader_unpadded:
    case candidate::rader_padded:
        return count(0) + t.n * rules.addb +
               (t.fuse ? split_count(t.children[1], rules, true) : count(1) + t.m * rules.cmul);
    case candidate::bluestein:
        return count(0) + count(1) + (2 * t.n + t.m) * rules.cmul;
    case candidate::adapter:
        return count(0);
    }
    throw std::logic_error("fcp::planner::tree_count: unknown kind");
}

op_count tree_count(const tree &t)
{
    validate_tree(t);
    return tree_count(t, executed_rules());
}

// ---- The DP -------------------------------------------------------------------------------------

namespace {

// Keeps the first of the cheapest, so the order of the calls breaks the ties.
template <class Choice> void offer(std::optional<Choice> &best, const std::optional<Choice> &c)
{
    if (c && (!best || c->cost < best->cost)) {
        best = c;
    }
}

template <class Choice>
std::optional<Choice> least(std::initializer_list<std::optional<Choice>> in_order)
{
    std::optional<Choice> best;
    for (const std::optional<Choice> &c : in_order) {
        offer(best, c);
    }
    return best;
}

} // namespace

count_dp::count_dp(const count_rules &rules) : rules_(rules)
{
    for (const unsigned r : kFixedRadices) {
        if (objective(rules.twiddled[r]) != objective(rules.codelet[r] + r * rules.cmul)) {
            throw std::logic_error("fcp::planner::count_dp: the twiddled codelet of radix " +
                                   std::to_string(r) + " does not cost its codelet and " +
                                   std::to_string(r) + " CMULs, so a DP over N is not exact");
        }
    }
}

count_dp::choice count_dp::any(std::uint64_t n)
{
    const entry &e = at(n);
    return least({e.leaf, e.split, e.good_thomas, e.convolution}).value();
}

std::optional<count_dp::choice> count_dp::pass(std::uint64_t n)
{
    const entry &e = at(n);
    return least({e.leaf, e.good_thomas, e.convolution});
}

count_dp::choice count_dp::first_factor(std::uint64_t n)
{
    const entry &e = at(n);
    return least({e.leaf, e.split, e.convolution}).value();
}

count_dp::choice count_dp::later_passes(std::uint64_t n)
{
    return least({pass(n), at(n).split}).value();
}

const count_dp::entry &count_dp::at(std::uint64_t n)
{
    if (const auto known = entries_.find(n); known != entries_.end()) {
        return known->second;
    }
    const std::uint64_t cmul = objective(rules_.cmul);
    const std::uint64_t addb = objective(rules_.addb);
    entry e; // filled here and inserted at the end: the recursion below inserts too
    if (n <= kRadixMax) {
        if (is_fixed_radix(static_cast<unsigned>(n))) {
            offer(e.leaf, {choice{objective(rules_.codelet[n]), candidate::codelet, 0}});
        }
        offer(e.leaf, {choice{objective(direct_count(n, rules_)), candidate::direct, 0}});
    }
    const std::vector<std::uint64_t> divisors = proper_divisors(n);
    for (const std::uint64_t a : divisors) { // the largest first pass first
        if (const std::optional<choice> first = pass(a)) {
            const std::uint64_t b = n / a;
            offer(e.split, {choice{b * first->cost + a * later_passes(b).cost + n * cmul,
                                   candidate::cooley_tukey, a}});
        }
    }
    for (auto a = divisors.rbegin(); a != divisors.rend(); ++a) { // the smallest first factor first
        const std::uint64_t b = n / *a;
        if (std::gcd(*a, b) == 1) {
            offer(e.good_thomas, {choice{b * first_factor(*a).cost + *a * any(b).cost,
                                         candidate::good_thomas, *a}});
        }
    }
    for (const candidate rader : {candidate::rader_unpadded, candidate::rader_padded}) {
        for (const std::uint64_t m : convolution_lengths(rader, n)) {
            offer(e.convolution, {choice{2 * any(m).cost + m * cmul + n * addb, rader, m}});
        }
    }
    for (const std::uint64_t m : convolution_lengths(candidate::bluestein, n)) {
        offer(e.convolution,
              {choice{2 * any(m).cost + (2 * n + m) * cmul, candidate::bluestein, m}});
    }
    return entries_.emplace(n, e).first->second; // a reference into the map outlives its rehashes
}

tree count_dp::build(std::uint64_t n, const choice &c)
{
    switch (c.kind) {
    case candidate::codelet:
        return codelet_node(n);
    case candidate::direct:
        return direct_node(n);
    case candidate::cooley_tukey: {
        std::vector<tree> passes;
        std::uint64_t left = n;
        choice next = c;
        while (next.kind == candidate::cooley_tukey) {
            passes.push_back(build(next.part, pass(next.part).value()));
            left /= next.part;
            next = later_passes(left);
        }
        passes.push_back(build(left, next));
        return join_split(std::move(passes));
    }
    case candidate::good_thomas: {
        std::vector<tree> factors;
        factors.push_back(build(c.part, first_factor(c.part)));
        factors.push_back(best(n / c.part));
        return join_gt(std::move(factors));
    }
    case candidate::rader_unpadded:
    case candidate::rader_padded:
        return join_rader(c.kind, n, c.part, best(c.part));
    case candidate::bluestein:
        return join_bluestein(n, c.part, best(c.part));
    case candidate::adapter:
        break;
    }
    throw std::logic_error("fcp::planner::count_dp: a choice that is never offered");
}

std::uint64_t count_dp::cost(std::uint64_t n)
{
    return any(n).cost;
}

tree count_dp::best(std::uint64_t n)
{
    return build(n, any(n));
}

// ---- B1' ----------------------------------------------------------------------------------------

counted_tree b1prime_tree(std::uint64_t n)
{
    if (n == 0 || n > (std::uint64_t{1} << 28)) {
        throw std::invalid_argument("fcp::planner::b1prime: n = " + std::to_string(n) +
                                    " is not in [1, 2^28]");
    }
    count_dp dp(executed_rules());
    counted_tree out;
    out.chosen = with_kernel_depths(dp.best(n));
    out.count = tree_count(out.chosen);
    if (objective(out.count) != dp.cost(n)) {
        throw std::logic_error("fcp::planner::b1prime: the tree for n = " + std::to_string(n) +
                               " costs " + std::to_string(objective(out.count)) +
                               ", but the DP says " + std::to_string(dp.cost(n)));
    }
    return out;
}

planned_tree b1prime(std::uint64_t n, bool inverse, bool in_place)
{
    tree chosen = b1prime_tree(n).chosen;
    format::plan plan = lower(chosen, inverse, in_place);
    return {std::move(chosen), std::move(plan)};
}

} // namespace fcp::planner
