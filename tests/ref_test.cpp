// Tests of the double-double reference (ref/). The reference decides every accuracy verdict, so
// it is checked against exact identities, against an independent double-precision DFT, and
// against the Python generator that docs/prereg.md freezes.
#include "dd.hpp"
#include "reference.hpp"
#include "rng.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <numbers>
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
    auto big = fcp::ref::accuracy_inputs(4096);
    EXPECT_EQ(big[3].re[2527], 1.0);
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
    for (std::size_t n : {1u, 2u, 3u, 5u, 8u, 12u, 17u, 64u}) {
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
    std::size_t n = 60;
    fcp::ref::vec x{std::vector<double>(n, 1.0), std::vector<double>(n, 0.0)};
    auto y = fcp::ref::dft_naive(x, -1);
    EXPECT_LT(mag(sub(y.re[0], dd{60.0, 0.0})), kTiny);
    for (std::size_t k = 1; k < n; ++k) {
        EXPECT_LT(mag(y.re[k]), 1e-28) << k;
        EXPECT_LT(mag(y.im[k]), 1e-28) << k;
    }
}

TEST(DftNaive, InverseOfForwardIsNTimesTheInput)
{
    for (std::size_t n : {7u, 16u, 45u, 128u}) {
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
    for (std::size_t n : {2u, 9u, 31u, 64u, 100u}) {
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
    std::size_t n = 81;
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
    std::size_t n = 32;
    auto y = fcp::ref::dft_naive(random_vec(n, 9), -1);
    auto yh = round_to_double(y);
    EXPECT_LT(fcp::ref::rel_error(yh, y), 0x1p-52);
    yh.re[3] += 1e-6;
    double e = fcp::ref::rel_error(yh, y);
    EXPECT_GT(e, 1e-9);
    EXPECT_LT(e, 1e-6);
    EXPECT_EQ(fcp::ref::error_bound(12), 96.0 * 0x1p-53);
}

} // namespace
