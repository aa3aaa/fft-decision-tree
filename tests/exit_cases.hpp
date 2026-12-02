// Which case of the exit sweep runs which N, and how many plans of each family it must run
// (docs/plan.md, the M2 row: every N from 2 to 4096 plus the stress set within the bound). One
// table drives the cases and the check that they cover everything (exit_test.cpp), so a length
// cannot leave the sweep unseen. exit_plans.hpp makes the plans.
//
// Test lengths (docs/prereg.md section 2) are in test_lengths() alone, which one case runs. The
// other cases are split in two tiers: `routine` runs in every routine test preset that builds the
// GoogleTest suite (fcp_exit_tests), `full` in the exit-full presets only (fcp_exit_full_tests).
#pragma once

#include "prereg_lengths.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <numeric>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::exit_sweep {

// The sweep runs 1 to kLast, and the stress lengths above it.
inline constexpr std::uint64_t kLast = 4096;

// Whether the one case over test lengths also runs every plan (exit_plans.hpp, every_plan_to_64) of
// its 26 lengths <= 64. Without it they keep their representatives, which every N has. The pinned
// counts of both settings are in exit_test.cpp, so this line is all there is to change.
inline constexpr bool kEveryPlanOfTestLengthsTo64 = true;

// ---- The families -------------------------------------------------------------------------------

// What a plan is counted under. The first kRepresentatives are the representatives every N runs
// where the family applies; `baseline` is one plan per landed registry entry and mode; the rest are
// the parts of every_plan_to_64.
enum family : std::size_t {
    stockham,        // M1's variants, for a 7-smooth N
    direct,          // the generic DFT, N <= 64
    split,           // DIT and DIF over the planner's pass list, for a composite N with a prime > 7
    gt,              // Good-Thomas, the first coprime split
    gt_variants,     // its direct and rotated forms, where both factors can be <= 64
    gt_powers,       // Good-Thomas over three or more prime powers at once
    rader,           // an odd prime
    bluestein,       // every N
    composed,        // trees no other family runs above 64: N = 4095 only
    baseline,        // the landed op-count planners
    every_stockham,  // every plan to 64, by entry point
    every_gt,        //
    every_rader,     //
    every_bluestein, //
    every_composed,  // and the composer's enumeration to 64, trees no entry point names
    kFamilies
};
inline constexpr std::size_t kRepresentatives = baseline;

inline constexpr std::array<const char *, kFamilies> kFamilyNames = {
    "stockham",    "direct",          "split",         "gt",       "gt_variants",    "gt_powers",
    "rader",       "bluestein",       "composed",      "baseline", "every_stockham", "every_gt",
    "every_rader", "every_bluestein", "every_composed"};

using counts = std::array<std::size_t, kFamilies>;

inline counts &operator+=(counts &a, const counts &b)
{
    for (std::size_t i = 0; i < kFamilies; ++i) {
        a[i] += b[i];
    }
    return a;
}

// ---- The representatives each N must run --------------------------------------------------------

// Plans per family that representatives() must make for N, the baselines left out, worked out from
// N's factors by trial division. It shares nothing with exit_plans.hpp, which makes the trees and
// drops equal ones, nor with the planner's number theory, so a family the generator skips shows up
// as a difference.
namespace expect {

inline std::vector<std::uint64_t> primes_of(std::uint64_t n)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t p = 2; p * p <= n; ++p) {
        for (; n % p == 0; n /= p) {
            out.push_back(p);
        }
    }
    if (n > 1) {
        out.push_back(n);
    }
    return out;
}

inline std::uint64_t largest_prime(std::uint64_t n)
{
    return n == 1 ? 1 : primes_of(n).back();
}

// The smallest 7-smooth length and the smallest power of two that are >= lo.
inline std::uint64_t smallest_smooth(std::uint64_t lo)
{
    while (largest_prime(lo) > 7) {
        ++lo;
    }
    return lo;
}

inline std::uint64_t power_of_two(std::uint64_t lo)
{
    std::uint64_t m = 1;
    while (m < lo) {
        m *= 2;
    }
    return m;
}

// Whether `fuse` changes form (a)'s plan for p at some level, with nested blocks of form (b) or
// (a): the innermost transform must be longer than one op and start with a codelet.
inline bool fuses(std::uint64_t p, bool nested_b)
{
    const std::uint64_t m = p - 1;
    const std::uint64_t q = largest_prime(m);
    if (q > 64) {
        return nested_b || fuses(q, false); // form (b)'s M is above 64 and 7-smooth
    }
    return m > 64 && q <= 7;
}

// 4 for plan(), and per radix order DIT and DIF in both directions, out of place and IN_PLACE, and
// IN_PLACE with the copy ending for an odd number of passes.
inline std::size_t stockham_plans(std::uint64_t n)
{
    if (n == 1) {
        return 4;
    }
    std::vector<std::uint64_t> largest_first;
    std::uint64_t rest = n;
    for (const std::uint64_t r : {16u, 8u, 7u, 5u, 4u, 3u, 2u}) {
        for (; rest % r == 0; rest /= r) {
            largest_first.push_back(r);
        }
    }
    std::set<std::vector<std::uint64_t>> orders{largest_first, primes_of(n)};
    orders.insert({largest_first.rbegin(), largest_first.rend()});
    std::size_t out = 4;
    for (const std::vector<std::uint64_t> &o : orders) {
        out += 2 * 2 * (o.size() % 2 == 1 ? 3 : 2);
    }
    return out;
}

inline counts representatives(std::uint64_t n)
{
    const std::vector<std::uint64_t> primes = primes_of(n);
    const std::size_t distinct = std::set<std::uint64_t>(primes.begin(), primes.end()).size();
    const bool smooth = largest_prime(n) <= 7;
    counts out{};
    out[stockham] = smooth ? stockham_plans(n) : 0;
    out[direct] = n <= 64 ? 4 : 0;
    out[split] = !smooth && primes.size() > 1 ? 2 * 4 : 0;
    out[gt] = distinct > 1 ? 4 : 0;
    for (std::uint64_t a = 2; a <= 64 && out[gt_variants] == 0; ++a) {
        if (n % a == 0 && n / a > 1 && n / a <= 64 && std::gcd(a, n / a) == 1) {
            out[gt_variants] = 2 + 4; // direct has no IN_PLACE form
        }
    }
    out[gt_powers] = distinct > 2 ? 4 : 0;
    if (n > 2 && primes.size() == 1) {
        std::size_t trees = fuses(n, false) ? 2 : 1; // form (a)
        trees += largest_prime(n - 1) > 64 ? 2 : 0;  // with the nested blocks of form (b)
        for (const std::uint64_t m :
             std::set{smallest_smooth(2 * n - 3), power_of_two(2 * n - 3)}) {
            trees += m > 64 ? 2 : 1; // form (b)
        }
        out[rader] = 4 * trees;
    }
    out[bluestein] = smallest_smooth(2 * n - 1) == power_of_two(2 * n - 1) ? 4 : 8;
    out[composed] = n == 4095 ? 4 + 4 + 2 : 0;
    return out;
}

inline counts representatives(std::span<const std::uint64_t> ns)
{
    counts out{};
    for (const std::uint64_t n : ns) {
        out += representatives(n);
    }
    return out;
}

} // namespace expect

// ---- The cases ----------------------------------------------------------------------------------

enum class tier : std::uint8_t { routine, full };

struct sweep_case {
    std::string name; // the last part of its ctest name
    tier runs_in = tier::routine;
    std::vector<std::uint64_t> ns;
    bool every_plan = false; // also every_plan_to_64 of each N
};

// v, which is ascending, dealt into k lists from the largest down, back and forth: number i goes to
// column i % k of row i / k, and odd rows run backwards. The reference costs n^2, so the lists come
// out even.
inline std::vector<std::vector<std::uint64_t>> deal(const std::vector<std::uint64_t> &v,
                                                    std::size_t k)
{
    std::vector<std::vector<std::uint64_t>> out(k);
    for (std::size_t i = 0; i < v.size(); ++i) {
        const std::size_t column = i % k;
        out[i / k % 2 == 1 ? k - 1 - column : column].push_back(v[v.size() - 1 - i]);
    }
    return out;
}

inline std::string numbered(const std::string &prefix, std::size_t i, std::size_t digits)
{
    const std::string s = std::to_string(i);
    return prefix + std::string(digits - std::min(digits, s.size()), '0') + s;
}

// The unlisted and train lengths in [lo, hi].
inline std::vector<std::uint64_t> plain_lengths(std::uint64_t lo, std::uint64_t hi)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t n = lo; n <= hi; ++n) {
        const prereg::split s = prereg::split_of(n);
        if (s == prereg::split::unlisted || s == prereg::split::train) {
            out.push_back(n);
        }
    }
    return out;
}

inline std::vector<std::uint64_t> stress_lengths()
{
    return prereg::lengths_in(1, 1u << 20, prereg::split::stress);
}

// The number of buckets over 513 to 4096, and the one in the routine tier: of its 14 lengths, three
// are primes, two are 7-smooth and two have a Good-Thomas split into factors <= 64.
inline constexpr std::size_t kBuckets = 256;
inline constexpr std::size_t kRoutineBucket = 180;

// Every case that plans lengths, but for the one over the test lengths.
inline std::vector<sweep_case> non_test_cases()
{
    std::vector<sweep_case> out;
    out.push_back({"to64", tier::routine, plain_lengths(1, 64), true});
    const auto mid = deal(plain_lengths(65, 512), 2);
    for (std::size_t i = 0; i < mid.size(); ++i) {
        out.push_back({"to512_" + std::to_string(i), tier::routine, mid[i]});
    }
    const auto buckets = deal(plain_lengths(513, kLast), kBuckets);
    for (std::size_t i = 0; i < buckets.size(); ++i) {
        out.push_back(
            {numbered("b", i, 3), i == kRoutineBucket ? tier::routine : tier::full, buckets[i]});
    }
    for (const std::uint64_t n : stress_lengths()) {
        out.push_back({"n" + std::to_string(n), n <= 2 * kLast ? tier::routine : tier::full, {n}});
    }
    return out;
}

// The cases of one tier, by name.
inline std::vector<std::string> case_names(tier t)
{
    std::vector<std::string> out;
    for (const sweep_case &c : non_test_cases()) {
        if (c.runs_in == t) {
            out.push_back(c.name);
        }
    }
    return out;
}

inline const sweep_case &find_case(const std::string &name)
{
    static const std::vector<sweep_case> all = non_test_cases();
    const auto it =
        std::find_if(all.begin(), all.end(), [&](const sweep_case &c) { return c.name == name; });
    if (it == all.end()) {
        throw std::out_of_range("exit sweep: no case named " + name);
    }
    return *it;
}

// The lengths of the one case that runs test lengths: all of them up to kLast.
inline std::vector<std::uint64_t> test_lengths()
{
    const std::set<std::uint64_t> &all = prereg::test_lengths();
    return {all.begin(), all.upper_bound(kLast)};
}

// ---- The reference above 16384 ------------------------------------------------------------------

// The lengths of lengths.tsv on which docs/prereg.md section 4 has the double-double FFT, the
// reference above this length, agree with the naive sum, the reference up to it
// (exit_reference_test.cpp; no plan runs there).
inline constexpr std::uint64_t kNaiveUpTo = 16384;

// The train and stress lengths, in eight cases r0 to r7.
inline std::vector<sweep_case> reference_cases()
{
    std::vector<std::uint64_t> ns;
    for (const auto &[n, s] : prereg::lengths()) {
        if (n <= kNaiveUpTo && (s == prereg::split::train || s == prereg::split::stress)) {
            ns.push_back(n);
        }
    }
    std::vector<sweep_case> out;
    const auto lists = deal(ns, 8);
    for (std::size_t i = 0; i < lists.size(); ++i) {
        out.push_back({"r" + std::to_string(i), tier::full, lists[i]});
    }
    return out;
}

// The test lengths, in one case.
inline std::vector<std::uint64_t> reference_test_lengths()
{
    const std::set<std::uint64_t> &all = prereg::test_lengths();
    return {all.begin(), all.upper_bound(kNaiveUpTo)};
}

} // namespace fcp::exit_sweep
