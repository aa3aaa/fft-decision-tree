// The Good-Thomas lowerings (fcp/planner/goodthomas.hpp): tools/lowerings/lower_goodthomas.py's
// lower_gt and lower_gt_ct, op for op and in the model's table order, so the bytes match
// (tests/goodthomas_test.cpp holds them to the model's corpus).
#include "fcp/planner/goodthomas.hpp"

#include "builder.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/numtheory.hpp"

#include <complex>
#include <cstdint>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::planner {

using namespace fcp::format;

namespace {

constexpr std::uint64_t kFactorMax = kRadixMax; // each factor is one direct DFT op

std::string str(std::uint64_t v)
{
    return std::to_string(v);
}

// The grid's maps need n1, n2 >= 2, gcd 1, and n = n1*n2 within a u32 table entry.
void check_grid(const char *who, std::uint64_t n1, std::uint64_t n2)
{
    if (n1 < 2 || n2 < 2 || n1 > std::numeric_limits<std::uint32_t>::max() / n2) {
        throw std::invalid_argument(std::string("fcp::planner::") + who + ": factors " + str(n1) +
                                    " and " + str(n2) + " need n1, n2 >= 2 and n1*n2 < 2^32");
    }
    if (std::gcd(n1, n2) != 1) {
        throw std::invalid_argument(std::string("fcp::planner::") + who +
                                    ": Good-Thomas needs coprime factors, got " + str(n1) +
                                    " and " + str(n2));
    }
}

// lower_goodthomas.py's _check_factors, and the variant and placement lower_gt accepts.
void check_flat(const char *who, std::uint64_t n1, std::uint64_t n2, gt_variant variant)
{
    for (std::uint64_t f : {n1, n2}) {
        if (f < 2 || f > kFactorMax) {
            throw std::invalid_argument(std::string("fcp::planner::") + who + ": factor " + str(f) +
                                        " outside [2, 64]: use good_thomas_ct");
        }
    }
    check_grid(who, n1, n2);
    if (variant != gt_variant::scratch && variant != gt_variant::direct &&
        variant != gt_variant::rotated) {
        throw std::invalid_argument(std::string("fcp::planner::") + who + ": variant " +
                                    str(static_cast<unsigned>(variant)) + " is out of range");
    }
}

// lower_gt_ct's condition: n1, p, q in [2, 64], p*q > 64, gcd(n1, p*q) = 1.
void check_ct(const char *who, std::uint64_t n1, std::uint64_t p, std::uint64_t q)
{
    for (std::uint64_t f : {n1, p, q}) {
        if (f < 2 || f > kFactorMax) {
            throw std::invalid_argument(std::string("fcp::planner::") + who +
                                        ": n1, p and q must be in [2, 64], not " + str(f));
        }
    }
    if (p * q <= kFactorMax) {
        throw std::invalid_argument(std::string("fcp::planner::") + who + ": p*q = " + str(p * q) +
                                    " is at most 64: use good_thomas");
    }
    check_grid(who, n1, p * q);
}

// A factor r's op runs its codelet only for an unrotated DFT of a fixed radix (_dft).
bool uses_codelet(std::uint64_t r, std::uint64_t rotation)
{
    return r <= kRadixMax && is_fixed_radix(static_cast<unsigned>(r)) && rotation % r == 1;
}

tree leaf(std::uint64_t r, std::uint64_t rotation)
{
    return uses_codelet(r, rotation) ? codelet_node(r) : direct_node(r);
}

// lower_goodthomas.py's _dft: one batched r-point DFT op with root omega_r^rotation, the codelet
// where uses_codelet allows it, else the GENERIC DFT with its roots table made just before the
// op, as the model makes it.
void dft(builder &b, std::uint64_t r, const slot_spec &dst, const slot_spec &src,
         const std::vector<std::uint32_t> &counts, std::uint64_t rotation = 1)
{
    const auto radix = static_cast<unsigned>(r); // r <= 64, checked by the callers
    if (uses_codelet(r, rotation)) {
        b.dft(radix, dst, src, counts);
        return;
    }
    const std::uint8_t roots = b.roots(radix, rotation);
    b.generic_dft(radix, dst, src, roots, counts);
}

std::uint32_t u32(std::uint64_t v)
{
    return static_cast<std::uint32_t>(v); // every caller's v is at most n < 2^32 (check_grid)
}

} // namespace

std::vector<std::uint32_t> ruritanian_map(std::uint64_t n1, std::uint64_t n2)
{
    check_grid("ruritanian_map", n1, n2);
    const std::uint64_t n = n1 * n2;
    std::vector<std::uint32_t> out;
    out.reserve(n);
    for (std::uint64_t a = 0; a < n1; ++a) {
        for (std::uint64_t b = 0; b < n2; ++b) {
            out.push_back(u32((n2 * a + n1 * b) % n));
        }
    }
    return out;
}

std::vector<std::uint32_t> crt_map(std::uint64_t n1, std::uint64_t n2)
{
    check_grid("crt_map", n1, n2);
    const std::uint64_t n = n1 * n2;
    const std::uint64_t e1 = n2 * mod_inverse(n2, n1); // 1 mod n1, 0 mod n2
    const std::uint64_t e2 = n1 * mod_inverse(n1, n2); // 0 mod n1, 1 mod n2
    std::vector<std::uint32_t> out;
    out.reserve(n);
    for (std::uint64_t a = 0; a < n1; ++a) {
        for (std::uint64_t b = 0; b < n2; ++b) {
            out.push_back(u32((e1 * a + e2 * b) % n)); // e1, e2 < n and a, b < n < 2^32
        }
    }
    return out;
}

format::plan good_thomas(std::uint64_t n1, std::uint64_t n2, gt_variant variant, bool inverse,
                         bool in_place)
{
    check_flat("good_thomas", n1, n2, variant);
    if (variant == gt_variant::direct && in_place) {
        throw std::invalid_argument(
            "fcp::planner::good_thomas: 'direct' reads the input through R and writes OUT "
            "through C in one op; with IN_PLACE both are buffer 1, and A1 rejects the two "
            "different slots; use 'rotated'");
    }
    const std::uint32_t n = u32(n1 * n2);
    const std::uint32_t c2 = u32(n2);
    builder b(n, inverse, in_place);
    // q = n2*(j1 or k1) + j2: op 0 has one invocation per j2 (strides [1], inner n2), op 1 one
    // per k1 (strides [n2], inner 1).
    auto op0 = [&](const slot_spec &s) {
        slot_spec out = s;
        out.inner = c2;
        out.strides = {1};
        return out;
    };
    auto op1 = [&](const slot_spec &s) {
        slot_spec out = s;
        out.inner = 1;
        out.strides = {c2};
        return out;
    };
    // With IN_PLACE the plan names the shared memory only as buffer 1 (format section 4), so op 0
    // reads the input there.
    const std::uint8_t src0 = in_place ? kOutId : kInId;
    const std::vector<std::uint32_t> counts0{c2};
    const std::vector<std::uint32_t> counts1{u32(n1)};

    switch (variant) {
    case gt_variant::scratch: {
        const std::uint8_t s = b.scratch(n);
        const std::uint8_t t_r = b.index_table(ruritanian_map(n1, n2), n);
        const std::uint8_t t_c = b.index_table(crt_map(n1, n2), perm);
        dft(b, n1, op0(aff(s)), op0(idx(src0, t_r)), counts0);
        dft(b, n2, op1(idx(kOutId, t_c)), op1(aff(s)), counts1);
        break;
    }
    case gt_variant::direct: {
        const std::uint8_t t_r = b.index_table(ruritanian_map(n1, n2), n);
        const std::uint8_t t_c = b.index_table(crt_map(n1, n2), perm);
        // OUT itself is the intermediate grid: op 0 leaves cell (k1, j2) at OUT[C[n2 k1 + j2]],
        // where op 1 finds it through the same table position and overwrites it.
        dft(b, n1, op0(idx(kOutId, t_c)), op0(idx(src0, t_r)), counts0);
        const slot_spec out_c = op1(idx(kOutId, t_c));
        dft(b, n2, out_c, out_c, counts1); // identical slots: in place (A1)
        break;
    }
    case gt_variant::rotated: {
        const std::uint8_t t_c = b.index_table(crt_map(n1, n2), perm);
        const std::uint64_t u1 = mod_inverse(n2, n1);
        const std::uint64_t u2 = mod_inverse(n1, n2);
        // With IN_PLACE, op 0's SRC and DST are the same slot (buffer 1 through C): in place.
        dft(b, n1, op0(idx(kOutId, t_c)), op0(idx(src0, t_c)), counts0, u1);
        const slot_spec out_c = op1(idx(kOutId, t_c));
        dft(b, n2, out_c, out_c, counts1, u2);
        break;
    }
    }
    return b.take();
}

format::plan good_thomas_ct(std::uint64_t n1, std::uint64_t p, std::uint64_t q, bool inverse,
                            bool in_place)
{
    check_ct("good_thomas_ct", n1, p, q);
    const std::uint64_t n2 = p * q;
    const std::uint32_t n = u32(n1 * n2);
    const std::uint32_t c1 = u32(n1);
    const std::uint32_t c2 = u32(n2);
    const std::uint32_t cp = u32(p);
    const std::uint32_t cq = u32(q);
    builder b(n, inverse, in_place);
    const std::uint8_t s = b.scratch(n);
    const std::uint8_t t_r = b.index_table(ruritanian_map(n1, n2), n);
    const std::uint8_t t_c = b.index_table(crt_map(n1, n2), perm);
    // GT stage 1, as in good_thomas's scratch variant: with IN_PLACE the input is buffer 1.
    const std::uint8_t src0 = in_place ? kOutId : kInId;
    dft(b, n1, aff(s, 0, c2, {1}), idx(src0, t_r, 0, c2, {1}), {c2});
    // CT pass 1: invocation (jb, k1), element ja at S[n2 k1 + q ja + jb], in place. The loop of
    // stride 1 (jb) is dimension 0 (docs/plan.md section 3).
    const slot_spec pass1 = aff(s, 0, cq, {1, c2});
    dft(b, p, pass1, pass1, {cq, c1});
    // Twiddles tw[q ka + jb] = omega_n2^(jb ka), shared by every k1 (stride 0 on that loop).
    std::vector<std::complex<double>> tw_values;
    tw_values.reserve(n2);
    for (std::uint64_t ka = 0; ka < p; ++ka) {
        for (std::uint64_t jb = 0; jb < q; ++jb) {
            tw_values.push_back(omega(n2, ka * jb, inverse));
        }
    }
    const std::uint8_t tw = b.complex_table(tw_values);
    // Invocation (k1, ka): element jb of SRC at S[n2 k1 + q ka + jb], element kb of DST at
    // OUT[C[n2 k1 + ka + p kb]]. The scatter is staged, so its loop order is free.
    const slot_spec out = idx(kOutId, t_c, 0, cp, {c2, 1});
    const slot_spec src = aff(s, 0, 1, {c2, cq});
    const std::vector<std::uint32_t> counts{c1, cp};
    if (is_fixed_radix(cq)) {
        b.dft_tw(cq, kDftTwIn, out, src, counts, aff(tw, 0, 1, {0, cq}));
    } else {
        // One element per invocation (jb, ka, k1), at S[n2 k1 + q ka + jb]: stride 1 first.
        const slot_spec cell = aff(s, 0, 0, {1, cq, c2});
        b.cmul(cell, cell, aff(tw, 0, 0, {1, cq, 0}), {cq, cp, c1});
        dft(b, q, out, src, counts);
    }
    return b.take();
}

tree good_thomas_tree(std::uint64_t n1, std::uint64_t n2, gt_variant variant)
{
    check_flat("good_thomas_tree", n1, n2, variant);
    const bool rotated = variant == gt_variant::rotated;
    const std::uint64_t u1 = rotated ? mod_inverse(n2, n1) : 1;
    const std::uint64_t u2 = rotated ? mod_inverse(n1, n2) : 1;
    return gt_node(variant, {leaf(n1, u1), leaf(n2, u2)});
}

tree good_thomas_ct_tree(std::uint64_t n1, std::uint64_t p, std::uint64_t q)
{
    check_ct("good_thomas_ct_tree", n1, p, q);
    return gt_node(gt_variant::scratch,
                   {leaf(n1, 1), stockham_node({static_cast<unsigned>(p), static_cast<unsigned>(q)},
                                               split_order::dit)});
}

} // namespace fcp::planner
