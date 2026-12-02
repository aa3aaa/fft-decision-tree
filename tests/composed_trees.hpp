// Trees of one length for the sweeps over composed plans: two plain ones (base and alt), and a
// fixed list of every family over every other (enumeration). compose_test.cpp and the exit sweep
// (exit_plans.hpp) run them. The builders are those of tree.hpp; only the pass list is the
// planner's (dit_passes).
#pragma once

#include "passes.hpp"

#include "fcp/planner/compose.hpp"
#include "fcp/planner/numtheory.hpp"
#include "fcp/planner/tree.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace fcp::test {

using namespace fcp::planner;

inline bool fixed_radix(std::uint64_t r)
{
    return r == 2 || r == 3 || r == 4 || r == 5 || r == 7 || r == 8 || r == 16;
}

inline tree leaf_of(std::uint64_t n)
{
    return fixed_radix(n) ? codelet_node(n) : direct_node(n);
}

inline std::vector<std::uint64_t> smooth_m(std::uint64_t lo)
{
    return smooth7_in(lo, next_pow2(lo));
}

// The prime powers n is a product of, ascending by prime.
inline std::vector<std::uint64_t> prime_powers(std::uint64_t n)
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

using maker = std::function<tree(std::uint64_t)>;

// The split of n into radices, each pass a leaf where one op can do it and else large(r).
inline tree split_of(const std::vector<std::uint64_t> &radices, split_order order,
                     const maker &large)
{
    std::vector<unsigned> r;
    std::vector<tree> passes;
    for (const std::uint64_t f : radices) {
        r.push_back(static_cast<unsigned>(f));
        passes.push_back(f <= 64 ? leaf_of(f) : large(f));
    }
    return stockham_passes_node(r, order, passes);
}

inline std::vector<std::uint64_t> radices_of(const std::vector<pass_step> &steps)
{
    std::vector<std::uint64_t> out;
    for (const pass_step &s : steps) {
        out.push_back(s.r);
    }
    return out;
}

inline tree gt_of(const std::vector<std::uint64_t> &factors, const maker &child)
{
    std::vector<tree> c;
    for (const std::uint64_t f : factors) {
        c.push_back(child(f));
    }
    return gt_node(gt_variant::scratch, c);
}

// A plain tree for n: a leaf up to 64, Rader (b) at the smallest M for a larger prime, and else
// DIT over the planner's pass list with such blocks on the passes above 64.
inline tree base(std::uint64_t n)
{
    if (n <= 64) {
        return leaf_of(n);
    }
    if (is_prime(n)) {
        const std::uint64_t m = smooth_m(2 * n - 3).front();
        return rader_b_node(n, m, base(m), base(m));
    }
    return split_of(radices_of(dit_passes(n)), split_order::dit, base);
}

// Another one, of other families where n has them: Good-Thomas by prime powers, DIF by primes for
// a prime power, Rader (a) for an odd prime, Bluestein for 2.
inline tree alt(std::uint64_t n)
{
    if (n == 2) {
        return bluestein_node(2, 3, base(3), base(3));
    }
    if (is_prime(n)) {
        return rader_a_node(n, base(n - 1), base(n - 1));
    }
    const std::vector<std::uint64_t> powers = prime_powers(n);
    if (powers.size() > 1) {
        return gt_of(powers, base);
    }
    return split_of(factor(n), split_order::dif, base);
}

// Whether a Rader node over this second transform may fold its kernel into it (tree.hpp).
inline bool foldable(const tree &second)
{
    return second.kind == candidate::cooley_tukey && second.order == split_order::dit &&
           fixed_radix(second.radices[0]) &&
           (second.children.empty() || second.children[0].kind == candidate::codelet);
}

// The trees of N the sweeps run, every family over every other at the top two levels or so. Each
// once, K recorded.
inline std::vector<tree> enumeration(std::uint64_t N)
{
    std::vector<tree> out;
    std::set<std::string> seen;
    const auto add = [&](const tree &t) {
        tree k = with_kernel_depths(t);
        if (seen.insert(to_text(k)).second) {
            out.push_back(std::move(k));
        }
    };
    const auto split2 = [&](std::uint64_t a, std::uint64_t b, split_order order, const tree &x,
                            const tree &y) {
        add(stockham_passes_node({static_cast<unsigned>(a), static_cast<unsigned>(b)}, order,
                                 {x, y}));
    };
    if (fixed_radix(N)) {
        add(codelet_node(N));
    }
    if (N <= 64) {
        add(direct_node(N));
    }
    for (std::uint64_t a = 2; a < N; ++a) {
        if (N % a != 0) {
            continue;
        }
        const std::uint64_t b = N / a;
        for (const split_order order : {split_order::dit, split_order::dif}) {
            split2(a, b, order, base(a), base(b));
            split2(a, b, order, alt(a), base(b));
            split2(a, b, order, base(a), alt(b));
        }
        if (std::gcd(a, b) == 1) {
            add(gt_node(gt_variant::scratch, {base(a), base(b)}));
            add(gt_node(gt_variant::scratch, {alt(a), alt(b)}));
        }
    }
    std::vector<std::uint64_t> primes = factor(N);
    if (primes.size() > 1) {
        for (int pass = 0; pass < 2; ++pass) {
            add(split_of(primes, split_order::dit, base));
            add(split_of(primes, split_order::dif, base));
            std::reverse(primes.begin(), primes.end());
        }
    }
    std::vector<std::uint64_t> powers = prime_powers(N);
    if (powers.size() > 1) {
        add(gt_of(powers, base));
        if (powers.size() > 2) {
            const tree inner = gt_of({powers[0], powers[1]}, base);
            std::vector<tree> c{inner};
            for (std::size_t i = 2; i < powers.size(); ++i) {
                c.push_back(base(powers[i]));
            }
            add(gt_node(gt_variant::scratch, c));
        }
        std::reverse(powers.begin(), powers.end());
        add(gt_of(powers, base));
    }
    const auto convolutions = [&](std::uint64_t M, const auto &make) {
        add(make(base(M), base(M), false));
        add(make(alt(M), base(M), false));
        add(make(base(M), alt(M), false));
        if (foldable(base(M))) {
            add(make(alt(M), base(M), true));
        }
    };
    const auto both_ends = [](std::uint64_t lo) {
        const std::vector<std::uint64_t> all = smooth_m(lo);
        return std::set<std::uint64_t>{all.front(), all.back()};
    };
    if (N > 2 && is_prime(N)) {
        convolutions(N - 1, [&](const tree &a, const tree &b, bool fuse) {
            return rader_a_node(N, a, b, std::nullopt, fuse);
        });
        for (const std::uint64_t M : both_ends(2 * N - 3)) {
            convolutions(M, [&](const tree &a, const tree &b, bool fuse) {
                return rader_b_node(N, M, a, b, std::nullopt, fuse);
            });
        }
    }
    for (const std::uint64_t M : both_ends(2 * N - 1)) {
        convolutions(
            M, [&](const tree &a, const tree &b, bool) { return bluestein_node(N, M, a, b); });
    }
    add(adapter_node(adapter_kind::to_scratch, base(N)));
    add(adapter_node(adapter_kind::in_place_by_copy, base(N)));
    add(adapter_node(adapter_kind::to_scratch,
                     adapter_node(adapter_kind::in_place_by_copy, alt(N))));
    return out;
}

} // namespace fcp::test
