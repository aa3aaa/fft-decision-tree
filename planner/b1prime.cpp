// B1' (include/fcp/planner/b1prime.hpp): the closed forms of the executed counts. The DP is a stub
// that throws not_implemented.
#include "fcp/planner/b1prime.hpp"

#include "b1prime_dp.hpp"
#include "builder.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/validate.hpp"

#include <cstddef>
#include <stdexcept>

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

// ---- The DP (a stub) ----------------------------------------------------------------------------

namespace {

[[noreturn]] void pending()
{
    throw not_implemented("fcp::planner::b1prime: not implemented yet (M2 PR P10)");
}

} // namespace

count_dp::count_dp(const count_rules &)
{
    pending();
}

std::uint64_t count_dp::cost(std::uint64_t)
{
    pending();
}

tree count_dp::best(std::uint64_t)
{
    pending();
}

counted_tree b1prime_tree(std::uint64_t)
{
    pending();
}

planned_tree b1prime(std::uint64_t, bool, bool)
{
    pending();
}

} // namespace fcp::planner
