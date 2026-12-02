// The batched Stockham DIT pass, and the pass sequence of one transform built from it: the C++
// form of dft_pass and _Lowerer.dft in tools/lowerings/lower_rader.py, derived in
// docs/lowerings/rader.md section 6. The M2 lowerings that need a batched transform share it, so
// the batched layout is written once:
//   - Rader (M2 PR P5): its inner transforms, as lower_rader.py's _Lowerer.dft emits them;
//   - Bluestein (P6): its length-M transforms for M > 64, which are these passes with B = 1 (the
//     same slots and twiddle layout as lower_bluestein.py's _InnerDFT). For M <= 64 the model
//     always uses one GENERIC op, a codelet radix included, so P6 calls generic_dft_pass there,
//     not batched_dft, which would pick the codelet;
//   - the composer (P7): a mixed-radix child of a composed tree.
//
// Two emitters stay outside it, because their models' bytes have other layouts:
//   - M1's Stockham plans (stockham.cpp): their twiddle table is laid out T[j*l + b], this one
//     tw[b*r + j] (rader.md section 6.2), so fcp_aa's plans do not change;
//   - Good-Thomas with a Cooley-Tukey factor (P4, lower_goodthomas.py's lower_gt_ct,
//     good-thomas.md section 7): its two passes are vector-major (S[n2*k1 + j2]), its first pass is
//     in place on S, and its last pass scatters through the CRT table, so P4 builds those three
//     or four ops from the builder's op wrappers directly, as the model does.
//
// Batched data is element-major: element j of vector c of a region of B vectors is element
// off + j*B + c of its buffer, so the loop over the vectors has stride 1 on SRC and DST, and the
// emitter puts it in dimension 0.
#pragma once

#include "builder.hpp"

#include <complex>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

namespace fcp::planner {

// B vectors of one length. A real region is element off + i of buffer buf for element index
// i = j*B + c; a virtual one (table set) is element table[i] of buf, read through an INDEXED SRC
// or written through an INDEXED DST (a PERM table, which the op must cover: rule D2), whose
// addresses start at 0 (off must then be 0).
struct region {
    std::uint8_t buf = 0;
    std::uint32_t off = 0;
    std::optional<std::uint8_t> table;
};

inline region real_region(std::uint8_t buf, std::uint32_t off = 0)
{
    region r;
    r.buf = buf;
    r.off = off;
    return r;
}

inline region table_region(std::uint8_t buf, std::uint8_t table)
{
    region r;
    r.buf = buf;
    r.table = table;
    return r;
}

enum class pass_kind : std::uint8_t {
    fixed,   // a codelet radix: 2, 3, 4, 5, 7, 8 or 16
    generic, // a prime from 11 to 61: the GENERIC DFT, which takes no twiddles
    nested,  // a prime above 64: a nested block (a Rader block, M2 PR P5), on pass 1 only
};

struct pass_step {
    pass_kind kind = pass_kind::fixed;
    unsigned r = 0;
    friend bool operator==(const pass_step &, const pass_step &) = default;
};

// The passes of an n-point transform (lower_rader.py's stockham_passes, rader.md section 6.2):
// first the prime factors above 64 as nested passes, largest first; then the primes 11 to 61 as
// generic passes, largest first; then the 7-smooth rest as fixed radices in descending order
// (2-powers in 16s and one 8, 4 or 2, then 7s, 5s and 3s). Pass 1 has no twiddles, which is what
// a nested block and a generic DFT need. 96 -> [16, 3, 2]; 1030 -> [nested 103, 5, 2];
// 858 -> [generic 13, generic 11, 3, 2]; 1 -> []. Throws std::invalid_argument for n == 0.
std::vector<pass_step> dit_passes(std::uint64_t n);

// One pass: radix r, l the product of the radices before it, m of those after, on B vectors.
struct pass_shape {
    unsigned r = 0;
    std::uint32_t l = 1;
    std::uint32_t m = 1;
    std::uint32_t B = 1;
};

// The twiddles of pass (l, r) as the AUX of twiddle_aux reads them: entry b*r + j is
// omega_{l*r}^(j*b) in the given direction, for b < l and j < r.
std::vector<std::complex<double>> pass_twiddles(std::uint32_t l, unsigned r, bool inverse);

// The AUX of a fixed-radix pass with TW_IN: pass_twiddles(l, r) in `table`, read at b*r + j
// (strides (0, r, 0) over the loops (c, b, a), inner 1).
slot_spec twiddle_aux(std::uint8_t table, unsigned r);
// The AUX of a kernel folded into pass 1 (l = 1) with TW_IN, the fused form of rader.md section
// 6.4: K in `table`, read at the input index a + m*j (strides (0, 0, 1), inner m).
slot_spec kernel_aux(std::uint8_t table, std::uint32_t m);

// One pass as one DFT op over the loops (c, b, a), counts (B, l, m) (rader.md section 6.2):
//     y_k = sum_j omega_r^(j*k) x'_j,   x_j = src[(b + l*a + l*m*j)*B + c],
//     y_k goes to dst[(b + l*k + l*r*a)*B + c],
// so SRC has inner l*m*B and strides (1, B, l*B), DST inner l*B and strides (1, B, l*r*B). Either
// may be virtual: the pass reads and writes every index i < l*r*m*B once. With l = m = 1 it is a
// whole transform of length r in one op.
//
// codelet_pass: a fixed radix r, with x'_j = x_j, or x'_j = x_j * aux_j (TW_IN) when `twiddles`
// is set (twiddle_aux or kernel_aux).
void codelet_pass(builder &b, const pass_shape &s, const region &src, const region &dst,
                  const std::optional<slot_spec> &twiddles = std::nullopt);
// generic_dft_pass: the GENERIC DFT of radix 2 <= r <= 64 with AUX `roots` (builder::roots). It
// takes no twiddles; a generic pass with l > 1 is preceded by pass_twiddle_cmul.
void generic_dft_pass(builder &b, const pass_shape &s, const region &src, const region &dst,
                      std::uint8_t roots);
// The twiddles of a generic pass with l > 1, as a CMUL in place on its input x (real):
// x[(b + l*a + l*m*j)*B + c] *= tw[b*r + j], counts (B, l, m, r), with tw = pass_twiddles(l, r).
void pass_twiddle_cmul(builder &b, const pass_shape &s, const region &x, std::uint8_t tw);

// A nested pass handed to pass_hooks::nested: B*m DFTs of the prime q > 64 on pass 1 (l = 1).
// Element j of vector beta is element j*(B*m) + beta of src (the transform's own input, real or
// virtual), and output k of vector beta = c + B*a goes to element (k + q*a)*B + c of dst.buf,
// where the pass formula puts it; that map is a bijection onto [0, n*B) (rader.md section 6.3).
struct nested_pass {
    unsigned q = 0;
    std::uint32_t B = 1;
    std::uint32_t m = 1;
    region src;
    region dst; // a whole intermediate buffer, offset 0
};

// What batched_dft asks its caller for, at the points where lower_rader.py's _Lowerer.dft asks
// itself, so that a lowering that allocates buffers and tables lazily allocates them in the
// model's order (buffer and table ids are part of the bytes). In one pass the order is:
// intermediate (unless the pass is the last), then nested, or twiddles (when l > 1) and roots
// (for a generic radix).
struct pass_hooks {
    // The real region a pass other than the last writes (n*B elements, element-major), given the
    // region it reads.
    std::function<region(const region &cur)> intermediate;
    // A COMPLEX table holding pass_twiddles(l, r) in the plan's direction.
    std::function<std::uint8_t(std::uint32_t l, unsigned r)> twiddles;
    // A COMPLEX table holding the roots of a generic radix r (builder::roots(r)).
    std::function<std::uint8_t(unsigned r)> roots;
    // Emits a nested pass. Unset, a transform that needs one throws unlowerable (scope).
    std::function<void(const nested_pass &)> nested;
};

// B DFTs of length n >= 2 in the plan's direction, from src (real or virtual) to dst (real),
// element-major. n <= 64: one op, the codelet for a fixed radix, else the GENERIC DFT. n > 64: one
// op per pass of dit_passes(n), each pass but the last writing hooks.intermediate(its input), a
// fixed pass with l > 1 taking TW_IN twiddles, a generic one with l > 1 preceded by its twiddle
// CMUL, and a nested pass going to hooks.nested.
//
// kernel: a COMPLEX table of n values multiplied into the input by pass 1 (TW_IN), the fused
// kernel of rader.md section 6.4. It needs n > 64 and a fixed-radix pass 1.
//
// Throws std::invalid_argument for n < 2, B = 0, n*B past 2^32 - 1, a virtual dst or a virtual src
// with an offset, a kernel it cannot fold, a prime n above 64 (a block of its own, not a pass
// sequence), or a hook that a pass needs and `hooks` lacks; and unlowerable (scope) for a nested
// pass after pass 1 (two prime factors above 64, rader.md section 6.3) or with no nested hook.
// It decides all of these from its arguments before it calls a hook or emits an op, so when it
// throws one the builder is as it was. Only a builder cap (unlowerable, from the builder) or an
// exception from a hook can stop it part way; the builder then holds part of a plan, and a caller
// that catches unlowerable drops that builder.
void batched_dft(builder &b, std::uint64_t n, std::uint32_t B, const region &src, const region &dst,
                 const pass_hooks &hooks, std::optional<std::uint8_t> kernel = std::nullopt);

} // namespace fcp::planner
