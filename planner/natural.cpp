// An unsigned integer of any size (natural.hpp).
#include "natural.hpp"

#include <algorithm>
#include <bit>
#include <stdexcept>

namespace fcp::planner::space {

namespace {

__extension__ typedef unsigned __int128 u128;

using words = std::vector<std::uint64_t>;

std::uint64_t lo(u128 v)
{
    return static_cast<std::uint64_t>(v);
}

std::uint64_t hi(u128 v)
{
    return static_cast<std::uint64_t>(v >> 64);
}

// -1, 0 or 1 as a < b, a = b, a > b; both without zero words at the top.
int compare(const words &a, const words &b)
{
    if (a.size() != b.size()) {
        return a.size() < b.size() ? -1 : 1;
    }
    for (std::size_t i = a.size(); i-- > 0;) {
        if (a[i] != b[i]) {
            return a[i] < b[i] ? -1 : 1;
        }
    }
    return 0;
}

void trim(words &w)
{
    while (!w.empty() && w.back() == 0) {
        w.pop_back();
    }
}

// a -= b for a >= b.
void subtract(words &a, const words &b)
{
    std::uint64_t borrow = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const u128 take = static_cast<u128>(i < b.size() ? b[i] : 0) + borrow;
        const std::uint64_t was = a[i];
        a[i] = lo(static_cast<u128>(was) - take);
        borrow = static_cast<u128>(was) < take ? 1 : 0;
        if (borrow == 0 && i + 1 >= b.size()) {
            break;
        }
    }
    trim(a);
}

// a = a·2 + bit.
void shift_in(words &a, std::uint64_t bit)
{
    std::uint64_t carry = bit;
    for (std::uint64_t &w : a) {
        const std::uint64_t out = w >> 63;
        w = (w << 1) | carry;
        carry = out;
    }
    if (carry != 0) {
        a.push_back(carry);
    }
}

// a / d for one word d != 0, the remainder through rem.
words divide_word(const words &a, std::uint64_t d, std::uint64_t &rem)
{
    words q(a.size(), 0);
    u128 r = 0;
    for (std::size_t i = a.size(); i-- > 0;) {
        const u128 cur = (r << 64) | a[i];
        q[i] = lo(cur / d);
        r = cur % d;
    }
    rem = lo(r);
    trim(q);
    return q;
}

} // namespace

natural::natural(std::uint64_t v)
{
    if (v != 0) {
        w_.push_back(v);
    }
}

natural natural::from_words(std::vector<std::uint64_t> w)
{
    natural x;
    x.w_ = std::move(w);
    x.trim();
    return x;
}

natural natural::from_decimal(std::string_view digits)
{
    if (digits.empty()) {
        throw std::invalid_argument("fcp::planner::space::natural: no digits");
    }
    natural x;
    for (const char ch : digits) {
        if (ch < '0' || ch > '9') {
            throw std::invalid_argument("fcp::planner::space::natural: not a decimal digit: " +
                                        std::string(1, ch));
        }
        x *= natural(10);
        x += natural(static_cast<std::uint64_t>(ch - '0'));
    }
    return x;
}

void natural::trim()
{
    space::trim(w_);
}

std::size_t natural::bit_width() const
{
    return w_.empty() ? 0
                      : 64 * (w_.size() - 1) + static_cast<std::size_t>(std::bit_width(w_.back()));
}

std::uint64_t natural::to_u64() const
{
    if (w_.size() > 1) {
        throw std::overflow_error("fcp::planner::space::natural: " + decimal() +
                                  " does not fit in 64 bits");
    }
    return w_.empty() ? 0 : w_[0];
}

std::string natural::decimal() const
{
    if (w_.empty()) {
        return "0";
    }
    constexpr std::uint64_t kChunk = 10000000000000000000ull; // 10^19
    std::vector<std::uint64_t> chunks;
    std::vector<std::uint64_t> rest = w_;
    while (!rest.empty()) {
        std::uint64_t r = 0;
        rest = divide_word(rest, kChunk, r);
        chunks.push_back(r);
    }
    std::string s = std::to_string(chunks.back());
    for (std::size_t i = chunks.size() - 1; i-- > 0;) {
        const std::string part = std::to_string(chunks[i]);
        s.append(19 - part.size(), '0');
        s += part;
    }
    return s;
}

natural &natural::operator+=(const natural &b)
{
    if (w_.size() < b.w_.size()) {
        w_.resize(b.w_.size(), 0);
    }
    std::uint64_t carry = 0;
    for (std::size_t i = 0; i < w_.size(); ++i) {
        if (carry == 0 && i >= b.w_.size()) {
            break;
        }
        const u128 s = static_cast<u128>(w_[i]) + (i < b.w_.size() ? b.w_[i] : 0) + carry;
        w_[i] = lo(s);
        carry = hi(s);
    }
    if (carry != 0) {
        w_.push_back(carry);
    }
    return *this;
}

natural &natural::operator-=(const natural &b)
{
    if (compare(w_, b.w_) < 0) {
        throw std::domain_error("fcp::planner::space::natural: " + decimal() + " - " + b.decimal() +
                                " is negative");
    }
    subtract(w_, b.w_);
    return *this;
}

natural &natural::operator*=(const natural &b)
{
    *this = *this * b;
    return *this;
}

natural operator*(const natural &a, const natural &b)
{
    if (a.is_zero() || b.is_zero()) {
        return {};
    }
    const words &x = a.w_;
    const words &y = b.w_;
    words r(x.size() + y.size(), 0);
    for (std::size_t i = 0; i < x.size(); ++i) {
        std::uint64_t carry = 0;
        for (std::size_t j = 0; j < y.size(); ++j) {
            const u128 t = static_cast<u128>(x[i]) * y[j] + r[i + j] + carry;
            r[i + j] = lo(t);
            carry = hi(t);
        }
        r[i + y.size()] = carry;
    }
    return natural::from_words(std::move(r));
}

std::strong_ordering operator<=>(const natural &a, const natural &b)
{
    const int c = compare(a.w_, b.w_);
    return c < 0 ? std::strong_ordering::less
                 : (c > 0 ? std::strong_ordering::greater : std::strong_ordering::equal);
}

quotient divide(const natural &a, const natural &b)
{
    if (b.is_zero()) {
        throw std::domain_error("fcp::planner::space::divide: by 0");
    }
    if (a < b) {
        return {natural(), a};
    }
    if (b.words().size() == 1) {
        std::uint64_t r = 0;
        words q = divide_word(a.words(), b.words()[0], r);
        return {natural::from_words(std::move(q)), natural(r)};
    }
    // Bit by bit over the quotient's bits only: r starts as the top bit_width(b) - 1 bits of a,
    // which are below b. A rank split at a node has about as many quotient bits as the node's
    // own count, so taking a tree apart costs about the bits of its rank in all.
    const words &x = a.words();
    words q(x.size(), 0);
    const std::size_t low = a.bit_width() - b.bit_width() + 1; // the bits still to bring down
    words r;
    for (std::size_t i = low / 64; i < x.size(); ++i) {
        const unsigned s = static_cast<unsigned>(low % 64);
        const std::uint64_t next = i + 1 < x.size() ? x[i + 1] : 0;
        r.push_back(s == 0 ? x[i] : (x[i] >> s) | (next << (64 - s)));
    }
    trim(r);
    for (std::size_t bit = low; bit-- > 0;) {
        shift_in(r, (x[bit / 64] >> (bit % 64)) & 1u);
        if (compare(r, b.words()) >= 0) {
            subtract(r, b.words());
            q[bit / 64] |= std::uint64_t{1} << (bit % 64);
        }
    }
    return {natural::from_words(std::move(q)), natural::from_words(std::move(r))};
}

} // namespace fcp::planner::space
