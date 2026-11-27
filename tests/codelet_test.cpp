// Every generated codelet (core/codelets/, from tools/gen_codelets.py) against the double-double
// reference: each radix, direction and twiddle form, out of place and in place, through both the
// unit-stride loop and the general strided loop.
extern "C" {
#include "codelets.h"
}

#include "dd.hpp"
#include "reference.hpp"
#include "rng.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <vector>

namespace {

using fcp::ref::add;
using fcp::ref::dd;
using fcp::ref::mul;
using fcp::ref::sub;

constexpr std::uint32_t kRadices[] = {2, 3, 4, 5, 7, 8, 16};

struct cdd {
    dd re;
    dd im;
};

cdd cmul(cdd a, cdd b)
{
    return {sub(mul(a.re, b.re), mul(a.im, b.im)), add(mul(a.re, b.im), mul(a.im, b.re))};
}

cdd cadd(cdd a, cdd b)
{
    return {add(a.re, b.re), add(a.im, b.im)};
}

// The r-point DFT of complex double-double inputs, in double-double.
std::vector<cdd> dft_dd(const std::vector<cdd> &x, int sign)
{
    std::size_t r = x.size();
    std::vector<cdd> y(r);
    for (std::size_t k = 0; k < r; ++k) {
        cdd acc{};
        for (std::size_t j = 0; j < r; ++j) {
            auto w = fcp::ref::cis(j * k, r);
            cdd wk{w.c, sign < 0 ? fcp::ref::neg(w.s) : w.s};
            acc = cadd(acc, cmul(x[j], wk));
        }
        y[k] = acc;
    }
    return y;
}

// worst = max(worst, e), except that a NaN error (an output left unwritten: run_case fills y
// with NaN) sticks as +infinity, where std::fmax would drop it.
void take_worst(double &worst, double e)
{
    if (std::isnan(e)) {
        worst = std::numeric_limits<double>::infinity();
    } else if (e > worst) {
        worst = e;
    }
}

struct layout {
    std::uint64_t count, ys, yj, xs, xj, as, aj;
};

// Run one codelet over `count` invocations with the given strides and compare every invocation
// with the reference. Returns the worst relative error over invocations.
double run_case(std::uint32_t r, std::uint32_t tw, int sign, bool in_place, const layout &L,
                std::uint64_t seed)
{
    fcp::ref::SplitMix64 rng(seed);
    auto uni = [&] { return fcp::ref::uniform_pm1(rng.next()); };
    auto span = [&](std::uint64_t s, std::uint64_t j) {
        return (L.count - 1) * s + (r - 1) * j + 1;
    };
    std::size_t nx = static_cast<std::size_t>(span(L.xs, L.xj));
    std::size_t ny = static_cast<std::size_t>(span(L.ys, L.yj));
    std::size_t na = tw == FCP_TW_NONE ? 1 : static_cast<std::size_t>(span(L.as, L.aj));
    std::vector<double> xr(nx), xi(nx), yr(ny, NAN), yi(ny, NAN), ar(na), ai(na);
    for (std::size_t q = 0; q < nx; ++q) {
        xr[q] = uni();
        xi[q] = uni();
    }
    for (std::size_t q = 0; q < na; ++q) {
        double t = 2.0 * std::numbers::pi * uni();
        ar[q] = std::cos(t);
        ai[q] = std::sin(t);
    }
    if (in_place) {
        // The same slot: the inputs live in the DST array at the DST addresses.
        for (std::uint64_t i = 0; i < L.count; ++i) {
            for (std::uint64_t j = 0; j < r; ++j) {
                yr[i * L.ys + j * L.yj] = xr[i * L.xs + j * L.xj];
                yi[i * L.ys + j * L.yj] = xi[i * L.xs + j * L.xj];
            }
        }
    }
    fcp_dft_run run{};
    run.ylen = ny;
    run.xlen = in_place ? 0 : nx;
    run.alen = tw == FCP_TW_NONE ? 0 : na;
    run.yr = yr.data();
    run.yi = yi.data();
    run.xr = in_place ? nullptr : xr.data();
    run.xi = in_place ? nullptr : xi.data();
    run.ar = tw == FCP_TW_NONE ? nullptr : ar.data();
    run.ai = tw == FCP_TW_NONE ? nullptr : ai.data();
    run.count = L.count;
    run.ys = L.ys;
    run.yj = L.yj;
    run.xs = in_place ? L.ys : L.xs;
    run.xj = in_place ? L.yj : L.xj;
    run.as = L.as;
    run.aj = L.aj;
    EXPECT_EQ(fcp_codelet_run(r, tw, sign > 0 ? 1u : 0u, in_place ? 1u : 0u, &run), 1);

    double worst = 0.0;
    for (std::uint64_t i = 0; i < L.count; ++i) {
        std::vector<cdd> x(r);
        for (std::uint64_t j = 0; j < r; ++j) {
            std::size_t q = static_cast<std::size_t>(i * L.xs + j * L.xj);
            x[j] = {dd{xr[q], 0.0}, dd{xi[q], 0.0}};
            if (tw == FCP_TW_IN) {
                std::size_t a = static_cast<std::size_t>(i * L.as + j * L.aj);
                x[j] = cmul(x[j], {dd{ar[a], 0.0}, dd{ai[a], 0.0}});
            }
        }
        auto want = dft_dd(x, sign);
        if (tw == FCP_TW_OUT) {
            for (std::uint64_t k = 0; k < r; ++k) {
                std::size_t a = static_cast<std::size_t>(i * L.as + k * L.aj);
                want[k] = cmul(want[k], {dd{ar[a], 0.0}, dd{ai[a], 0.0}});
            }
        }
        double num = 0.0;
        double den = 0.0;
        for (std::uint64_t k = 0; k < r; ++k) {
            std::size_t q = static_cast<std::size_t>(i * L.ys + k * L.yj);
            double dr = sub(dd{yr[q], 0.0}, want[k].re).hi;
            double di = sub(dd{yi[q], 0.0}, want[k].im).hi;
            num += dr * dr + di * di;
            den += want[k].re.hi * want[k].re.hi + want[k].im.hi * want[k].im.hi;
        }
        take_worst(worst, std::sqrt(num / den));
    }
    return worst;
}

unsigned ceil_log2(std::uint32_t r)
{
    unsigned l = 0;
    while ((1u << l) < r) {
        ++l;
    }
    return l;
}

TEST(Codelets, EveryRadixDirectionAndTwiddleFormWithinTheBound)
{
    std::uint64_t seed = 1;
    for (std::uint32_t r : kRadices) {
        // The twiddle multiply adds one rounding step to the r-point DFT's ceil(log2 r).
        for (std::uint32_t tw : {FCP_TW_NONE, FCP_TW_IN, FCP_TW_OUT}) {
            double bound = fcp::ref::error_bound(ceil_log2(r) + (tw == FCP_TW_NONE ? 0 : 1));
            for (int sign : {-1, 1}) {
                for (std::uint64_t n : {1u, 2u, 5u}) {
                    // Unit stride along the batch, inner stride n (the fast loop), twiddles
                    // unit-stride or broadcast along the batch.
                    layout unit{n, 1, n, 1, n + 3, 1, n + 1};
                    layout bcast{n, 1, n, 1, n + 3, 0, 1};
                    // Invocation-major strides (the general loop), reads spread out.
                    layout strided{n, r, 1, 2 * r + 1, 2, r, 1};
                    for (bool ip : {false, true}) {
                        for (const layout &L : {unit, bcast, strided}) {
                            if (tw == FCP_TW_NONE && &L == &bcast) {
                                continue;
                            }
                            if (ip && &L == &strided) {
                                // In place needs DST == SRC, so reads use DST's dense strides.
                                layout s2{n, r, 1, r, 1, r, 1};
                                EXPECT_LE(run_case(r, tw, sign, true, s2, seed++), bound)
                                    << "r=" << r << " tw=" << tw << " sign=" << sign << " n=" << n;
                                continue;
                            }
                            EXPECT_LE(run_case(r, tw, sign, ip, L, seed++), bound)
                                << "r=" << r << " tw=" << tw << " sign=" << sign << " n=" << n
                                << " ip=" << ip << " xs=" << L.xs << " as=" << L.as;
                        }
                    }
                }
            }
        }
    }
}

TEST(Codelets, AnUnwrittenOutputFailsItsCase)
{
    double worst = 0;
    take_worst(worst, 0.1);
    take_worst(worst, std::numeric_limits<double>::quiet_NaN());
    take_worst(worst, 0.2);
    EXPECT_FALSE(worst <= 1.0);
}

TEST(Codelets, UnknownKeysRunNothing)
{
    double y[64] = {};
    fcp_dft_run run{};
    run.yr = y;
    run.yi = y;
    run.count = 1;
    for (std::uint32_t r : {0u, 1u, 6u, 9u, 32u, 64u, 256u + 2u}) {
        EXPECT_EQ(fcp_codelet_run(r, FCP_TW_NONE, 0, 0, &run), 0) << r;
    }
    EXPECT_EQ(fcp_codelet_run(2, 3, 0, 0, &run), 0);
    // Out-of-range flag bits do not alias another codelet.
    EXPECT_EQ(fcp_codelet_run(2, FCP_TW_NONE, 2, 0, &run), 0);
    EXPECT_EQ(fcp_codelet_run(2, FCP_TW_NONE, 0, 2, &run), 0);
}

} // namespace
