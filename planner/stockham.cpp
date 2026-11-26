// Stockham autosort Cooley-Tukey, lowered to plan format v1: the C++ form of
// tools/lowerings/lower_stockham.py, which docs/lowerings/stockham-ct.md derives on paper.
// tests/planner_test.cpp checks that both write the same blob for the same arguments.
//
// Pass p of k, for n = l*r*m (l the product of the radices before it, m of those after), is one
// DFT op of radix r over the loops (b, a) with counts (l, m). DIT (TW_IN):
//     dst[b + l*k + l*r*a] = sum_j ( src[b + l*a + l*m*j] * w_{l*r}^(j*b) ) * w_r^(j*k)
// so SRC has inner l*m and strides (1, l), DST inner l and strides (1, l*r). DIF (TW_OUT) has the
// same SRC and DST and multiplies output k by w_{r*m}^(a*k) after the butterfly instead.
#include "builder.hpp"
#include "fcp/planner.hpp"

#include <algorithm>
#include <array>
#include <optional>
#include <stdexcept>
#include <string>

namespace fcp::planner {

using namespace fcp::format;

namespace {

constexpr std::array<unsigned, 7> kLargestFirst = {16, 8, 7, 5, 4, 3, 2};
constexpr std::array<unsigned, 4> kPrimes = {2, 3, 5, 7};

void require_smooth(std::uint64_t n)
{
    if (!is_smooth7(n)) {
        throw std::invalid_argument("fcp::planner: " + std::to_string(n) +
                                    " is 0 or has a prime factor above 7");
    }
}

struct pass {
    std::uint32_t l, r, m;
};

enum role : std::uint8_t { kIn, kOut, kS };

struct schedule_t {
    std::vector<std::array<role, 2>> roles; // (source, destination) of each pass
    bool final_copy = false;
};

// stockham-ct.md section 5. Without IN_PLACE the passes ping-pong between OUT and S, pass p
// writing OUT when k - p is even, so the last pass writes OUT. With IN_PLACE the plan names the
// shared memory only as buffer 1, which starts full: pass 1 reads OUT and writes S, pass p
// writes OUT when p is even, and an odd k ends with the last pass in place on OUT or with
// that pass writing S and a COPY S -> OUT.
schedule_t schedule(std::size_t k, bool in_place, odd_last odd)
{
    schedule_t s;
    role src = in_place ? kOut : kIn;
    for (std::size_t p = 1; p <= k; ++p) {
        role dst;
        if (!in_place) {
            dst = (k - p) % 2 == 0 ? kOut : kS;
        } else if (p == k && k % 2 == 1 && odd == odd_last::in_place) {
            src = kOut; // for k >= 3, pass k - 1 (even) wrote OUT
            dst = kOut;
        } else {
            dst = p % 2 == 0 ? kOut : kS;
        }
        s.roles.push_back({src, dst});
        src = dst;
    }
    s.final_copy = in_place && k % 2 == 1 && odd == odd_last::copy;
    return s;
}

std::uint32_t u32(std::uint64_t v)
{
    if (v > 0xFFFFFFFFu) {
        throw std::invalid_argument("fcp::planner::stockham: a field passes 2^32");
    }
    return static_cast<std::uint32_t>(v);
}

} // namespace

bool is_smooth7(std::uint64_t n)
{
    if (n == 0) {
        return false;
    }
    for (unsigned p : kPrimes) {
        while (n % p == 0) {
            n /= p;
        }
    }
    return n == 1;
}

std::vector<unsigned> greedy_desc(std::uint64_t n)
{
    require_smooth(n);
    std::vector<unsigned> radices;
    while (n > 1) {
        for (unsigned r : kLargestFirst) {
            if (n % r == 0) {
                radices.push_back(r);
                n /= r;
                break;
            }
        }
    }
    return radices;
}

std::vector<unsigned> greedy_asc(std::uint64_t n)
{
    std::vector<unsigned> radices = greedy_desc(n);
    std::sort(radices.begin(), radices.end());
    return radices;
}

std::vector<unsigned> primes_asc(std::uint64_t n)
{
    require_smooth(n);
    std::vector<unsigned> radices;
    for (unsigned p : kPrimes) {
        while (n % p == 0) {
            radices.push_back(p);
            n /= p;
        }
    }
    return radices;
}

format::plan stockham(std::uint64_t n64, std::span<const unsigned> radices,
                      const stockham_options &opt)
{
    if (n64 < 1 || n64 > (std::uint64_t{1} << 28)) {
        throw std::invalid_argument("fcp::planner::stockham: n must be in [1, 2^28]");
    }
    const std::uint32_t n = static_cast<std::uint32_t>(n64);
    builder b(n, opt.inverse, opt.in_place);
    if (n == 1) {
        if (!radices.empty()) {
            throw std::invalid_argument("fcp::planner::stockham: n = 1 takes no radices");
        }
        // The DFT of length 1 is the identity: one COPY writes OUT (F1). Under IN_PLACE it is
        // an in-place COPY of buffer 1, a no-op the verifier still counts.
        b.copy(aff(kOutId), aff(opt.in_place ? kOutId : kInId), {});
        return b.take();
    }

    std::vector<pass> passes;
    std::uint64_t l = 1;
    for (unsigned r : radices) {
        if (r < 2 || n64 % (l * r) != 0) {
            throw std::invalid_argument("fcp::planner::stockham: the radices do not multiply to n");
        }
        passes.push_back({u32(l), r, u32(n64 / (l * r))});
        l *= r;
    }
    if (l != n64) {
        throw std::invalid_argument("fcp::planner::stockham: the radices do not multiply to n");
    }

    const bool dit = opt.tw == twiddles::dit;
    const schedule_t sched = schedule(passes.size(), opt.in_place, opt.odd);
    std::array<std::optional<std::uint8_t>, 3> ids{kInId, kOutId, std::nullopt};
    for (const auto &pair : sched.roles) {
        for (role ro : pair) {
            if (!ids[ro]) {
                ids[ro] = b.scratch(n);
            }
        }
    }

    // One COMPLEX table holds every twiddled pass's segment, in pass order. DIT twiddles are all
    // 1 on the pass with l == 1 (the first), DIF twiddles on the pass with m == 1 (the last);
    // that pass gets no AUX at all.
    std::vector<std::complex<double>> values;
    std::vector<std::optional<std::uint32_t>> bases;
    for (const pass &p : passes) {
        const bool free = dit ? p.l == 1 : p.m == 1;
        if (free) {
            bases.emplace_back();
            continue;
        }
        bases.emplace_back(u32(values.size()));
        if (dit) { // T[j*l + b] = w_{l*r}^(j*b), multiplies input j of the butterfly at b
            for (std::uint64_t j = 0; j < p.r; ++j) {
                for (std::uint64_t bb = 0; bb < p.l; ++bb) {
                    values.push_back(omega(std::uint64_t{p.l} * p.r, j * bb, opt.inverse));
                }
            }
        } else { // T[k*m + a] = w_{r*m}^(a*k), multiplies output k of the butterfly at a
            for (std::uint64_t k = 0; k < p.r; ++k) {
                for (std::uint64_t a = 0; a < p.m; ++a) {
                    values.push_back(omega(std::uint64_t{p.r} * p.m, a * k, opt.inverse));
                }
            }
        }
    }
    std::optional<std::uint8_t> table;
    if (!values.empty()) {
        table = b.complex_table(values);
    }

    for (std::size_t i = 0; i < passes.size(); ++i) {
        const pass &p = passes[i];
        const std::uint8_t src = *ids[sched.roles[i][0]];
        const std::uint8_t dst = *ids[sched.roles[i][1]];
        // Element j of invocation (b, a) is src[b + l*a + (l*m)*j]; output k goes to
        // dst[b + (l*r)*a + l*k].
        const slot_spec src_slot = aff(src, 0, u32(std::uint64_t{p.l} * p.m), {1, p.l});
        const slot_spec dst_slot = aff(dst, 0, p.l, {1, u32(std::uint64_t{p.l} * p.r)});
        const std::vector<std::uint32_t> counts{p.l, p.m};
        const std::optional<std::uint32_t> base = bases[i];
        const bool generic = !is_fixed_radix(p.r) || (opt.generic_pass && !base);
        if (!generic && !base) {
            b.dft(p.r, dst_slot, src_slot, counts);
        } else if (!generic) {
            // DIT twiddles depend on (b, j): stride 1 along b, 0 along a. DIF twiddles depend on
            // (a, k): stride 0 along b, 1 along a.
            const slot_spec tw_slot =
                dit ? aff(*table, *base, p.l, {1, 0}) : aff(*table, *base, p.m, {0, 1});
            b.dft_tw(p.r, dit ? kDftTwIn : kDftTwOut, dst_slot, src_slot, counts, tw_slot);
        } else if (!base && 2 <= p.r && p.r <= kRadixMax) {
            b.generic_dft(p.r, dst_slot, src_slot, b.roots(p.r), counts);
        } else {
            throw std::invalid_argument(
                "fcp::planner::stockham: radix " + std::to_string(p.r) + " on pass " +
                std::to_string(i + 1) +
                " needs twiddles, and format v1 has no GENERIC DFT with TW_IN or TW_OUT");
        }
    }
    if (sched.final_copy) {
        b.copy(aff(kOutId, 0, 0, {1}), aff(*ids[kS], 0, 0, {1}), {n});
    }
    return b.take();
}

void check_innermost_stride(const format::plan &p)
{
    for (std::size_t i = 0; i < p.ops.size(); ++i) {
        const format::op &o = p.ops[i];
        if (o.ndims == 0) {
            continue;
        }
        const bool src_unit = o.src.kind != kSlotNone && o.src.strides[0] == 1;
        const bool dst_unit = o.dst.kind != kSlotNone && o.dst.strides[0] == 1;
        if (!src_unit && !dst_unit) {
            throw std::logic_error("fcp::planner: op " + std::to_string(i) +
                                   " has no unit stride along its innermost loop");
        }
    }
}

format::plan plan(std::uint64_t n, bool inverse, bool in_place)
{
    require_smooth(n);
    stockham_options opt;
    opt.inverse = inverse;
    opt.in_place = in_place;
    const std::vector<unsigned> radices = n == 1 ? std::vector<unsigned>{} : greedy_desc(n);
    format::plan p = stockham(n, radices, opt);
    check_innermost_stride(p);
    return p;
}

std::vector<std::uint8_t> plan_blob(std::uint64_t n, bool inverse, bool in_place)
{
    return serialize(plan(n, inverse, in_place));
}

unsigned accuracy_depth(std::uint64_t n)
{
    unsigned L = 0;
    while (L < 64 && (std::uint64_t{1} << L) < n) {
        ++L;
    }
    return L;
}

} // namespace fcp::planner
