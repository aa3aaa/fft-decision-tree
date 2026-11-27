#include "reference.hpp"

#include "rng.hpp"

#include <cmath>
#include <limits>
#include <stdexcept>

namespace fcp::ref {

namespace {

// 2*pi in double-double: the two leading doubles of its binary expansion.
constexpr dd kTwoPi{6.283185307179586232e+00, 2.449293598294706414e-16};

constexpr int kTerms = 16; // Taylor terms; the first omitted one is below 1e-35 on [0, pi/4]

struct series {
    dd sin_coef[kTerms]; // (-1)^m / (2m+1)!
    dd cos_coef[kTerms]; // (-1)^m / (2m)!
};

series make_series()
{
    series t{};
    dd fact{1.0, 0.0}; // k!
    for (int k = 0; k < 2 * kTerms; ++k) {
        if (k > 0) {
            fact = mul(fact, static_cast<double>(k));
        }
        dd inv = div(dd{1.0, 0.0}, fact);
        if ((k / 2) % 2 == 1) {
            inv = neg(inv);
        }
        if (k % 2 == 0) {
            t.cos_coef[k / 2] = inv;
        } else {
            t.sin_coef[k / 2] = inv;
        }
    }
    return t;
}

const series &taylor()
{
    static const series t = make_series();
    return t;
}

// cos and sin of theta for 0 <= theta <= pi/4, by Horner in theta^2.
cis_dd cis_small(dd theta)
{
    const series &t = taylor();
    dd t2 = mul(theta, theta);
    dd s = t.sin_coef[kTerms - 1];
    dd c = t.cos_coef[kTerms - 1];
    for (int m = kTerms - 2; m >= 0; --m) {
        s = add(mul(s, t2), t.sin_coef[m]);
        c = add(mul(c, t2), t.cos_coef[m]);
    }
    return {c, mul(s, theta)};
}

dd from_u64(std::uint64_t v)
{
    // Exact: every value here is below 2^53.
    if (v >= (std::uint64_t{1} << 53)) {
        throw std::invalid_argument("fcp::ref: integer too large for an exact double");
    }
    return {static_cast<double>(v), 0.0};
}

} // namespace

cis_dd cis(std::uint64_t k, std::uint64_t n)
{
    if (n == 0 || n > (std::uint64_t{1} << 40)) {
        throw std::invalid_argument("fcp::ref::cis: n must be in [1, 2^40]");
    }
    // The angle is 2*pi * num/den. Each step maps it into a smaller range exactly, using
    // cos and sin symmetries, and records how to map the result back.
    std::uint64_t num = k % n;
    std::uint64_t den = n;
    bool neg_sin = false; // step 1: t -> 1 - t
    bool neg_cos = false; // step 2: t -> 1/2 - t
    bool swap = false;    // step 3: t -> 1/4 - t
    if (2 * num > den) {  // t in (1/2, 1): cos(2pi t) = cos(2pi (1-t)), sin = -sin
        num = den - num;
        neg_sin = true;
    }
    if (4 * num > den) { // t in (1/4, 1/2]: cos(2pi t) = -cos(2pi (1/2-t)), sin = sin
        num = den - 2 * num;
        den = 2 * den;
        neg_cos = true;
    }
    if (8 * num > den) { // t in (1/8, 1/4]: cos(2pi t) = sin(2pi (1/4-t)), sin = cos
        num = den - 4 * num;
        den = 4 * den;
        swap = true;
    }
    // Now t = num/den is in [0, 1/8], so theta = 2*pi*t is in [0, pi/4].
    cis_dd r{};
    if (num == 0) {
        r = {dd{1.0, 0.0}, dd{0.0, 0.0}};
    } else {
        dd theta = mul(kTwoPi, div(from_u64(num), from_u64(den)));
        r = cis_small(theta);
    }
    if (swap) {
        dd tmp = r.c;
        r.c = r.s;
        r.s = tmp;
    }
    if (neg_cos) {
        r.c = neg(r.c);
    }
    if (neg_sin) {
        r.s = neg(r.s);
    }
    return r;
}

bool built_without_contraction()
{
    volatile double va = 1.0 + 0x1p-30;
    double a = va;
    double p = a * a;
    double e = a * a - p; // contracted into fma(a, a, -p) this is 2^-60; plain, it is 0
    return e == 0.0;
}

vec_dd dft_naive(const vec &x, int sign)
{
    if (sign != -1 && sign != 1) {
        throw std::invalid_argument("fcp::ref::dft_naive: sign must be -1 or +1");
    }
    std::size_t n = x.re.size();
    if (x.im.size() != n || n == 0) {
        throw std::invalid_argument(
            "fcp::ref::dft_naive: re and im must have the same length >= 1");
    }
    // w[m] = exp(sign * 2*pi*i * m/n).
    std::vector<dd> wr(n);
    std::vector<dd> wi(n);
    for (std::size_t m = 0; m < n; ++m) {
        cis_dd w = cis(m, n);
        wr[m] = w.c;
        wi[m] = sign < 0 ? neg(w.s) : w.s;
    }
    vec_dd y{std::vector<dd>(n), std::vector<dd>(n)};
    for (std::size_t k = 0; k < n; ++k) {
        dd acc_re{};
        dd acc_im{};
        std::size_t idx = 0; // j*k mod n, advanced by k each step
        for (std::size_t j = 0; j < n; ++j) {
            // (xr + i xi)(wr + i wi) = (xr wr - xi wi) + i (xr wi + xi wr)
            acc_re = add(acc_re, mul(wr[idx], x.re[j]));
            acc_re = sub(acc_re, mul(wi[idx], x.im[j]));
            acc_im = add(acc_im, mul(wi[idx], x.re[j]));
            acc_im = add(acc_im, mul(wr[idx], x.im[j]));
            idx += k;
            if (idx >= n) {
                idx -= n;
            }
        }
        y.re[k] = acc_re;
        y.im[k] = acc_im;
    }
    return y;
}

// Stubs: the tests in tests/ref_test.cpp come first and must fail against these.
std::vector<vec_dd> dft_naive_many(std::span<const vec> xs, int sign)
{
    (void)sign;
    std::vector<vec_dd> out;
    for (const vec &x : xs) {
        out.push_back({std::vector<dd>(x.re.size()), std::vector<dd>(x.re.size())});
    }
    return out;
}

vec_dd dft_dd_fft(const vec &x, int sign)
{
    (void)sign;
    return {std::vector<dd>(x.re.size()), std::vector<dd>(x.re.size())};
}

double rel_error(const vec &yhat, const vec_dd &y)
{
    std::size_t n = y.re.size();
    if (yhat.re.size() != n || yhat.im.size() != n || y.im.size() != n) {
        throw std::invalid_argument("fcp::ref::rel_error: lengths differ");
    }
    double num = 0.0;
    double den = 0.0;
    for (std::size_t k = 0; k < n; ++k) {
        double dr = to_double(sub(dd{yhat.re[k], 0.0}, y.re[k]));
        double di = to_double(sub(dd{yhat.im[k], 0.0}, y.im[k]));
        num += dr * dr + di * di;
        double vr = to_double(y.re[k]);
        double vi = to_double(y.im[k]);
        den += vr * vr + vi * vi;
    }
    if (den == 0.0) {
        return num == 0.0 ? 0.0 : std::numeric_limits<double>::infinity();
    }
    return std::sqrt(num / den);
}

std::vector<vec> accuracy_inputs(std::size_t n)
{
    if (n == 0) {
        throw std::invalid_argument("fcp::ref::accuracy_inputs: n must be >= 1");
    }
    SplitMix64 rng(kAccuracySeed);
    std::vector<vec> in;
    for (int v = 0; v < kAccuracyInputs - 1; ++v) {
        vec x{std::vector<double>(n), std::vector<double>(n)};
        for (double &e : x.re) {
            e = uniform_pm1(rng.next());
        }
        for (double &e : x.im) {
            e = uniform_pm1(rng.next());
        }
        in.push_back(std::move(x));
    }
    vec imp{std::vector<double>(n, 0.0), std::vector<double>(n, 0.0)};
    imp.re[static_cast<std::size_t>(rng.below(n))] = 1.0;
    in.push_back(std::move(imp));
    return in;
}

} // namespace fcp::ref
