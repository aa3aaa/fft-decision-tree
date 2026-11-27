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

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <string>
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

// The generated footprint table (FCP_CODELET_FOOTPRINTS), the one fcp_load compiles in.
struct footprint_row {
    std::uint32_t r, tw;
    std::uint64_t dn, dl, dh, sn, sl, sh, an, al, ah;
};
constexpr footprint_row kFootprints[] = {
#define FCP_TEST_FOOTPRINT(R, TW, DN, DL, DH, SN, SL, SH, AN, AL, AH)                              \
    {R, TW, DN, DL, DH, SN, SL, SH, AN, AL, AH},
    FCP_CODELET_FOOTPRINTS(FCP_TEST_FOOTPRINT)
#undef FCP_TEST_FOOTPRINT
};

double nan_with(std::uint64_t payload)
{
    return std::bit_cast<double>(0x7ff8000000000000ull | payload);
}

bool same_bits(const std::vector<double> &a, const std::vector<double> &b)
{
    return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](double x, double y) {
        return std::bit_cast<std::uint64_t>(x) == std::bit_cast<std::uint64_t>(y);
    });
}

// Runs one codelet over L.count invocations, with every element its footprint does not declare
// (in every array, within the span the declared elements reach) set to `fill`. Returns y, re and
// im interleaved, and leaves the input arrays it used in xr_out etc. for the caller to compare.
struct footprint_run {
    std::vector<double> yr, yi, xr, xi, ar, ai;
    std::vector<bool> ydecl, xdecl, adecl;
};

footprint_run run_with_fill(const footprint_row &f, std::uint32_t sign, bool in_place,
                            const layout &L, double fill)
{
    auto span = [&](std::uint64_t s, std::uint64_t j, std::uint64_t hi) {
        return static_cast<std::size_t>((L.count - 1) * s + hi * j + 1);
    };
    footprint_run o;
    const std::size_t ny = span(L.ys, L.yj, f.dh);
    const std::size_t nx = in_place ? 0 : span(L.xs, L.xj, f.sh);
    const std::size_t na = f.an == 0 ? 0 : span(L.as, L.aj, f.ah);
    o.yr.assign(ny, fill);
    o.yi.assign(ny, fill);
    o.xr.assign(nx, fill);
    o.xi.assign(nx, fill);
    o.ar.assign(na, fill);
    o.ai.assign(na, fill);
    o.ydecl.assign(ny, false);
    o.xdecl.assign(nx, false);
    o.adecl.assign(na, false);
    fcp::ref::SplitMix64 rng(f.r * 131u + f.tw * 7u + sign);
    auto uni = [&] { return fcp::ref::uniform_pm1(rng.next()); };
    for (std::uint64_t i = 0; i < L.count; ++i) {
        for (std::uint64_t k = f.dl; k <= f.dh; ++k) {
            o.ydecl[static_cast<std::size_t>(i * L.ys + k * L.yj)] = true;
        }
        for (std::uint64_t j = f.sl; j <= f.sh; ++j) {
            const auto q =
                static_cast<std::size_t>(in_place ? i * L.ys + j * L.yj : i * L.xs + j * L.xj);
            const double re = uni(), im = uni();
            if (in_place) {
                o.yr[q] = re; // SRC is the DST slot: its declared elements hold the inputs
                o.yi[q] = im;
            } else {
                o.xr[q] = re;
                o.xi[q] = im;
                o.xdecl[q] = true;
            }
        }
        for (std::uint64_t j = f.al; f.an != 0 && j <= f.ah; ++j) {
            const auto q = static_cast<std::size_t>(i * L.as + j * L.aj);
            const double t = 2.0 * std::numbers::pi * uni();
            o.ar[q] = std::cos(t);
            o.ai[q] = std::sin(t);
            o.adecl[q] = true;
        }
    }
    const std::vector<double> xr0 = o.xr, xi0 = o.xi, ar0 = o.ar, ai0 = o.ai;
    fcp_dft_run run{};
    run.ylen = ny;
    run.xlen = nx;
    run.alen = na;
    run.yr = o.yr.data();
    run.yi = o.yi.data();
    run.xr = in_place ? nullptr : o.xr.data();
    run.xi = in_place ? nullptr : o.xi.data();
    run.ar = na == 0 ? nullptr : o.ar.data();
    run.ai = na == 0 ? nullptr : o.ai.data();
    run.count = L.count;
    run.ys = L.ys;
    run.yj = L.yj;
    run.xs = in_place ? L.ys : L.xs;
    run.xj = in_place ? L.yj : L.xj;
    run.as = L.as;
    run.aj = L.aj;
    EXPECT_EQ(fcp_codelet_run(f.r, f.tw, sign, in_place ? 1u : 0u, &run), 1);
    // A codelet never writes its inputs or the twiddle table (compared bit for bit: the fills
    // are NaNs).
    EXPECT_TRUE(same_bits(o.xr, xr0) && same_bits(o.xi, xi0)) << "SRC written";
    EXPECT_TRUE(same_bits(o.ar, ar0) && same_bits(o.ai, ai0)) << "AUX written";
    return o;
}

// Every codelet touches exactly the footprint the generated table declares, which is what
// fcp_load's bounds rules assume: two runs with different NaN fills of everything undeclared
// give bit-identical, finite outputs (no undeclared element is read, including DST's own
// earlier contents out of place), every declared DST element is written, and no undeclared DST
// element is (it keeps its fill bit for bit). Reads and writes past the arrays, which are sized
// to the declared span, are the sanitizer builds' to catch.
TEST(Codelets, EachTouchesExactlyItsFootprint)
{
    ASSERT_EQ(std::size(kFootprints), std::size(kRadices) * 3);
    const double fa = nan_with(0x1234), fb = nan_with(0x4321);
    for (const footprint_row &f : kFootprints) {
        const std::uint64_t r = f.r;
        // The unit-stride (vectorised) loop, a broadcast twiddle, and invocation-major strides
        // with gaps between the elements, so that a stray access lands on an undeclared one.
        const layout unit{3, 1, 3, 1, 3, 1, 3};
        const layout bcast{3, 1, 3, 1, 3, 0, 1};
        const layout gaps{3, 2 * r + 3, 2, 3 * r + 1, 3, 2 * r + 1, 2};
        for (std::uint32_t sign : {0u, 1u}) {
            for (bool in_place : {false, true}) {
                for (const layout *L : {&unit, &bcast, &gaps}) {
                    if ((f.tw == FCP_TW_NONE && L == &bcast) || (in_place && L != &gaps)) {
                        continue;
                    }
                    SCOPED_TRACE("r=" + std::to_string(f.r) + " tw=" + std::to_string(f.tw) +
                                 " inverse=" + std::to_string(sign) +
                                 " in_place=" + std::to_string(in_place) +
                                 (L == &unit    ? " unit"
                                  : L == &bcast ? " bcast"
                                                : " gaps"));
                    const footprint_run a = run_with_fill(f, sign, in_place, *L, fa);
                    const footprint_run b = run_with_fill(f, sign, in_place, *L, fb);
                    for (std::size_t q = 0; q < a.yr.size(); ++q) {
                        for (int part = 0; part < 2; ++part) {
                            const double va = part == 0 ? a.yr[q] : a.yi[q];
                            const double vb = part == 0 ? b.yr[q] : b.yi[q];
                            if (a.ydecl[q]) {
                                EXPECT_TRUE(std::isfinite(va)) << "DST " << q << " unwritten, "
                                                               << "or it read a fill";
                                EXPECT_EQ(std::bit_cast<std::uint64_t>(va),
                                          std::bit_cast<std::uint64_t>(vb))
                                    << "DST " << q << " depends on an undeclared element";
                            } else {
                                EXPECT_EQ(std::bit_cast<std::uint64_t>(va),
                                          std::bit_cast<std::uint64_t>(fa))
                                    << "undeclared DST " << q << " written";
                            }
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
