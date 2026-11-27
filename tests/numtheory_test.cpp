// Number theory for the planner (include/fcp/planner/numtheory.hpp), against brute force and
// against the candidate-M table of the M2 design (section 0). No case here plans a length.
#include "fcp/planner.hpp"
#include "fcp/planner/numtheory.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace fcp::planner;

// The order of g in the multiplicative group modulo the prime p, by stepping through its powers.
// p < 2^17 and g < 2^15 keep every product inside 32 bits.
std::uint32_t order_by_steps(std::uint32_t g, std::uint32_t p)
{
    std::uint32_t x = g % p;
    std::uint32_t k = 1;
    while (x != 1) {
        x = x * g % p;
        ++k;
    }
    return k;
}

bool prime_by_trial(std::uint64_t n)
{
    if (n < 2) {
        return false;
    }
    for (std::uint64_t d = 2; d * d <= n; ++d) {
        if (n % d == 0) {
            return false;
        }
    }
    return true;
}

bool smooth_by_division(std::uint64_t m)
{
    if (m == 0) {
        return false;
    }
    for (std::uint64_t q : {2u, 3u, 5u, 7u}) {
        while (m % q == 0) {
            m /= q;
        }
    }
    return m == 1;
}

// The smallest primitive root of every prime p < 2^16, and of 65537 and the primes the M2 review
// adds (98129, 6133, 13619, 619; 98129 is the large factor of 785032 = 785033 - 1, a B0 pin
// length's Rader convolution), is the smallest g whose powers reach 1 only at the (p - 1)-th:
// brute force, not the divisor test the planner uses. Failures are collected and reported once.
TEST(NumberTheory, PrimitiveRootIsSmallestGenerator)
{
    constexpr std::uint32_t kLimit = 1u << 16;
    std::vector<bool> composite(kLimit, false);
    std::vector<std::uint32_t> primes;
    for (std::uint32_t n = 2; n < kLimit; ++n) {
        if (composite[n]) {
            continue;
        }
        primes.push_back(n);
        for (std::uint64_t m = std::uint64_t{n} * n; m < kLimit; m += n) {
            composite[m] = true;
        }
    }
    ASSERT_EQ(primes.size(), 6542u); // pi(2^16)
    for (std::uint32_t q : {65537u, 98129u, 6133u, 13619u, 619u}) {
        ASSERT_TRUE(prime_by_trial(q)) << q;
        primes.push_back(q);
    }
    std::string failures;
    std::size_t failed = 0;
    std::size_t sieve_disagreements = 0;
    for (std::uint32_t n = 0; n < kLimit; ++n) {
        if (is_prime(n) != (n >= 2 && !composite[n])) {
            ++sieve_disagreements;
        }
    }
    EXPECT_EQ(sieve_disagreements, 0u) << "is_prime disagrees with the sieve below 2^16";
    for (std::uint32_t p : primes) {
        const std::uint64_t g = primitive_root(p);
        bool ok = g >= 1 && g < (p == 2 ? 2u : p) &&
                  order_by_steps(static_cast<std::uint32_t>(g), p) == p - 1;
        for (std::uint32_t h = 1; ok && h < g; ++h) {
            ok = order_by_steps(h, p) != p - 1;
        }
        if (!ok) {
            if (++failed <= 16) {
                failures += " p " + std::to_string(p) + " gave " + std::to_string(g) + ";";
            }
        }
    }
    EXPECT_EQ(failed, 0u) << failures;
    // The values the brute force gives, as a pin.
    EXPECT_EQ(primitive_root(2), 1u);
    EXPECT_EQ(primitive_root(3), 2u);
    EXPECT_EQ(primitive_root(7), 3u);
    EXPECT_EQ(primitive_root(65521), 17u);
    EXPECT_EQ(primitive_root(65537), 3u);
    EXPECT_EQ(primitive_root(98129), 3u);
    EXPECT_EQ(primitive_root(6133), 5u);
    EXPECT_EQ(primitive_root(13619), 2u);
    EXPECT_EQ(primitive_root(619), 2u);
    EXPECT_THROW(primitive_root(1), std::invalid_argument);
    EXPECT_THROW(primitive_root(65535), std::invalid_argument);
    EXPECT_THROW(primitive_root(4294967311u), std::invalid_argument); // a prime above 2^32
}

// The candidate convolution lengths M of docs/plan.md section 3 (candidates 6 and 7): the 7-smooth
// lengths in [2p - 3, next power of two] for padded Rader and in [2N - 1, next power of two] for
// Bluestein, for the stress lengths. The counts are the M2 design's table (section 0),
// recomputed independently before this test was written.
TEST(NumberTheory, SmoothCandidateCounts)
{
    struct row {
        const char *what;
        std::uint64_t n;
        std::uint64_t lo;
        std::uint64_t hi;
        std::size_t count;
        std::uint64_t smallest;
    };
    const row rows[] = {
        {"1031 padded Rader", 1031, 2059, 4096, 57, 2100},
        {"1031 Bluestein", 1031, 2061, 4096, 57, 2100},
        {"4097 Bluestein", 4097, 8193, 16384, 83, 8232},
        {"4079 padded Rader", 4079, 8155, 8192, 1, 8192},
        {"4079 Bluestein", 4079, 8157, 8192, 1, 8192},
        {"4095 Bluestein", 4095, 8189, 8192, 1, 8192},
        {"509 padded Rader", 509, 1015, 1024, 1, 1024},
        {"509 Bluestein", 509, 1017, 1024, 1, 1024},
        {"65537 padded Rader", 65537, 131071, 131072, 1, 131072},
        {"65537 Bluestein", 65537, 131073, 262144, 156, 131220},
    };
    for (const row &r : rows) {
        SCOPED_TRACE(r.what);
        fcp::prereg::require_non_test(r.n); // every one is a stress length
        const bool rader = std::string(r.what).find("Rader") != std::string::npos;
        if (rader) {
            EXPECT_TRUE(is_prime(r.n));
        }
        EXPECT_EQ(r.lo, rader ? 2 * r.n - 3 : 2 * r.n - 1);
        EXPECT_EQ(next_pow2(r.lo), r.hi);
        const std::vector<std::uint64_t> m = smooth7_in(r.lo, r.hi);
        ASSERT_EQ(m.size(), r.count);
        EXPECT_EQ(m.front(), r.smallest);
        EXPECT_EQ(m.back(), r.hi);
        std::vector<std::uint64_t> brute;
        for (std::uint64_t v = r.lo; v <= r.hi; ++v) {
            if (smooth_by_division(v)) {
                brute.push_back(v);
            }
        }
        EXPECT_EQ(m, brute);
    }
    // The whole list up to 20000 against division, and the edges.
    std::vector<std::uint64_t> brute;
    for (std::uint64_t v = 0; v <= 20000; ++v) {
        if (smooth_by_division(v)) {
            brute.push_back(v);
        }
        EXPECT_EQ(is_smooth7(v), smooth_by_division(v));
    }
    EXPECT_EQ(smooth7_in(0, 20000), brute);
    EXPECT_EQ(smooth7_in(1, 4096).size(), 248u);
    EXPECT_TRUE(smooth7_in(0, 0).empty());
    EXPECT_TRUE(smooth7_in(5, 4).empty());
    EXPECT_EQ(smooth7_in(1, 1), std::vector<std::uint64_t>{1});
    const std::vector<std::uint64_t> top = smooth7_in(~std::uint64_t{0} - 1000, ~std::uint64_t{0});
    for (std::uint64_t v : top) {
        EXPECT_TRUE(smooth_by_division(v)) << v;
    }
}

TEST(NumberTheory, FactorModInverseAndNextPowerOfTwo)
{
    std::size_t bad_factor = 0;
    for (std::uint64_t n = 1; n <= (1u << 14); ++n) {
        const std::vector<std::uint64_t> f = factor(n);
        std::uint64_t product = 1;
        bool ok = true;
        for (std::size_t i = 0; i < f.size(); ++i) {
            ok = ok && prime_by_trial(f[i]) && (i == 0 || f[i - 1] <= f[i]);
            product *= f[i];
        }
        if (!ok || product != n || is_prime(n) != (f.size() == 1)) {
            ++bad_factor;
        }
    }
    EXPECT_EQ(bad_factor, 0u);
    EXPECT_EQ(factor(12), (std::vector<std::uint64_t>{2, 2, 3}));
    EXPECT_TRUE(factor(1).empty());
    EXPECT_EQ(factor(98129 * 8), (std::vector<std::uint64_t>{2, 2, 2, 98129}));
    EXPECT_THROW(factor(0), std::invalid_argument);

    std::size_t bad_inverse = 0;
    for (std::uint64_t m = 2; m <= 200; ++m) {
        for (std::uint64_t a = 0; a < 2 * m; ++a) {
            std::uint64_t x = a, y = m;
            while (y != 0) {
                const std::uint64_t t = x % y;
                x = y;
                y = t;
            }
            if (x == 1) {
                const std::uint64_t inv = mod_inverse(a, m);
                bad_inverse += inv < m && (a % m) * inv % m == 1 ? 0u : 1u;
            } else {
                try {
                    (void)mod_inverse(a, m);
                    ++bad_inverse;
                } catch (const std::invalid_argument &) {
                }
            }
        }
    }
    EXPECT_EQ(bad_inverse, 0u);
    EXPECT_EQ(mod_inverse(5, 1), 0u);
    EXPECT_EQ(mod_inverse(11, 4), 3u); // pow(11, -1, 4) in lower_goodthomas.py's terms
    EXPECT_THROW(mod_inverse(3, 0), std::invalid_argument);
    EXPECT_THROW(mod_inverse(1, std::uint64_t{1} << 62), std::invalid_argument);
    const std::uint64_t big = (std::uint64_t{1} << 61) - 1; // a Mersenne prime
    EXPECT_EQ(mod_inverse(2, big), (big + 1) / 2);

    EXPECT_EQ(next_pow2(1), 1u);
    EXPECT_EQ(next_pow2(2), 2u);
    EXPECT_EQ(next_pow2(3), 4u);
    EXPECT_EQ(next_pow2(2059), 4096u);
    EXPECT_EQ(next_pow2(std::uint64_t{1} << 63), std::uint64_t{1} << 63);
    EXPECT_THROW(next_pow2(0), std::invalid_argument);
    EXPECT_THROW(next_pow2((std::uint64_t{1} << 63) + 1), std::invalid_argument);
    for (std::uint64_t n = 1; n <= 5000; ++n) {
        const std::uint64_t p = next_pow2(n);
        ASSERT_TRUE((p & (p - 1)) == 0 && p >= n && p / 2 < n) << n;
    }
}

} // namespace
