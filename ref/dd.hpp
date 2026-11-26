// Double-double ("double-word") arithmetic for the reference DFT (docs/plan.md §3, Accuracy).
//
// A value is the unevaluated sum hi + lo with |lo| <= ulp(hi) / 2: about 106 bits, because
// long double is plain double on Apple arm64. The algorithms are the error-free transformations
// of Dekker and Knuth, combined as in Joldes, Muller and Popescu, "Tight and rigorous error
// bounds for basic building blocks of double-word arithmetic" (ACM TOMS 44(2), 2017). Each
// function names the algorithm it follows and its proven relative error bound in units of
// u = 2^-53.
//
// They need round-to-nearest. Every product whose rounding error must be captured goes through
// an explicit fma, so no a*b+c is left for the compiler to contract. The fcp_ref target is still
// built with -ffp-contract=off, which a test checks, and -ffast-math is refused here.
#pragma once

#if defined(__FAST_MATH__)
#error "the double-double reference needs IEEE arithmetic: build it without -ffast-math"
#endif

#include <cmath>

namespace fcp::ref {

struct dd {
    double hi = 0.0;
    double lo = 0.0;
};

// 2Sum (Knuth): s + e == a + b exactly.
inline dd two_sum(double a, double b)
{
    double s = a + b;
    double bb = s - a;
    double e = (a - (s - bb)) + (b - bb);
    return {s, e};
}

// Fast2Sum (Dekker): s + e == a + b exactly when |a| >= |b| (or a == 0).
inline dd fast_two_sum(double a, double b)
{
    double s = a + b;
    double e = b - (s - a);
    return {s, e};
}

// 2Prod with an fma: p + e == a * b exactly (barring underflow).
inline dd two_prod(double a, double b)
{
    double p = a * b;
    double e = std::fma(a, b, -p);
    return {p, e};
}

inline dd neg(dd x)
{
    return {-x.hi, -x.lo};
}

// AccurateDWPlusDW (Algorithm 6): relative error <= 3u^2 + 13u^3.
inline dd add(dd x, dd y)
{
    dd s = two_sum(x.hi, y.hi);
    dd t = two_sum(x.lo, y.lo);
    double c = s.lo + t.hi;
    dd v = fast_two_sum(s.hi, c);
    double w = t.lo + v.lo;
    return fast_two_sum(v.hi, w);
}

inline dd sub(dd x, dd y)
{
    return add(x, neg(y));
}

// DWTimesFP3 (Algorithm 9): relative error <= 2u^2.
inline dd mul(dd x, double y)
{
    dd c = two_prod(x.hi, y);
    double cl3 = std::fma(x.lo, y, c.lo);
    return fast_two_sum(c.hi, cl3);
}

// DWTimesDW3 (Algorithm 12): relative error <= 4u^2.
inline dd mul(dd x, dd y)
{
    dd c = two_prod(x.hi, y.hi);
    double tl0 = x.lo * y.lo;
    double tl1 = std::fma(x.hi, y.lo, tl0);
    double cl2 = std::fma(x.lo, y.hi, tl1);
    double cl3 = c.lo + cl2;
    return fast_two_sum(c.hi, cl3);
}

// Long division with two correction steps (the QD library's accurate division): three quotient
// digits, each from the remainder of the previous ones. Its error is a few u^2; it is used only
// for exact small rationals (k / n) and for 1 / k!, where tests check it.
inline dd div(dd x, dd y)
{
    double q1 = x.hi / y.hi;
    dd r = sub(x, mul(y, q1));
    double q2 = r.hi / y.hi;
    r = sub(r, mul(y, q2));
    double q3 = r.hi / y.hi;
    return add(fast_two_sum(q1, q2), dd{q3, 0.0});
}

// The value rounded to the nearest double. hi is that already, because |lo| <= ulp(hi) / 2.
inline double to_double(dd x)
{
    return x.hi;
}

} // namespace fcp::ref
