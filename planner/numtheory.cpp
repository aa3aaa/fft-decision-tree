// Number theory for the planner: the C++ form of the definitions in tools/lowerings/lower_rader.py
// (factor, is_prime, primitive_root, the power of two of padded_length), lower_bluestein.py
// (is_7smooth, choose_m) and lower_goodthomas.py (pow(a, -1, m)).
#include "fcp/planner/numtheory.hpp"

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::planner {

namespace {

// a^e mod m for m < 2^32, so every product fits in 64 bits.
std::uint64_t pow_mod(std::uint64_t a, std::uint64_t e, std::uint64_t m)
{
    std::uint64_t r = 1 % m;
    a %= m;
    while (e != 0) {
        if ((e & 1) != 0) {
            r = r * a % m;
        }
        a = a * a % m;
        e >>= 1;
    }
    return r;
}

} // namespace

std::vector<std::uint64_t> factor(std::uint64_t n)
{
    if (n == 0) {
        throw std::invalid_argument("fcp::planner::factor: 0 has no factorisation");
    }
    std::vector<std::uint64_t> out;
    for (std::uint64_t d = 2; d <= n / d; ++d) {
        while (n % d == 0) {
            out.push_back(d);
            n /= d;
        }
    }
    if (n > 1) {
        out.push_back(n);
    }
    return out;
}

bool is_prime(std::uint64_t n)
{
    if (n < 2) {
        return false;
    }
    for (std::uint64_t d = 2; d <= n / d; ++d) {
        if (n % d == 0) {
            return false;
        }
    }
    return true;
}

std::uint64_t primitive_root(std::uint64_t p)
{
    if (p >= (std::uint64_t{1} << 32) || !is_prime(p)) {
        throw std::invalid_argument("fcp::planner::primitive_root: " + std::to_string(p) +
                                    " is not a prime below 2^32");
    }
    std::vector<std::uint64_t> primes = factor(p - 1);
    primes.erase(std::unique(primes.begin(), primes.end()), primes.end());
    for (std::uint64_t g = 2; g < p; ++g) {
        const bool generator = std::all_of(primes.begin(), primes.end(), [&](std::uint64_t q) {
            return pow_mod(g, (p - 1) / q, p) != 1;
        });
        if (generator) {
            return g;
        }
    }
    return 1; // p == 2: the group is trivial
}

std::uint64_t mod_inverse(std::uint64_t a, std::uint64_t m)
{
    if (m == 0 || m >= (std::uint64_t{1} << 62)) {
        throw std::invalid_argument("fcp::planner::mod_inverse: modulus 0 or at least 2^62");
    }
    // Extended Euclid on (m, a mod m). The coefficients stay within [-m, m], and m < 2^62 keeps
    // every intermediate inside int64.
    if (m == 1) {
        return 0;
    }
    std::int64_t t0 = 0;
    std::int64_t t1 = 1;
    std::uint64_t r0 = m;
    std::uint64_t r1 = a % m;
    while (r1 != 0) {
        const std::uint64_t q = r0 / r1;
        const std::uint64_t r2 = r0 - q * r1;
        const std::int64_t t2 = t0 - static_cast<std::int64_t>(q) * t1;
        r0 = r1;
        r1 = r2;
        t0 = t1;
        t1 = t2;
    }
    if (r0 != 1) {
        throw std::invalid_argument("fcp::planner::mod_inverse: " + std::to_string(a) +
                                    " has no inverse modulo " + std::to_string(m));
    }
    return t0 < 0 ? static_cast<std::uint64_t>(t0 + static_cast<std::int64_t>(m))
                  : static_cast<std::uint64_t>(t0);
}

std::vector<std::uint64_t> smooth7_in(std::uint64_t lo, std::uint64_t hi)
{
    std::vector<std::uint64_t> out;
    if (lo > hi || hi == 0) {
        return out;
    }
    // Every 2^a 3^b 5^c 7^d <= hi. Each loop multiplies only while the product stays <= hi.
    for (std::uint64_t p2 = 1;; p2 *= 2) {
        for (std::uint64_t p3 = p2;; p3 *= 3) {
            for (std::uint64_t p5 = p3;; p5 *= 5) {
                for (std::uint64_t p7 = p5;; p7 *= 7) {
                    if (p7 >= lo) {
                        out.push_back(p7);
                    }
                    if (p7 > hi / 7) {
                        break;
                    }
                }
                if (p5 > hi / 5) {
                    break;
                }
            }
            if (p3 > hi / 3) {
                break;
            }
        }
        if (p2 > hi / 2) {
            break;
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::uint64_t next_pow2(std::uint64_t n)
{
    if (n == 0 || n > (std::uint64_t{1} << 63)) {
        throw std::invalid_argument("fcp::planner::next_pow2: " + std::to_string(n) +
                                    " is 0 or above 2^63");
    }
    std::uint64_t p = 1;
    while (p < n) {
        p <<= 1;
    }
    return p;
}

} // namespace fcp::planner
