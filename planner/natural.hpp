// An unsigned integer of any size: the counts of plans and their ranks (plan_space.hpp). A length
// near 2^20 can have more plans than 2^64, so the counting DP and the samplers that draw ranks
// below those counts (docs/prereg.md section 6) need more than a machine word. Schoolbook
// arithmetic is enough: the widest count of a train length has 1977 bits. Planner-internal.
#pragma once

#include <compare>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace fcp::planner::space {

class natural {
  public:
    natural() = default;
    natural(std::uint64_t v); // NOLINT(google-explicit-constructor): counts mix with small numbers

    // From 64-bit words, the least significant first; leading zero words are dropped.
    static natural from_words(std::vector<std::uint64_t> words);
    // From decimal digits, nothing else; std::invalid_argument otherwise.
    static natural from_decimal(std::string_view digits);

    // The words, the least significant first, with no zero word at the top (none for 0).
    const std::vector<std::uint64_t> &words() const
    {
        return w_;
    }
    bool is_zero() const
    {
        return w_.empty();
    }
    // The number of bits from the lowest to the highest 1, 0 for 0.
    std::size_t bit_width() const;
    // The value, when it fits in 64 bits; std::overflow_error otherwise.
    std::uint64_t to_u64() const;
    std::string decimal() const;

    natural &operator+=(const natural &b);
    // std::domain_error when b is larger: a natural is never negative.
    natural &operator-=(const natural &b);
    natural &operator*=(const natural &b);

    friend natural operator+(natural a, const natural &b)
    {
        return a += b;
    }
    friend natural operator-(natural a, const natural &b)
    {
        return a -= b;
    }
    friend natural operator*(const natural &a, const natural &b);
    friend std::strong_ordering operator<=>(const natural &a, const natural &b);
    friend bool operator==(const natural &, const natural &) = default;

  private:
    void trim();
    std::vector<std::uint64_t> w_;
};

// a = q·b + r with r < b. std::domain_error for b = 0.
struct quotient {
    natural q;
    natural r;
};
quotient divide(const natural &a, const natural &b);

} // namespace fcp::planner::space
