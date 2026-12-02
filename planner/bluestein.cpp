// Bluestein's algorithm (fcp/planner/bluestein.hpp): tools/lowerings/lower_bluestein.py's
// build_bluestein, op for op and in the model's buffer and table order, so the bytes match
// (tests/bluestein_test.cpp holds them to the model's corpus). The transforms of length M are the
// shared passes (passes.hpp) with one vector. batched_dft does not fit: it takes the codelet where
// the model has one GENERIC op, and one op where the model can be asked for passes.
#include "fcp/planner/bluestein.hpp"

#include "builder.hpp"
#include "convolution.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/kernel_fft.hpp"
#include "fcp/planner/numtheory.hpp"
#include "passes.hpp"

#include <algorithm>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fcp::planner {

using namespace fcp::format;

namespace {

std::string str(std::uint64_t v)
{
    return std::to_string(v);
}

// What a request comes to: M, and how its two transforms run. M = 1 has neither form.
struct choice {
    std::uint64_t m = 1;
    bool generic = false;          // one GENERIC op of radix M
    std::vector<unsigned> radices; // else one op per pass
};

// The bytes of the blob, in closed form (bluestein.md section 6), so that a plan the format cannot
// hold is refused before its tables are computed.
std::uint64_t plan_bytes(std::uint64_t n, const choice &c)
{
    const std::uint64_t k = c.generic ? 1 : c.radices.size(); // ops of one transform
    const std::uint64_t ops = c.m == 1 ? 3 : 2 * k + 4;
    const std::uint64_t buffers = c.m == 1 ? 3 : 4;
    std::uint64_t tables = 3;                                     // chirp, kernel and rev
    std::uint64_t data = 16 * n + 16 * c.m + (4 * n + 7) / 8 * 8; // the same three
    if (c.generic) {
        ++tables;
        data += 16 * c.m;
    }
    std::uint64_t lr = 1; // l*r of each pass; the first has no twiddles
    for (std::size_t p = 0; p < c.radices.size(); ++p) {
        lr *= c.radices[p];
        if (p > 0) {
            ++tables;
            data += 16 * lr;
        }
    }
    return kHeaderSize + kBufferEntrySize * buffers + kTableEntrySize * tables +
           kOpRecordSize * ops + data;
}

// Decides everything bluestein.hpp says is refused, from the arguments alone.
choice resolve(const char *who, std::uint64_t n, const bluestein_options &opt)
{
    const std::string name = std::string("fcp::planner::") + who + ": ";
    if (n == 0 || n > std::numeric_limits<std::uint32_t>::max()) {
        throw std::invalid_argument(name + "n = " + str(n) + " is not in [1, 2^32)");
    }
    if (opt.inner != bluestein_inner::automatic && opt.inner != bluestein_inner::generic &&
        opt.inner != bluestein_inner::stockham) {
        throw std::invalid_argument(name + "inner " + str(static_cast<unsigned>(opt.inner)) +
                                    " is out of range");
    }
    const std::uint64_t lo = 2 * n - 1;
    const std::vector<std::uint64_t> allowed = smooth7_in(lo, next_pow2(lo));
    if (opt.m != 0 && !std::binary_search(allowed.begin(), allowed.end(), opt.m)) {
        throw std::invalid_argument(name + "M = " + str(opt.m) +
                                    " is not a 7-smooth length in [2n - 1, the next power of two] "
                                    "= [" +
                                    str(lo) + ", " + str(next_pow2(lo)) + "]");
    }
    choice c;
    c.m = opt.m != 0 ? opt.m : allowed.front(); // a power of two is 7-smooth
    if (opt.inner == bluestein_inner::generic && c.m > kRadixMax) {
        throw std::invalid_argument(name +
                                    "a GENERIC op has a radix up to 64, not M = " + str(c.m));
    }
    const builder_limits limits;
    if (2 * c.m > limits.work_elems) {
        throw unlowerable(v1_limit::work_elems, name + "two buffers of M = " + str(c.m) +
                                                    " need more than 2^28 work elements");
    }
    if (c.m > 1) {
        c.generic = opt.inner == bluestein_inner::generic ||
                    (opt.inner == bluestein_inner::automatic && c.m <= kRadixMax);
        if (!c.generic) {
            for (const pass_step &p : dit_passes(c.m)) {
                c.radices.push_back(p.r); // fixed radices, as M is 7-smooth
            }
        }
    }
    const std::uint64_t bytes = plan_bytes(n, c);
    if (bytes > limits.blob_bytes) {
        throw unlowerable(v1_limit::blob_bytes, name + "the plan for n = " + str(n) +
                                                    " with M = " + str(c.m) + " has " + str(bytes) +
                                                    " bytes, more than 2^31");
    }
    return c;
}

// Emits the DFT of length M of the plan's direction, once for each of the two transforms. Both
// read the same tables, which the model makes when it builds its _InnerDFT, before the first op.
class transform {
  public:
    transform(builder &b, const choice &c) : b_(b), c_(c), M_(static_cast<std::uint32_t>(c.m))
    {
        if (c.generic) {
            tables_.push_back(b.roots(static_cast<unsigned>(M_)));
        }
        std::uint32_t l = 1;
        for (unsigned r : c.radices) {
            if (l > 1) {
                tables_.push_back(b.complex_table(pass_twiddles(l, r, b.inverse())));
            }
            l *= r;
        }
    }

    // From buffer src, with `other` as the second buffer of the ping-pong. Returns the buffer that
    // holds the result: src after an even number of ops, other after an odd one.
    std::uint8_t emit(std::uint8_t src, std::uint8_t other) const
    {
        if (c_.generic) {
            generic_dft_pass(b_, {static_cast<unsigned>(M_), 1, 1, 1}, real_region(src),
                             real_region(other), tables_.front());
            return other;
        }
        std::uint32_t l = 1;
        std::size_t next_table = 0;
        for (unsigned r : c_.radices) {
            std::optional<slot_spec> tw;
            if (l > 1) {
                tw = twiddle_aux(tables_.at(next_table++), r);
            }
            codelet_pass(b_, {r, l, M_ / (l * r), 1}, real_region(src), real_region(other), tw);
            std::swap(src, other);
            l *= r;
        }
        return src;
    }

  private:
    builder &b_;
    const choice &c_;
    std::uint32_t M_;
    std::vector<std::uint8_t> tables_; // the roots, or the twiddles of passes 2, 3, ...
};

} // namespace

// c_j = omega_2n^(j^2 mod 2n) in the plan's direction. The exponent is exact: j < n < 2^32, so j^2
// fits 64 bits, and omega takes it in [0, 2n).
std::vector<std::complex<double>> bluestein_chirp(std::uint64_t n, bool inverse)
{
    std::vector<std::complex<double>> c;
    c.reserve(n);
    for (std::uint64_t j = 0; j < n; ++j) {
        c.push_back(omega(2 * n, j * j % (2 * n), inverse));
    }
    return c;
}

// F(h)/M, the spectrum of the cyclic kernel of conj(c): h_m = conj(c_m) for |m| < n with the
// negative lags at the top, and 0 in between. The DFT is of the plan's direction; h is even, so the
// other direction has the same values.
std::vector<std::complex<double>> bluestein_kernel(const std::vector<std::complex<double>> &c,
                                                   std::uint64_t M, bool inverse)
{
    std::vector<std::complex<double>> h(M);
    h[0] = std::conj(c[0]);
    for (std::size_t m = 1; m < c.size(); ++m) {
        h[m] = std::conj(c[m]);
        h[M - m] = h[m];
    }
    std::vector<std::complex<double>> k = kernel_fft(h, inverse);
    for (std::complex<double> &v : k) {
        v /= static_cast<double>(M);
    }
    return k;
}

format::plan bluestein(std::uint64_t n, const bluestein_options &opt)
{
    const choice c = resolve("bluestein", n, opt);
    const auto n32 = static_cast<std::uint32_t>(n);
    const auto M = static_cast<std::uint32_t>(c.m);
    builder b(n32, opt.inverse, opt.in_place);

    const std::uint8_t first = b.scratch(M);                  // A
    const std::uint8_t second = M > 1 ? b.scratch(M) : first; // B
    std::uint8_t t_chirp = 0;
    std::uint8_t t_kernel = 0;
    {
        const std::vector<std::complex<double>> values = bluestein_chirp(n, opt.inverse);
        t_chirp = b.complex_table(values);
        t_kernel = b.complex_table(bluestein_kernel(values, c.m, opt.inverse));
    }
    // rev[k] = -k mod M. Its bound is M, the whole buffer it reads, so that rule I1 asks for all of
    // that buffer to be written; it is no permutation of [0, n).
    std::vector<std::uint32_t> rev;
    rev.reserve(n);
    for (std::uint32_t k = 0; k < n32; ++k) {
        rev.push_back(k == 0 ? 0 : M - k);
    }
    const std::uint8_t t_rev = b.index_table(std::move(rev), M);
    const transform dft(b, c);

    // x_j c_j, zero-padded to M. IN_PLACE, the plan names the shared memory as OUT only.
    b.cmul(aff(first, 0, 0, {1}), aff(opt.in_place ? kOutId : kInId, 0, 0, {1}),
           aff(t_chirp, 0, 0, {1}), {n32});
    if (M > n32) {
        b.zero(aff(first, n32, 0, {1}), {M - n32});
    }
    // Two transforms of the plan's direction around the product with the kernel: the result is the
    // convolution with conj(c), reversed.
    const std::uint8_t spectrum = dft.emit(first, second);
    b.cmul(aff(spectrum, 0, 0, {1}), aff(spectrum, 0, 0, {1}), aff(t_kernel, 0, 0, {1}), {M});
    const std::uint8_t result = dft.emit(spectrum, spectrum == first ? second : first);
    b.cmul(aff(kOutId, 0, 0, {1}), idx(result, t_rev, 0, 0, {1}), aff(t_chirp, 0, 0, {1}), {n32});

    if (b.blob_bytes() != plan_bytes(n, c)) {
        throw std::logic_error("fcp::planner::bluestein: the plan has " + str(b.blob_bytes()) +
                               " bytes, not " + str(plan_bytes(n, c)));
    }
    return b.take();
}

tree bluestein_tree(std::uint64_t n, const bluestein_options &opt)
{
    const choice c = resolve("bluestein_tree", n, opt);
    const tree inner = c.radices.empty() ? direct_node(c.m)
                                         : stockham_tree(c.m, c.radices, split_order::dit, false);
    return bluestein_node(n, c.m, inner, inner, kernel_fft_depth(c.m));
}

} // namespace fcp::planner
