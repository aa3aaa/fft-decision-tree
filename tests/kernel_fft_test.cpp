// The planner's kernel FFT (fcp/planner/kernel_fft.hpp): within 8*u*L of the double-double
// reference, L its own D3 depth, on the four pre-registered accuracy inputs in both directions,
// and that depth against decision D3 worked by hand. Every length is a non-test length
// (docs/prereg.md section 2): the aggregate case filters [1, 256] through the table and checks
// the rest with require_non_test, and it reports its failures once, at the end.
#include "dd.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/kernel_fft.hpp"
#include "prereg_lengths.hpp"
#include "reference.hpp"
#include "rng.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace fcp;
using cd = std::complex<double>;

std::vector<cd> to_complex(const ref::vec &x, bool conjugate)
{
    std::vector<cd> out(x.re.size());
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = {x.re[i], conjugate ? -x.im[i] : x.im[i]};
    }
    return out;
}

ref::vec to_vec(const std::vector<cd> &y)
{
    ref::vec out{std::vector<double>(y.size()), std::vector<double>(y.size())};
    for (std::size_t i = 0; i < y.size(); ++i) {
        out.re[i] = y[i].real();
        out.im[i] = y[i].imag();
    }
    return out;
}

ref::vec_dd conj(ref::vec_dd y)
{
    for (ref::dd &v : y.im) {
        v = ref::neg(v);
    }
    return y;
}

// ||x||_2, summed in double-double: a double sum of 785032 squares could be off by more than
// the bound itself.
double norm2(const ref::vec &x)
{
    ref::dd acc{};
    for (std::size_t j = 0; j < x.re.size(); ++j) {
        acc = ref::add(acc, ref::two_prod(x.re[j], x.re[j]));
        acc = ref::add(acc, ref::two_prod(x.im[j], x.im[j]));
    }
    return std::sqrt(ref::to_double(acc));
}

std::string join(const std::vector<std::string> &lines)
{
    std::string all;
    for (const std::string &l : lines) {
        all += l + "\n";
    }
    return all;
}

// The direct sums for N up to 4078: every non-test N <= 256 (mixed radix, direct prime factors
// up to 64, and Bluestein for the primes from 73 up), and the even lengths 508 = 4*127,
// 1018 = 2*509, 1030 = 2*5*103, 2038 = 2*1019 and 4078 = 2*2039, the shapes of Rader kernels
// (p - 1 for p = 509, 1019, 1031, 2039, 4079). The inverse runs on conj(x), whose unscaled
// inverse DFT is conj(DFT(x)), so one reference serves both directions.
TEST(KernelFft, WithinBoundOfReference)
{
    std::vector<std::uint64_t> ns;
    for (std::uint64_t n = 1; n <= 256; ++n) {
        if (!fcp::prereg::is_test_length(n)) {
            ns.push_back(n);
        }
    }
    EXPECT_EQ(ns.size(), 197u); // 256 minus the 59 test lengths up to 256
    for (std::uint64_t n : {508u, 1018u, 1030u, 2038u, 4078u}) {
        fcp::prereg::require_non_test(n);
        ns.push_back(n);
    }
    std::vector<std::string> failures;
    double worst = 0;
    std::string worst_at;
    for (std::uint64_t n : ns) {
        const unsigned L = planner::kernel_fft_depth(n);
        const double bound = ref::error_bound(L);
        const std::vector<ref::vec> inputs = ref::accuracy_inputs(n);
        const std::vector<ref::vec_dd> refs = ref::dft_naive_many(inputs, -1);
        for (bool inverse : {false, true}) {
            for (std::size_t i = 0; i < inputs.size(); ++i) {
                const std::vector<cd> y =
                    planner::kernel_fft(to_complex(inputs[i], inverse), inverse);
                const double err = ref::rel_error(to_vec(y), inverse ? conj(refs[i]) : refs[i]);
                const std::string at = "n " + std::to_string(n) + (inverse ? " inv" : " fwd") +
                                       " input " + std::to_string(i);
                if (!(err <= bound)) {
                    failures.push_back(at + ": error " + std::to_string(err) + " > " +
                                       std::to_string(bound) + " (L " + std::to_string(L) + ")");
                }
                const double frac = bound > 0 ? err / bound : err;
                if (frac > worst) {
                    worst = frac;
                    worst_at = at;
                }
            }
        }
    }
    EXPECT_TRUE(failures.empty()) << failures.size() << " failures:\n" << join(failures);
    RecordProperty("worst_fraction_of_bound", std::to_string(worst));
    RecordProperty("worst_at", worst_at);
}

// 785032 = 8 * 98129, the kernel length of Rader form (a) for the train length 785033: eight
// internal Bluestein transforms of the prime 98129. The naive double-double sum is out of reach
// (6e11 steps), so the checks are ones the reference can afford, all within the same bound:
//   - the impulse input (the fourth pre-registered input) against its closed form
//     y_k = omega^(t*k), from ref::cis, over every bin, in the norm of the bound;
//   - each random input at a fixed sample of 8 bins, against the double-double sum over all j,
//     with the error of each bin measured against the rms output ||x||_2 (Parseval);
//   - Parseval itself on the whole output: | ||yhat||_2 - sqrt(n) ||x||_2 | <= bound * sqrt(n)
//   ||x||_2,
//     which every output within the bound satisfies.
TEST(KernelFft, LargeLengthWithBluesteinFactor)
{
    constexpr std::uint64_t n = 785032;
    fcp::prereg::require_non_test(n);
    const double bound = ref::error_bound(planner::kernel_fft_depth(n));
    const std::vector<ref::vec> inputs = ref::accuracy_inputs(n);

    // cis(e, n) for every e < n: the exact angles both checks read.
    std::vector<ref::cis_dd> w(n);
    for (std::uint64_t e = 0; e < n; ++e) {
        w[e] = ref::cis(e, n);
    }
    // Bins: 0, 1, n/2, n - 1, and four more from a fixed SplitMix64 stream, so that both
    // factors' residues vary.
    std::vector<std::uint64_t> bins = {0, 1, n / 2, n - 1};
    ref::SplitMix64 rng(0x4b45524e454c3031ULL); // "KERNEL01"
    while (bins.size() < 8) {
        bins.push_back(rng.below(n));
    }

    std::vector<std::string> failures;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        const ref::vec &x = inputs[i];
        const bool impulse = i + 1 == inputs.size();
        // The forward reference at the bins (or every bin, for the impulse).
        ref::vec_dd y_ref{std::vector<ref::dd>(n), std::vector<ref::dd>(n)};
        std::size_t t = 0;
        if (impulse) {
            t = static_cast<std::size_t>(std::find(x.re.begin(), x.re.end(), 1.0) - x.re.begin());
            ASSERT_LT(t, n);
            for (std::uint64_t k = 0; k < n; ++k) {
                const ref::cis_dd &c = w[(t * k) % n];
                y_ref.re[k] = c.c;
                y_ref.im[k] = ref::neg(c.s);
            }
        } else {
            for (std::uint64_t k : bins) {
                ref::dd re{};
                ref::dd im{};
                for (std::uint64_t j = 0; j < n; ++j) {
                    // (xr + i xi)(c - i s) = (xr c + xi s) + i (xi c - xr s)
                    const ref::cis_dd &c = w[(j * k) % n];
                    re = ref::add(re, ref::add(ref::mul(c.c, x.re[j]), ref::mul(c.s, x.im[j])));
                    im = ref::add(im, ref::sub(ref::mul(c.c, x.im[j]), ref::mul(c.s, x.re[j])));
                }
                y_ref.re[k] = re;
                y_ref.im[k] = im;
            }
        }
        const double rms = norm2(x); // ||x||_2, so ||y||_2 = sqrt(n) ||x||_2 (Parseval)
        for (bool inverse : {false, true}) {
            const std::vector<cd> y = planner::kernel_fft(to_complex(x, inverse), inverse);
            const std::string at =
                std::string(inverse ? "inv" : "fwd") + " input " + std::to_string(i);
            if (y.size() != n) {
                failures.push_back(at + ": " + std::to_string(y.size()) + " outputs");
                continue;
            }
            const ref::vec yv = to_vec(y);
            const ref::vec_dd want = inverse ? conj(y_ref) : y_ref;
            if (impulse) {
                const double err = ref::rel_error(yv, want);
                if (!(err <= bound)) {
                    failures.push_back(at + ": error " + std::to_string(err));
                }
            } else {
                for (std::uint64_t k : bins) {
                    const double dr = ref::to_double(ref::sub(ref::dd{yv.re[k], 0.0}, want.re[k]));
                    const double di = ref::to_double(ref::sub(ref::dd{yv.im[k], 0.0}, want.im[k]));
                    const double err = std::sqrt(dr * dr + di * di) / rms;
                    if (!(err <= bound)) {
                        failures.push_back(at + " bin " + std::to_string(k) + ": error " +
                                           std::to_string(err));
                    }
                }
            }
            const double y_norm = norm2(yv);
            const double expect = std::sqrt(static_cast<double>(n)) * rms;
            if (!(std::abs(y_norm - expect) <= bound * expect)) {
                failures.push_back(at + ": Parseval " + std::to_string(y_norm) + " against " +
                                   std::to_string(expect));
            }
        }
    }
    EXPECT_TRUE(failures.empty()) << failures.size() << " failures:\n" << join(failures);
}

// Decision D3 on the kernel FFT's own tree: ceil(log2 n) for the mixed-radix node, plus, for the
// worst prime factor p above 64, the internal Bluestein's forward transform, kernel transform and
// inverse transform of length M = the power of two >= 2p - 1, each log2 M. Worked by hand.
TEST(KernelFft, DepthFollowsTheRule)
{
    struct row {
        std::uint64_t n;
        unsigned depth;
    };
    const std::vector<row> rows = {
        {1, 0},       {2, 1},     {36, 6},    {47, 6},   // a prime up to 64: a direct leaf
        {64, 6},      {94, 7},                           // 2 * 47
        {100, 7},     {1024, 10}, {3000, 12}, {127, 31}, // 7 + 3*8, M = 256 >= 253
        {254, 32},                                       // 8 + 3*8
        {1018, 40},                                      // 10 + 3*10, 509: M = 1024
        {1030, 35},                                      // 11 + 3*8, 103: M = 256
        {4078, 48},                                      // 12 + 3*12, 2039: M = 4096
        {6059, 37},                                      // 73 * 83: 13 + 3*8, both M = 256
        {7379, 40},                                      // 47 * 157: 13 + 3*9, the 47 adds nothing
        {9563, 41},                                      // 73 * 131: 14 + max(3*8, 3*9)
        {65537, 71},                                     // 17 + 3*18, M = 262144
        {785032, 74},                                    // 8 * 98129: 20 + 3*18, M = 262144
    };
    for (const row &r : rows) {
        fcp::prereg::require_non_test(r.n);
        EXPECT_EQ(planner::kernel_fft_depth(r.n), r.depth) << "n " << r.n;
    }
    EXPECT_THROW(planner::kernel_fft_depth(0), std::invalid_argument);
}

TEST(KernelFft, RefusesAnEmptyInput)
{
    fcp::prereg::require_non_test(1);
    EXPECT_THROW(planner::kernel_fft(std::vector<cd>{}, false), std::invalid_argument);
    const std::vector<cd> one = {{2.5, -1.0}};
    EXPECT_EQ(planner::kernel_fft(one, true), one);
}

} // namespace
