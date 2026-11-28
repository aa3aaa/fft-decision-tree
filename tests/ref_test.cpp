// Tests of the double-double reference (ref/). The reference decides every accuracy verdict, so
// it is checked against exact identities, against an independent double-precision DFT, and
// against the Python generator that docs/prereg.md freezes.
//
// Every transform length n in this file (a DFT's or accuracy_inputs' length) was checked against
// results/prereg/lengths.tsv by a script: each is train, stress or unlisted, none testA or testB,
// so no case here processes a test length (docs/prereg.md §2). The n of cis(k, n) and the bounds
// passed to below() are angles and draws, not transform lengths.
#include "dd.hpp"
#include "reference.hpp"
#include "rng.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using fcp::ref::add;
using fcp::ref::cis;
using fcp::ref::dd;
using fcp::ref::div;
using fcp::ref::mul;
using fcp::ref::sub;

// |x| as a double, for a double-double that is a tiny error term.
double mag(dd x)
{
    return std::fabs(x.hi + x.lo);
}

constexpr double kTiny = 0x1p-100; // far below double precision, far above dd's rounding

TEST(SplitMix64, ReferenceValuesForSeedZero)
{
    fcp::ref::SplitMix64 r(0);
    EXPECT_EQ(r.next(), 0xe220a8397b1dcdafULL);
    EXPECT_EQ(r.next(), 0x6e789e6aa1b965f4ULL);
    EXPECT_EQ(r.next(), 0x06c45d188009454fULL);
}

TEST(SplitMix64, BelowMatchesGenLengthsPy)
{
    // The same draws from tools/gen_lengths.py's SplitMix64.below, in sequence on one generator.
    fcp::ref::SplitMix64 r(fcp::ref::kAccuracySeed);
    EXPECT_EQ(r.below(1), 0u);
    EXPECT_EQ(r.below(2), 1u);
    EXPECT_EQ(r.below(3), 1u);
    EXPECT_EQ(r.below(7), 2u);
    EXPECT_EQ(r.below(1000), 539u);
    EXPECT_EQ(r.below(4096), 1328u);
    EXPECT_EQ(r.below(std::uint64_t{1} << 63), 5527145715565462801ULL);
    EXPECT_EQ(r.below(~std::uint64_t{0}), 14731024587510126251ULL);
}

TEST(AccuracyInputs, MatchThePreregRecipe)
{
    // docs/prereg.md §4: the first draw gives vector 1's first real part.
    auto in = fcp::ref::accuracy_inputs(12);
    ASSERT_EQ(in.size(), 4u);
    EXPECT_EQ(in[0].re[0], -0.12585340360766595);
    for (std::size_t v = 0; v < 3; ++v) {
        for (std::size_t k = 0; k < 12; ++k) {
            EXPECT_GE(in[v].re[k], -1.0);
            EXPECT_LT(in[v].re[k], 1.0);
            EXPECT_GE(in[v].im[k], -1.0);
            EXPECT_LT(in[v].im[k], 1.0);
        }
    }
    // The impulse index, from the draw after 3 vectors of 2n values (computed in Python).
    for (std::size_t k = 0; k < 12; ++k) {
        EXPECT_EQ(in[3].re[k], k == 1 ? 1.0 : 0.0);
        EXPECT_EQ(in[3].im[k], 0.0);
    }
    auto big = fcp::ref::accuracy_inputs(4050);
    EXPECT_EQ(big[3].re[1935], 1.0);
}

TEST(DoubleDouble, ReferenceIsBuiltWithoutContraction)
{
    EXPECT_TRUE(fcp::ref::built_without_contraction());
}

TEST(DoubleDouble, ErrorFreeTransforms)
{
    dd p = fcp::ref::two_prod(1.0 + 0x1p-30, 1.0 + 0x1p-30);
    EXPECT_EQ(p.hi, 1.0 + 0x1p-29);
    EXPECT_EQ(p.lo, 0x1p-60);
    dd s = fcp::ref::two_sum(1.0, 0x1p-80);
    EXPECT_EQ(s.hi, 1.0);
    EXPECT_EQ(s.lo, 0x1p-80);
}

TEST(DoubleDouble, DivisionAndProductInvert)
{
    for (double d : {3.0, 7.0, 10.0, 1e10, 4095.0, 65537.0}) {
        dd q = div(dd{1.0, 0.0}, dd{d, 0.0});
        dd back = mul(q, d);
        EXPECT_LT(mag(sub(back, dd{1.0, 0.0})), kTiny) << d;
    }
    // 1/3: hi is the double nearest 1/3 and lo carries the next 53 bits.
    dd third = div(dd{1.0, 0.0}, dd{3.0, 0.0});
    EXPECT_EQ(third.hi, 1.0 / 3.0);
    EXPECT_NE(third.lo, 0.0);
}

TEST(Cis, ExactAngles)
{
    auto c0 = cis(0, 7);
    EXPECT_EQ(c0.c.hi, 1.0);
    EXPECT_EQ(c0.s.hi, 0.0);
    auto q = cis(1, 4); // pi/2
    EXPECT_EQ(q.c.hi, 0.0);
    EXPECT_EQ(q.s.hi, 1.0);
    auto h = cis(1, 2); // pi
    EXPECT_EQ(h.c.hi, -1.0);
    EXPECT_EQ(h.s.hi, 0.0);
    auto t = cis(3, 4); // 3pi/2
    EXPECT_EQ(t.c.hi, 0.0);
    EXPECT_EQ(t.s.hi, -1.0);
    // k >= n wraps.
    auto w = cis(9, 4);
    EXPECT_EQ(w.c.hi, 0.0);
    EXPECT_EQ(w.s.hi, 1.0);
}

TEST(Cis, KnownValuesToDoubleDoublePrecision)
{
    EXPECT_LT(mag(sub(cis(1, 6).c, dd{0.5, 0.0})), kTiny);  // cos(pi/3)
    EXPECT_LT(mag(sub(cis(1, 12).s, dd{0.5, 0.0})), kTiny); // sin(pi/6)
    auto e = cis(1, 8);                                     // pi/4: cos = sin, 2 cos^2 = 1
    EXPECT_LT(mag(sub(e.c, e.s)), kTiny);
    EXPECT_LT(mag(sub(mul(mul(e.c, e.c), 2.0), dd{1.0, 0.0})), kTiny);
    auto a = cis(1, 3); // 2pi/3: cos = -1/2
    EXPECT_LT(mag(add(a.c, dd{0.5, 0.0})), kTiny);
    auto b = cis(2, 3); // 4pi/3: sin = -sin(2pi/3)
    EXPECT_LT(mag(add(b.s, a.s)), kTiny);
    EXPECT_LT(mag(sub(mul(mul(a.s, a.s), 4.0), dd{3.0, 0.0})), kTiny); // sin^2 = 3/4
}

TEST(Cis, PythagorasAndAdditionFormula)
{
    fcp::ref::SplitMix64 r(12345);
    for (int it = 0; it < 2000; ++it) {
        std::uint64_t n = 1 + r.below(1u << 21);
        std::uint64_t a = r.below(n);
        std::uint64_t b = r.below(n);
        auto ca = cis(a, n);
        auto cb = cis(b, n);
        auto cab = cis(a + b, n);
        dd one = add(mul(ca.c, ca.c), mul(ca.s, ca.s));
        EXPECT_LT(mag(sub(one, dd{1.0, 0.0})), kTiny) << a << "/" << n;
        // cos(a+b) = cos a cos b - sin a sin b; sin(a+b) = sin a cos b + cos a sin b
        dd c = sub(mul(ca.c, cb.c), mul(ca.s, cb.s));
        dd s = add(mul(ca.s, cb.c), mul(ca.c, cb.s));
        EXPECT_LT(mag(sub(c, cab.c)), kTiny) << a << "+" << b << "/" << n;
        EXPECT_LT(mag(sub(s, cab.s)), kTiny) << a << "+" << b << "/" << n;
    }
}

TEST(Cis, AgreesWithLibmToDoublePrecision)
{
    // An independent check of the octant reduction's signs: libm in double, on a reduced angle.
    fcp::ref::SplitMix64 r(777);
    for (int it = 0; it < 2000; ++it) {
        std::uint64_t n = 1 + r.below(1u << 20);
        std::uint64_t k = r.below(n);
        double angle = 2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(n);
        auto w = cis(k, n);
        EXPECT_NEAR(w.c.hi, std::cos(angle), 1e-14) << k << "/" << n;
        EXPECT_NEAR(w.s.hi, std::sin(angle), 1e-14) << k << "/" << n;
    }
}

fcp::ref::vec random_vec(std::size_t n, std::uint64_t seed)
{
    fcp::ref::SplitMix64 r(seed);
    fcp::ref::vec x{std::vector<double>(n), std::vector<double>(n)};
    for (std::size_t k = 0; k < n; ++k) {
        x.re[k] = fcp::ref::uniform_pm1(r.next());
        x.im[k] = fcp::ref::uniform_pm1(r.next());
    }
    return x;
}

fcp::ref::vec round_to_double(const fcp::ref::vec_dd &y)
{
    fcp::ref::vec out{std::vector<double>(y.re.size()), std::vector<double>(y.re.size())};
    for (std::size_t k = 0; k < y.re.size(); ++k) {
        out.re[k] = y.re[k].hi;
        out.im[k] = y.im[k].hi;
    }
    return out;
}

TEST(DftNaive, ImpulseGivesTheTwiddlesExactly)
{
    for (std::size_t n : {1u, 2u, 3u, 5u, 12u, 16u, 19u, 64u}) {
        for (std::size_t p = 0; p < n; p += 1 + n / 5) {
            fcp::ref::vec x{std::vector<double>(n, 0.0), std::vector<double>(n, 0.0)};
            x.re[p] = 1.0;
            auto y = fcp::ref::dft_naive(x, -1);
            for (std::size_t k = 0; k < n; ++k) {
                auto w = cis(p * k, n);
                EXPECT_LT(mag(sub(y.re[k], w.c)), kTiny) << n << " " << p << " " << k;
                EXPECT_LT(mag(add(y.im[k], w.s)), kTiny) << n << " " << p << " " << k;
            }
        }
    }
}

TEST(DftNaive, ConstantInputConcentratesAtZero)
{
    std::size_t n = 70;
    fcp::ref::vec x{std::vector<double>(n, 1.0), std::vector<double>(n, 0.0)};
    auto y = fcp::ref::dft_naive(x, -1);
    EXPECT_LT(mag(sub(y.re[0], dd{70.0, 0.0})), kTiny);
    for (std::size_t k = 1; k < n; ++k) {
        EXPECT_LT(mag(y.re[k]), 1e-28) << k;
        EXPECT_LT(mag(y.im[k]), 1e-28) << k;
    }
}

TEST(DftNaive, InverseOfForwardIsNTimesTheInput)
{
    for (std::size_t n : {7u, 16u, 35u, 256u}) {
        auto x = random_vec(n, n);
        auto y = fcp::ref::dft_naive(x, -1);
        auto z = fcp::ref::dft_naive(round_to_double(y), +1);
        for (std::size_t k = 0; k < n; ++k) {
            double scale = static_cast<double>(n);
            EXPECT_NEAR(z.re[k].hi / scale, x.re[k], 1e-15) << n << " " << k;
            EXPECT_NEAR(z.im[k].hi / scale, x.im[k], 1e-15) << n << " " << k;
        }
    }
}

TEST(DftNaive, AgreesWithAnIndependentDoubleDft)
{
    // A plain double DFT with libm twiddles shares no code with the reference.
    for (std::size_t n : {2u, 25u, 31u, 64u, 100u}) {
        auto x = random_vec(n, 1000 + n);
        auto y = fcp::ref::dft_naive(x, -1);
        fcp::ref::vec yd{std::vector<double>(n), std::vector<double>(n)};
        for (std::size_t k = 0; k < n; ++k) {
            double sr = 0.0;
            double si = 0.0;
            for (std::size_t j = 0; j < n; ++j) {
                double a = -2.0 * std::numbers::pi * static_cast<double>((j * k) % n) /
                           static_cast<double>(n);
                sr += x.re[j] * std::cos(a) - x.im[j] * std::sin(a);
                si += x.re[j] * std::sin(a) + x.im[j] * std::cos(a);
            }
            yd.re[k] = sr;
            yd.im[k] = si;
        }
        EXPECT_LT(fcp::ref::rel_error(yd, y), 1e-14) << n;
    }
}

TEST(DftNaive, ParsevalInDoubleDouble)
{
    std::size_t n = 243;
    auto x = random_vec(n, 4);
    auto y = fcp::ref::dft_naive(x, -1);
    dd ex{};
    dd ey{};
    for (std::size_t k = 0; k < n; ++k) {
        ex = add(ex,
                 add(fcp::ref::two_prod(x.re[k], x.re[k]), fcp::ref::two_prod(x.im[k], x.im[k])));
        ey = add(ey, add(mul(y.re[k], y.re[k]), mul(y.im[k], y.im[k])));
    }
    // sum |y|^2 = n sum |x|^2
    EXPECT_LT(mag(sub(ey, mul(ex, static_cast<double>(n)))) / ey.hi, 1e-28);
}

TEST(RelError, ZeroForTheRoundedReferenceAndScalesWithAPerturbation)
{
    std::size_t n = 64;
    auto y = fcp::ref::dft_naive(random_vec(n, 9), -1);
    auto yh = round_to_double(y);
    EXPECT_LT(fcp::ref::rel_error(yh, y), 0x1p-52);
    yh.re[3] += 1e-6;
    double e = fcp::ref::rel_error(yh, y);
    EXPECT_GT(e, 1e-9);
    EXPECT_LT(e, 1e-6);
    EXPECT_EQ(fcp::ref::error_bound(12), 96.0 * 0x1p-53);
}

// ---- The batched naive sum and the double-double FFT ---------------------------------------
//
// Every length in the cases below was checked against results/prereg/lengths.tsv by a script
// when these lists were written: each is a train or unlisted length or, where marked, a stress
// length (docs/prereg.md §2 lets those have cases of their own). None is testA or testB.
//
// Not here: prereg §4's own condition on dft_dd_fft, agreement with the naive sum to 2^-80 on
// every n <= 16384 in lengths.tsv, about 5.2e9 n^2 of naive sums in all. It belongs to the exit
// sweep's exit-full tier (M2 design, PR P12), in two parts: the 106 train and stress lengths
// (1.8e9 n^2) in exit-full buckets, and the 154 testA and testB lengths (3.4e9 n^2) as one fixed
// aggregate case with its own TIMEOUT. Both run before any result at 65537 is claimed.

// hi and lo equal as bit patterns, so +0 and -0 differ.
bool same_bits(dd a, dd b)
{
    return std::bit_cast<std::uint64_t>(a.hi) == std::bit_cast<std::uint64_t>(b.hi) &&
           std::bit_cast<std::uint64_t>(a.lo) == std::bit_cast<std::uint64_t>(b.lo);
}

// The first k where a and b differ in any bit, n when they are identical, and SIZE_MAX when a's
// length is not b's.
std::size_t first_difference(const fcp::ref::vec_dd &a, const fcp::ref::vec_dd &b)
{
    const std::size_t n = b.re.size();
    if (a.re.size() != n || a.im.size() != n || b.im.size() != n) {
        return SIZE_MAX;
    }
    for (std::size_t k = 0; k < n; ++k) {
        if (!same_bits(a.re[k], b.re[k]) || !same_bits(a.im[k], b.im[k])) {
            return k;
        }
    }
    return n;
}

// count inputs of length n: those of accuracy_inputs(n) (three random vectors, then the impulse),
// cut short or followed by more random vectors.
std::vector<fcp::ref::vec> some_inputs(std::size_t n, std::size_t count)
{
    std::vector<fcp::ref::vec> in = fcp::ref::accuracy_inputs(n);
    in.resize(std::min(count, in.size()));
    while (in.size() < count) {
        in.push_back(random_vec(n, 0x4d414e59 + 8 * n + in.size()));
    }
    return in;
}

// docs/prereg.md §4's norm between two double-double results: ||a - b||_2 / ||b||_2 over the real
// and imaginary parts together, each difference taken in double-double. NaN when b is zero or the
// lengths differ, so a check that it is small cannot pass on a vacuous comparison.
double rel_diff(const fcp::ref::vec_dd &a, const fcp::ref::vec_dd &b)
{
    const std::size_t n = b.re.size();
    if (a.re.size() != n || a.im.size() != n || b.im.size() != n) {
        return std::nan("");
    }
    double num = 0.0;
    double den = 0.0;
    for (std::size_t k = 0; k < n; ++k) {
        const double dr = sub(a.re[k], b.re[k]).hi;
        const double di = sub(a.im[k], b.im[k]).hi;
        num += dr * dr + di * di;
        den += b.re[k].hi * b.re[k].hi + b.im[k].hi * b.im[k].hi;
    }
    return den > 0.0 ? std::sqrt(num / den) : std::nan("");
}

// The errors a case saw, passing or failing, for the test's XML record (not printed): the largest
// one as log2 (-inf when every error is 0) and how many were NaN. A NaN is counted apart so that
// it cannot hide a large finite error, which std::max would.
struct worst_error {
    double worst = 0.0;
    std::size_t nans = 0;

    void see(double e)
    {
        if (std::isnan(e)) {
            ++nans;
        } else {
            worst = std::max(worst, e);
        }
    }

    void record() const
    {
        std::ostringstream v;
        v << std::log2(worst);
        ::testing::Test::RecordProperty("worst_log2", v.str());
        ::testing::Test::RecordProperty("nan_count", std::to_string(nans));
    }
};

TEST(DftNaive, ManyIsBitIdentical)
{
    // n, inputs, sign: primes, 7-smooth and composite non-smooth n up to 2047 (all train or
    // unlisted), every n mod 4 (the tails of the k blocks), 1 to 5 inputs, both directions.
    // Mismatches are collected and reported once, after the loop.
    struct item {
        std::size_t n;
        std::size_t inputs;
        int sign;
    };
    const item items[] = {
        {1, 1, -1},    {2, 2, 1},   {3, 3, -1},   {4, 4, 1},   {5, 5, -1},   {6, 1, 1},
        {7, 2, -1},    {10, 3, 1},  {11, 4, -1},  {12, 5, 1},  {16, 1, -1},  {19, 2, 1},
        {21, 3, -1},   {23, 4, 1},  {24, 5, -1},  {25, 1, 1},  {26, 2, -1},  {27, 3, 1},
        {31, 4, -1},   {33, 5, 1},  {35, 1, -1},  {36, 2, 1},  {39, 3, -1},  {43, 4, 1},
        {49, 5, -1},   {55, 1, 1},  {63, 2, -1},  {64, 3, 1},  {77, 4, -1},  {91, 5, 1},
        {100, 1, -1},  {101, 2, 1}, {127, 3, -1}, {131, 4, 1}, {143, 5, -1}, {187, 1, 1},
        {257, 2, -1},  {343, 3, 1}, {360, 4, -1}, {521, 5, 1}, {700, 2, -1}, {1003, 4, 1},
        {2047, 1, -1},
    };
    std::size_t expected = 0;
    std::size_t identical = 0;
    std::size_t differing = 0;
    std::ostringstream first; // the first few differences
    for (const item &it : items) {
        expected += it.inputs;
        const std::vector<fcp::ref::vec> xs = some_inputs(it.n, it.inputs);
        const std::vector<fcp::ref::vec_dd> ys = fcp::ref::dft_naive_many(xs, it.sign);
        if (ys.size() != xs.size()) {
            if (++differing <= 8) {
                first << " [n=" << it.n << ": " << ys.size() << " outputs]";
            }
            continue;
        }
        for (std::size_t i = 0; i < xs.size(); ++i) {
            const std::size_t k = first_difference(ys[i], fcp::ref::dft_naive(xs[i], it.sign));
            if (k == it.n) {
                ++identical;
            } else if (++differing <= 8) {
                first << " [n=" << it.n << " input " << i << " k=" << k << "]";
            }
        }
    }
    EXPECT_EQ(differing, 0u) << "first differences:" << first.str();
    EXPECT_EQ(identical, expected);
}

TEST(DftNaive, ManyChecksItsArguments)
{
    EXPECT_TRUE(fcp::ref::dft_naive_many({}, -1).empty());
    const std::vector<fcp::ref::vec> mixed{random_vec(3, 1), random_vec(4, 2)};
    EXPECT_THROW(fcp::ref::dft_naive_many(mixed, -1), std::invalid_argument);
    std::vector<fcp::ref::vec> ragged{random_vec(5, 3), random_vec(5, 4)};
    ragged[1].im.pop_back();
    EXPECT_THROW(fcp::ref::dft_naive_many(ragged, 1), std::invalid_argument);
    const std::vector<fcp::ref::vec> empty{fcp::ref::vec{}};
    EXPECT_THROW(fcp::ref::dft_naive_many(empty, -1), std::invalid_argument);
    const std::vector<fcp::ref::vec> one{random_vec(3, 5)};
    EXPECT_THROW(fcp::ref::dft_naive_many(one, 0), std::invalid_argument);
}

TEST(DftDdFft, AgreesWithNaiveTo2ToTheMinus80)
{
    // docs/prereg.md §4's norm (rel_diff above) at most 2^-80 against the naive sum. n = 1 and 2
    // (M = 1 and 4); primes, 7-smooth and composite non-smooth n; powers of two and their
    // neighbours, where 2n - 1 rounds up to 2n or to 4n; both directions. The input is
    // accuracy_inputs(n)'s first vector. The naive sum comes from dft_naive_many, which
    // ManyIsBitIdentical holds to dft_naive's bits, because it is the faster of the two.
    // Failures are collected and reported once, after the loop.
    struct item {
        std::size_t n;
        int sign;
    };
    const item items[] = {
        // Train or unlisted.
        {1, -1},
        {2, 1},
        {3, -1},
        {4, 1},
        {5, -1},
        {7, 1},
        {16, -1},
        {64, 1},
        {100, -1},
        {127, 1},
        {257, -1},
        {360, 1},
        {521, -1},
        {1023, 1},
        {1024, -1},
        {1025, 1},
        {2047, -1},
        // Stress, the ones up to 4095.
        {509, -1},
        {1019, 1},
        {1031, -1},
        {2039, 1},
        {4079, -1},
        {4095, 1},
    };
    std::size_t failed = 0;
    worst_error worst;
    std::ostringstream first;
    for (const item &it : items) {
        const fcp::ref::vec x = fcp::ref::accuracy_inputs(it.n)[0];
        const std::vector<fcp::ref::vec_dd> naive =
            fcp::ref::dft_naive_many(std::span<const fcp::ref::vec>(&x, 1), it.sign);
        const double d =
            naive.size() == 1 ? rel_diff(fcp::ref::dft_dd_fft(x, it.sign), naive[0]) : std::nan("");
        worst.see(d);
        if (!(d <= 0x1p-80) && ++failed <= 8) {
            first << " [n=" << it.n << " sign " << it.sign << ": " << d << "]";
        }
    }
    EXPECT_EQ(failed, 0u) << "above 2^-80:" << first.str();
    worst.record();
}

TEST(DftDdFft, ImpulseAt65537)
{
    // 65537 is a stress length (lengths.tsv; prereg §2 lets it have a case of its own), and the
    // exit sweep's one length above 16384. The input is accuracy_inputs(65537)'s impulse, at some
    // p. Its forward DFT is y_k = exp(-2*pi*i * p*k/n), the conjugate of cis(p*k mod n, n). Every
    // |y_k| is 1, so the check is the max-abs error over the max-abs output: below 2^-80.
    constexpr std::size_t n = 65537;
    const fcp::ref::vec x = fcp::ref::accuracy_inputs(n)[3];
    const auto p =
        static_cast<std::size_t>(std::find(x.re.begin(), x.re.end(), 1.0) - x.re.begin());
    ASSERT_LT(p, n);
    const fcp::ref::vec_dd y = fcp::ref::dft_dd_fft(x, -1);
    ASSERT_EQ(y.re.size(), n);
    ASSERT_EQ(y.im.size(), n);
    std::size_t over = 0;
    worst_error worst;
    for (std::size_t k = 0; k < n; ++k) {
        const auto w = cis((p * k) % n, n);
        const double er = mag(sub(y.re[k], w.c));
        const double ei = mag(add(y.im[k], w.s));
        worst.see(er);
        worst.see(ei);
        if (!(er < 0x1p-80 && ei < 0x1p-80)) {
            ++over;
        }
    }
    EXPECT_EQ(over, 0u) << "outputs off by 2^-80 or more, of " << n;
    worst.record();
}

TEST(DftDdFft, LegendreSymbolAt65537)
{
    // A second known answer at the stress length 65537, with every output but one nonzero:
    // x_j = (j|p), the Legendre symbol mod the prime p = 65537 (0 at j = 0, +1 on the squares, -1
    // elsewhere), exact in double. As p = 1 mod 4, Gauss's sum gives
    // sum_j (j|p) exp(+-2*pi*i * j*k/p) = (k|p) * sqrt(p) in both directions: real, 0 at k = 0
    // and +-sqrt(p) elsewhere. (A single tone would not do: for prime n its samples are not
    // doubles.) This case runs the inverse direction, ImpulseAt65537 the forward one. The check is
    // the max-abs error over the max-abs output sqrt(p): below 2^-80.
    constexpr std::uint64_t p = 65537;
    std::vector<int> chi(p, -1);
    chi[0] = 0;
    for (std::uint64_t i = 1; i <= (p - 1) / 2; ++i) {
        chi[(i * i) % p] = 1;
    }
    fcp::ref::vec x{std::vector<double>(p), std::vector<double>(p, 0.0)};
    for (std::size_t j = 0; j < p; ++j) {
        x.re[j] = static_cast<double>(chi[j]);
    }
    // sqrt(p) in double-double: one Newton step from the double square root s, with p - s^2 exact.
    const dd pd{static_cast<double>(p), 0.0};
    const double s = std::sqrt(pd.hi);
    const dd r = sub(pd, fcp::ref::two_prod(s, s));
    const dd root = fcp::ref::fast_two_sum(s, r.hi / (2.0 * s));
    ASSERT_LT(mag(sub(mul(root, root), pd)) / pd.hi, 0x1p-100);

    const fcp::ref::vec_dd y = fcp::ref::dft_dd_fft(x, +1);
    ASSERT_EQ(y.re.size(), p);
    ASSERT_EQ(y.im.size(), p);
    std::size_t over = 0;
    worst_error worst;
    for (std::size_t k = 0; k < p; ++k) {
        const dd want = mul(root, static_cast<double>(chi[k]));
        const double er = mag(sub(y.re[k], want)) / root.hi;
        const double ei = mag(y.im[k]) / root.hi;
        worst.see(er);
        worst.see(ei);
        if (!(er < 0x1p-80 && ei < 0x1p-80)) {
            ++over;
        }
    }
    EXPECT_EQ(over, 0u) << "outputs off by 2^-80 * sqrt(p) or more, of " << p;
    worst.record();
}

TEST(DftDdFft, ChecksItsArguments)
{
    EXPECT_THROW(fcp::ref::dft_dd_fft(random_vec(3, 6), 0), std::invalid_argument);
    EXPECT_THROW(fcp::ref::dft_dd_fft(fcp::ref::vec{}, -1), std::invalid_argument);
    fcp::ref::vec ragged = random_vec(5, 7);
    ragged.im.pop_back();
    EXPECT_THROW(fcp::ref::dft_dd_fft(ragged, 1), std::invalid_argument);
    // n = 2^21 + 1 (an unlisted length), one past the largest n it takes: it throws before
    // allocating its working arrays, so this costs only the 34 MB of input.
    const std::size_t too_long = (std::size_t{1} << 21) + 1;
    const fcp::ref::vec big{std::vector<double>(too_long, 0.0), std::vector<double>(too_long, 0.0)};
    EXPECT_THROW(fcp::ref::dft_dd_fft(big, -1), std::invalid_argument);
}

} // namespace
