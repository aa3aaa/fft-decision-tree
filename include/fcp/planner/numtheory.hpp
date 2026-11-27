// Number theory for the planner (M2): what Rader, Bluestein and Good-Thomas need to choose and
// check their parameters. The definitions are those of the Python models:
// tools/lowerings/lower_rader.py (factor, is_prime, primitive_root, padded_length's power of two),
// tools/lowerings/lower_bluestein.py (is_7smooth, choose_m) and
// tools/lowerings/lower_goodthomas.py (pow(a, -1, m)).
#pragma once

#include <cstdint>
#include <vector>

namespace fcp::planner {

// The prime factors of n with multiplicity, ascending: 12 -> {2, 2, 3}, 1 -> {}. Throws
// std::invalid_argument for n == 0.
std::vector<std::uint64_t> factor(std::uint64_t n);

// n >= 2 and its only prime factor is itself.
bool is_prime(std::uint64_t n);

// The smallest generator of the multiplicative group modulo the prime p, and 1 for p == 2, whose
// group is trivial. Throws std::invalid_argument when p is not a prime below 2^32.
std::uint64_t primitive_root(std::uint64_t p);

// The inverse of a modulo m, in [0, m) (0 when m == 1). Throws std::invalid_argument when m == 0,
// m >= 2^62, or gcd(a, m) != 1.
std::uint64_t mod_inverse(std::uint64_t a, std::uint64_t m);

// The 7-smooth numbers in [lo, hi], ascending (is_smooth7; 0 is not smooth). Empty if lo > hi.
std::vector<std::uint64_t> smooth7_in(std::uint64_t lo, std::uint64_t hi);

// The smallest power of two >= n. Throws std::invalid_argument for n == 0 or n > 2^63.
std::uint64_t next_pow2(std::uint64_t n);

} // namespace fcp::planner
