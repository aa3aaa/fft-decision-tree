// SplitMix64 and its unbiased bounded draw, exactly as tools/gen_lengths.py implements them.
// docs/prereg.md names this generator for every seeded procedure (accuracy inputs, fits, session
// seeds, the bootstrap and the audit sample), so all of them share this one definition.
#pragma once

#include <cstdint>

namespace fcp::ref {

class SplitMix64 {
  public:
    explicit SplitMix64(std::uint64_t seed) : state_(seed) {}

    std::uint64_t next()
    {
        state_ += 0x9E3779B97F4A7C15ULL;
        std::uint64_t z = state_;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
        return z ^ (z >> 31);
    }

    // Uniform in [0, n) for n >= 1, by rejection: values at or above the largest multiple of n
    // that fits in 2^64 are drawn again, so there is no modulo bias.
    std::uint64_t below(std::uint64_t n)
    {
        // 2^64 mod n, computed without 2^64: (2^64 - n) mod n == 2^64 mod n.
        std::uint64_t rem = (0 - n) % n;
        for (;;) {
            std::uint64_t x = next();
            // x < 2^64 - rem, written so that rem == 0 accepts every x.
            if (x <= ~std::uint64_t{0} - rem) {
                return x % n;
            }
        }
    }

  private:
    std::uint64_t state_;
};

// docs/prereg.md §4: a uniform double in [-1, 1) from the top 53 bits of one draw.
inline double uniform_pm1(std::uint64_t x)
{
    return static_cast<double>(x >> 11) * 0x1p-52 - 1.0;
}

} // namespace fcp::ref
