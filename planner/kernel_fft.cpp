// The planner's kernel FFT (fcp/planner/kernel_fft.hpp): mixed-radix decimation in time, smallest
// prime factor first, with Bluestein's algorithm for the prime factors above 64.
//
// For a length len = p * m, with p the smallest prime factor left, the p sub-transforms of length
// m (of the inputs j = s + p*j') are written to out[s*m ..< s*m + m]; then, for each k1 < m, the
// p values out[s*m + k1] are multiplied by omega_len^(s*k1) and their p-point DFT goes to
// out[k1 + m*k2]. Those are the same p positions, so the combine works in place with p values
// of scratch.
#include "fcp/planner/kernel_fft.hpp"

#include "fcp/planner.hpp"
#include "fcp/planner/numtheory.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

namespace fcp::planner {

namespace {

using cd = std::complex<double>;

constexpr std::uint64_t kMaxN = std::uint64_t{1} << 28;

// The complex product, written out: std::complex's operator* also recovers NaN and infinity
// results (C99 Annex G), which these finite values never need, at a cost on every call.
cd mul(cd a, cd b)
{
    return {a.real() * b.real() - a.imag() * b.imag(), a.real() * b.imag() + a.imag() * b.real()};
}

unsigned ceil_log2(std::uint64_t n)
{
    unsigned L = 0;
    while ((std::uint64_t{1} << L) < n) {
        ++L;
    }
    return L;
}

void require_length(std::uint64_t n, const char *who)
{
    if (n == 0 || n > kMaxN) {
        throw std::invalid_argument(std::string("fcp::planner::") + who +
                                    ": the length must be in [1, 2^28], not " + std::to_string(n));
    }
}

// One length n and direction: its prime factors, its roots omega_n^e for every e < n, and, per
// prime factor above 64, the data of its Bluestein transform.
class fft {
  public:
    fft(std::uint64_t n, bool inverse);

    // out[k] = sum_{j < len} in[j*stride] * omega_len^(j*k), where len is n divided by its
    // `depth` smallest prime factors (len = n at depth 0).
    void run(const cd *in, std::size_t stride, std::size_t depth, cd *out);

  private:
    // Bluestein for the prime p: X_k = b_k * sum_j (x_j b_j) conj(b_(k-j)), b_j =
    // omega(2p, j^2 mod 2p), the sum a cyclic convolution of length M >= 2p - 1.
    struct chirp_z {
        std::uint64_t m = 0;
        std::vector<cd> chirp;    // b_j, j < p
        std::vector<cd> spectrum; // F_M(h) / M, h_j = conj(b_|j|) cyclically
        std::unique_ptr<fft> fwd; // F_M, forward
        std::vector<cd> a, b;     // working arrays of length M
    };

    void prime_dft(std::uint64_t p, const cd *t, cd *u);

    std::uint64_t n_;
    std::vector<std::uint64_t> primes_; // ascending, with multiplicity
    std::vector<std::uint64_t> len_;    // len_[d]: n over its d smallest prime factors
    std::vector<cd> w_;                 // omega_n^e, e < n
    std::map<std::uint64_t, chirp_z> big_;
    std::vector<cd> t_, u_; // one combine's p inputs and outputs
};

fft::fft(std::uint64_t n, bool inverse) : n_(n), primes_(factor(n))
{
    len_.assign(primes_.size() + 1, 1);
    for (std::size_t d = primes_.size(); d-- > 0;) {
        len_[d] = len_[d + 1] * primes_[d];
    }
    w_.resize(n);
    for (std::uint64_t e = 0; e < n; ++e) {
        w_[e] = omega(n, e, inverse);
    }
    const std::uint64_t pmax = primes_.empty() ? 1 : primes_.back();
    t_.resize(pmax);
    u_.resize(pmax);
    for (std::uint64_t p : primes_) {
        if (p <= kKernelFftDirectMax || big_.count(p) != 0) {
            continue;
        }
        chirp_z z;
        z.m = next_pow2(2 * p - 1);
        z.chirp.resize(p);
        for (std::uint64_t j = 0; j < p; ++j) {
            z.chirp[j] = omega(2 * p, (j * j) % (2 * p), inverse);
        }
        std::vector<cd> h(z.m, cd{0.0, 0.0});
        for (std::uint64_t j = 0; j < p; ++j) {
            h[j] = std::conj(z.chirp[j]);
            if (j > 0) {
                h[z.m - j] = std::conj(z.chirp[j]);
            }
        }
        z.fwd = std::make_unique<fft>(z.m, false);
        z.spectrum.resize(z.m);
        z.fwd->run(h.data(), 1, 0, z.spectrum.data());
        const double inv_m = 1.0 / static_cast<double>(z.m); // a power of two: exact
        for (cd &v : z.spectrum) {
            v = {v.real() * inv_m, v.imag() * inv_m};
        }
        z.a.resize(z.m);
        z.b.resize(z.m);
        big_.emplace(p, std::move(z));
    }
}

void fft::prime_dft(std::uint64_t p, const cd *t, cd *u)
{
    if (p <= kKernelFftDirectMax) {
        const std::uint64_t step = n_ / p; // omega_p^e = w_[e*step]
        for (std::uint64_t k = 0; k < p; ++k) {
            cd acc = t[0];
            for (std::uint64_t s = 1; s < p; ++s) {
                acc += mul(t[s], w_[((s * k) % p) * step]);
            }
            u[k] = acc;
        }
        return;
    }
    chirp_z &z = big_.at(p);
    for (std::uint64_t j = 0; j < p; ++j) {
        z.a[j] = mul(t[j], z.chirp[j]);
    }
    std::fill(z.a.begin() + static_cast<std::ptrdiff_t>(p), z.a.end(), cd{0.0, 0.0});
    z.fwd->run(z.a.data(), 1, 0, z.b.data());
    // The inverse transform of length M as conj(F_M(conj(.))); the 1/M is in the spectrum.
    for (std::uint64_t i = 0; i < z.m; ++i) {
        z.b[i] = std::conj(mul(z.b[i], z.spectrum[i]));
    }
    z.fwd->run(z.b.data(), 1, 0, z.a.data());
    for (std::uint64_t k = 0; k < p; ++k) {
        u[k] = mul(std::conj(z.a[k]), z.chirp[k]);
    }
}

void fft::run(const cd *in, std::size_t stride, std::size_t depth, cd *out)
{
    const std::uint64_t len = len_[depth];
    if (len == 1) {
        out[0] = in[0];
        return;
    }
    const std::uint64_t p = primes_[depth];
    const std::uint64_t m = len / p;
    for (std::uint64_t s = 0; s < p; ++s) {
        run(in + s * stride, stride * p, depth + 1, out + s * m);
    }
    const std::uint64_t step = n_ / len; // omega_len^e = w_[e*step]
    if (p == 2) {
        for (std::uint64_t k1 = 0; k1 < m; ++k1) {
            const cd a = out[k1];
            const cd b = mul(out[m + k1], w_[k1 * step]);
            out[k1] = a + b;
            out[m + k1] = a - b;
        }
        return;
    }
    for (std::uint64_t k1 = 0; k1 < m; ++k1) {
        t_[0] = out[k1];
        for (std::uint64_t s = 1; s < p; ++s) {
            t_[s] = mul(out[s * m + k1], w_[s * k1 * step]);
        }
        prime_dft(p, t_.data(), u_.data());
        for (std::uint64_t k2 = 0; k2 < p; ++k2) {
            out[k1 + m * k2] = u_[k2];
        }
    }
}

unsigned depth_of(std::uint64_t n)
{
    unsigned extra = 0;
    for (std::uint64_t p : factor(n)) {
        if (p > kKernelFftDirectMax) {
            const std::uint64_t m = next_pow2(2 * p - 1);
            extra = std::max(extra, depth_of(m) + depth_of(m) + depth_of(m));
        }
    }
    return ceil_log2(n) + extra;
}

} // namespace

std::vector<std::complex<double>> kernel_fft(std::span<const std::complex<double>> x, bool inverse)
{
    require_length(x.size(), "kernel_fft");
    fft f(x.size(), inverse);
    std::vector<cd> y(x.size());
    f.run(x.data(), 1, 0, y.data());
    return y;
}

unsigned kernel_fft_depth(std::uint64_t n)
{
    require_length(n, "kernel_fft_depth");
    return depth_of(n);
}

} // namespace fcp::planner
