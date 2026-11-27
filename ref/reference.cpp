#include "reference.hpp"

#include "rng.hpp"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

// Every double operation here rounds to double: no x87-style wider intermediates, which would make
// results depend on register allocation. With -ffp-contract=off and no fast-math (CMakeLists.txt),
// the same operations in the same order give the same bits however the compiler schedules or
// vectorises them, which dft_naive_many's bit-identity with dft_naive rests on.
static_assert(FLT_EVAL_METHOD == 0, "fcp_ref needs double arithmetic evaluated in double");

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

namespace {

// Outputs k0 .. k0 + L - 1 of dft_naive(x), accumulated in one sweep over j. Each lane b runs
// dft_naive's loop body for its k = k0 + b, with the same operands in the same order, so its
// result has the same bits; the lanes only interleave independent chains of operations, which
// lets the CPU overlap the long latency of each double-double add.
template <std::size_t L>
void naive_lanes(const vec &x, const std::vector<dd> &wr, const std::vector<dd> &wi, std::size_t k0,
                 vec_dd &y)
{
    const std::size_t n = x.re.size();
    std::array<dd, L> acc_re{};
    std::array<dd, L> acc_im{};
    std::array<std::size_t, L> idx{}; // j*k mod n for each lane, advanced by k each step
    for (std::size_t j = 0; j < n; ++j) {
        const double xr = x.re[j];
        const double xi = x.im[j];
        for (std::size_t b = 0; b < L; ++b) {
            const dd &c = wr[idx[b]];
            const dd &s = wi[idx[b]];
            acc_re[b] = add(acc_re[b], mul(c, xr));
            acc_re[b] = sub(acc_re[b], mul(s, xi));
            acc_im[b] = add(acc_im[b], mul(s, xr));
            acc_im[b] = add(acc_im[b], mul(c, xi));
            idx[b] += k0 + b;
            if (idx[b] >= n) {
                idx[b] -= n;
            }
        }
    }
    for (std::size_t b = 0; b < L; ++b) {
        y.re[k0 + b] = acc_re[b];
        y.im[k0 + b] = acc_im[b];
    }
}

// Outputs per sweep over j: 4 lanes of re and im accumulators fit the FP registers of arm64
// (32) and nearly those of x86-64 (16).
constexpr std::size_t kNaiveLanes = 4;
static_assert(kNaiveLanes == 4, "dft_naive_many's dispatch handles blocks of 1 to 4 outputs");

} // namespace

std::vector<vec_dd> dft_naive_many(std::span<const vec> xs, int sign)
{
    if (sign != -1 && sign != 1) {
        throw std::invalid_argument("fcp::ref::dft_naive_many: sign must be -1 or +1");
    }
    if (xs.empty()) {
        return {};
    }
    const std::size_t n = xs[0].re.size();
    for (const vec &x : xs) {
        if (x.re.size() != n || x.im.size() != n || n == 0) {
            throw std::invalid_argument(
                "fcp::ref::dft_naive_many: every re and im must have the same length >= 1");
        }
    }
    // dft_naive's table: w[m] = exp(sign * 2*pi*i * m/n).
    std::vector<dd> wr(n);
    std::vector<dd> wi(n);
    for (std::size_t m = 0; m < n; ++m) {
        cis_dd w = cis(m, n);
        wr[m] = w.c;
        wi[m] = sign < 0 ? neg(w.s) : w.s;
    }
    std::vector<vec_dd> ys(xs.size(), vec_dd{std::vector<dd>(n), std::vector<dd>(n)});
    for (std::size_t k0 = 0; k0 < n; k0 += kNaiveLanes) {
        // One block of k for every input in turn, so the block's twiddles stay in cache.
        for (std::size_t i = 0; i < xs.size(); ++i) {
            switch (std::min(kNaiveLanes, n - k0)) {
            case 4:
                naive_lanes<4>(xs[i], wr, wi, k0, ys[i]);
                break;
            case 3:
                naive_lanes<3>(xs[i], wr, wi, k0, ys[i]);
                break;
            case 2:
                naive_lanes<2>(xs[i], wr, wi, k0, ys[i]);
                break;
            default:
                naive_lanes<1>(xs[i], wr, wi, k0, ys[i]);
                break;
            }
        }
    }
    return ys;
}

namespace {

// A complex double-double, for the FFT's working arrays.
struct cdd {
    dd re;
    dd im;
};

cdd cadd(cdd a, cdd b)
{
    return {add(a.re, b.re), add(a.im, b.im)};
}

cdd csub(cdd a, cdd b)
{
    return {sub(a.re, b.re), sub(a.im, b.im)};
}

cdd cmul(cdd a, cdd b)
{
    return {sub(mul(a.re, b.re), mul(a.im, b.im)), add(mul(a.re, b.im), mul(a.im, b.re))};
}

// In-place radix-2 FFT of a, whose length m is a power of two: a_k <- sum_j a_j w^(jk) with
// w = exp(sign * 2*pi*i / m). tw[t] = cis(t, m) for t < m/2. Bit reversal, then log2(m) stages
// of butterflies.
void fft_radix2(std::vector<cdd> &a, const std::vector<cis_dd> &tw, int sign)
{
    const std::size_t m = a.size();
    for (std::size_t i = 1, j = 0; i < m; ++i) {
        std::size_t bit = m >> 1;
        for (; (j & bit) != 0; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            std::swap(a[i], a[j]);
        }
    }
    for (std::size_t len = 2; len <= m; len <<= 1) {
        const std::size_t half = len / 2;
        const std::size_t step = m / len; // exp(sign * 2*pi*i * t/len) = tw[t * step]
        for (std::size_t base = 0; base < m; base += len) {
            for (std::size_t t = 0; t < half; ++t) {
                const cis_dd &c = tw[t * step];
                const cdd w{c.c, sign < 0 ? neg(c.s) : c.s};
                const cdd u = a[base + t];
                const cdd v = cmul(a[base + t + half], w);
                a[base + t] = cadd(u, v);
                a[base + t + half] = csub(u, v);
            }
        }
    }
}

// n up to 2^21, twice the largest pre-registered length: M <= 2^22, so every cis argument is far
// inside cis's 2^40 and the working arrays (about 110 bytes per element of M) stay near 0.5 GB.
constexpr std::size_t kDdFftMaxN = std::size_t{1} << 21;

} // namespace

vec_dd dft_dd_fft(const vec &x, int sign)
{
    if (sign != -1 && sign != 1) {
        throw std::invalid_argument("fcp::ref::dft_dd_fft: sign must be -1 or +1");
    }
    const std::size_t n = x.re.size();
    if (x.im.size() != n || n == 0 || n > kDdFftMaxN) {
        throw std::invalid_argument(
            "fcp::ref::dft_dd_fft: re and im must have the same length, in [1, 2^21]");
    }
    // Bluestein: jk = (j^2 + k^2 - (k-j)^2) / 2, so with the chirp h_m = exp(sign * pi*i * m^2/n),
    // y_k = h_k * sum_j (x_j h_j) * conj(h_(k-j)): a linear convolution of length 2n - 1, done as
    // a cyclic one of length M by FFT.
    std::size_t m = 1;
    while (m < 2 * n - 1) {
        m <<= 1;
    }
    std::vector<cis_dd> tw(m / 2);
    for (std::size_t t = 0; t < m / 2; ++t) {
        tw[t] = cis(t, m);
    }
    // h_j = exp(sign * 2*pi*i * (j^2 mod 2n) / (2n)), with j^2 mod 2n stepped exactly in integers:
    // (j+1)^2 = j^2 + 2j + 1.
    const std::uint64_t two_n = 2 * static_cast<std::uint64_t>(n);
    std::vector<cdd> h(n);
    std::uint64_t q = 0;
    for (std::size_t j = 0; j < n; ++j) {
        const cis_dd c = cis(q, two_n);
        h[j] = {c.c, sign < 0 ? neg(c.s) : c.s};
        q = (q + 2 * static_cast<std::uint64_t>(j) + 1) % two_n;
    }
    // a = x * h, zero-padded to M; b = conj(h) at offsets 0 .. n-1 and, wrapped, -(n-1) .. -1.
    std::vector<cdd> a(m);
    std::vector<cdd> b(m);
    for (std::size_t j = 0; j < n; ++j) {
        a[j] = {sub(mul(h[j].re, x.re[j]), mul(h[j].im, x.im[j])),
                add(mul(h[j].im, x.re[j]), mul(h[j].re, x.im[j]))};
        const cdd hc{h[j].re, neg(h[j].im)};
        b[j] = hc;
        if (j > 0) {
            b[m - j] = hc;
        }
    }
    fft_radix2(a, tw, -1);
    fft_radix2(b, tw, -1);
    for (std::size_t t = 0; t < m; ++t) {
        a[t] = cmul(a[t], b[t]);
    }
    fft_radix2(a, tw, +1);
    // The inverse FFT's 1/M is a power of two, so the scaling is exact; then the chirp again.
    const double inv_m = 1.0 / static_cast<double>(m);
    vec_dd y{std::vector<dd>(n), std::vector<dd>(n)};
    for (std::size_t k = 0; k < n; ++k) {
        const cdd v = cmul(cdd{mul(a[k].re, inv_m), mul(a[k].im, inv_m)}, h[k]);
        y.re[k] = v.re;
        y.im[k] = v.im;
    }
    return y;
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
