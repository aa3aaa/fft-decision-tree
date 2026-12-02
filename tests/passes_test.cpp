// The batched pass emitter (planner/passes.hpp): the pass list, the twiddle layout, the slot
// geometry of one pass against docs/lowerings/rader.md section 6.2's table, the hooks of a
// nested pass, and whole plans built from it, loaded with fcp_load and checked against the
// double-double reference within 8*u*ceil(log2 n). Every length here is a non-test length
// (docs/prereg.md section 2), checked with require_non_test.
#include "builder.hpp"
#include "fcp/fcp.h"
#include "fcp/plan.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/errors.hpp"
#include "passes.hpp"
#include "plan_runner.hpp"
#include "prereg_lengths.hpp"
#include "reference.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <complex>
#include <cstdint>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::planner;
using fcp::format::kInId;
using fcp::format::kOutId;

pass_step fixed(unsigned r)
{
    return {pass_kind::fixed, r};
}
pass_step generic(unsigned r)
{
    return {pass_kind::generic, r};
}
pass_step nested(unsigned r)
{
    return {pass_kind::nested, r};
}

std::array<std::uint32_t, 4> st(std::uint32_t a, std::uint32_t b = 0, std::uint32_t c = 0,
                                std::uint32_t d = 0)
{
    return {a, b, c, d};
}

unsigned ceil_log2(std::uint64_t n)
{
    unsigned L = 0;
    while ((std::uint64_t{1} << L) < n) {
        ++L;
    }
    return L;
}

TEST(Passes, PassListFollowsRaderSectionSix)
{
    for (std::uint64_t n : {1u, 96u, 858u, 1024u, 1030u, 3000u, 12118u}) {
        fcp::prereg::require_non_test(n);
    }
    // rader.md section 6.2's examples, and lower_rader.py's order: nested, generic, fixed.
    EXPECT_EQ(dit_passes(96), (std::vector<pass_step>{fixed(16), fixed(3), fixed(2)}));
    EXPECT_EQ(dit_passes(1030), (std::vector<pass_step>{nested(103), fixed(5), fixed(2)}));
    EXPECT_EQ(dit_passes(858),
              (std::vector<pass_step>{generic(13), generic(11), fixed(3), fixed(2)}));
    EXPECT_EQ(dit_passes(1024), (std::vector<pass_step>{fixed(16), fixed(16), fixed(4)}));
    EXPECT_EQ(dit_passes(3000),
              (std::vector<pass_step>{fixed(8), fixed(5), fixed(5), fixed(5), fixed(3)}));
    EXPECT_EQ(dit_passes(12118), (std::vector<pass_step>{nested(83), nested(73), fixed(2)}));
    EXPECT_TRUE(dit_passes(1).empty());
    EXPECT_THROW(dit_passes(0), std::invalid_argument);
}

TEST(Passes, TwiddlesAreLaidOutBTimesRPlusJ)
{
    fcp::prereg::require_non_test(12);
    for (bool inverse : {false, true}) {
        const std::vector<std::complex<double>> tw = pass_twiddles(3, 4, inverse);
        ASSERT_EQ(tw.size(), 12u);
        for (std::uint64_t b = 0; b < 3; ++b) {
            for (std::uint64_t j = 0; j < 4; ++j) {
                EXPECT_EQ(tw[b * 4 + j], omega(12, j * b, inverse)) << b << " " << j;
            }
        }
    }
}

// rader.md section 6.2's table of one pass, field by field. The plan length, and each pass's
// transform length r*l*m and element count r*l*m*B, are non-test lengths.
TEST(Passes, OnePassHasTheBatchedLayout)
{
    for (std::uint64_t n : {64u, 108u, 216u, 24u, 48u, 66u, 132u}) {
        fcp::prereg::require_non_test(n);
    }
    builder b(64, false, false);
    const std::uint8_t s = b.scratch(256);
    const std::uint8_t t = b.scratch(256);
    const std::uint8_t tw = b.complex_table(pass_twiddles(3, 4, false));

    // Fixed radix 4, l = 3, m = 9, B = 2, with TW_IN twiddles.
    codelet_pass(b, {4, 3, 9, 2}, real_region(s, 7), real_region(t, 11), twiddle_aux(tw, 4));
    {
        const format::op &o = b.peek().ops.back();
        EXPECT_EQ(o.opcode, format::kOpDft);
        EXPECT_EQ(o.radix, 4u);
        EXPECT_EQ(o.op_flags, format::kDftTwIn);
        EXPECT_EQ(o.ndims, 3u);
        EXPECT_EQ(o.counts, (std::array<std::uint32_t, 4>{2, 3, 9, 1}));
        EXPECT_EQ(o.src.kind, format::kSlotAffine);
        EXPECT_EQ(o.src.target, s);
        EXPECT_EQ(o.src.off, 7u);
        EXPECT_EQ(o.src.inner, 54u); // l*m*B
        EXPECT_EQ(o.src.strides, st(1, 2, 6));
        EXPECT_EQ(o.dst.kind, format::kSlotAffine);
        EXPECT_EQ(o.dst.target, t);
        EXPECT_EQ(o.dst.off, 11u);
        EXPECT_EQ(o.dst.inner, 6u); // l*B
        EXPECT_EQ(o.dst.strides, st(1, 2, 24));
        EXPECT_EQ(o.aux.kind, format::kSlotAffine);
        EXPECT_EQ(o.aux.target, tw);
        EXPECT_EQ(o.aux.off, 0u);
        EXPECT_EQ(o.aux.inner, 1u);
        EXPECT_EQ(o.aux.strides, st(0, 4));
    }

    // A virtual pass-1 input: INDEXED through its table, from address 0.
    const std::uint8_t g = b.index_table(std::vector<std::uint32_t>(64, 0), 64);
    codelet_pass(b, {8, 1, 3, 1}, table_region(kInId, g), real_region(t, 0));
    {
        const format::op &o = b.peek().ops.back();
        EXPECT_EQ(o.op_flags, 0u);
        EXPECT_EQ(o.ndims, 1u); // B = 1 and l = 1 are dropped
        EXPECT_EQ(o.counts, (std::array<std::uint32_t, 4>{3, 1, 1, 1}));
        EXPECT_EQ(o.src.kind, format::kSlotIndexed);
        EXPECT_EQ(o.src.target, kInId);
        EXPECT_EQ(o.src.index, g);
        EXPECT_EQ(o.src.off, 0u);
        EXPECT_EQ(o.src.inner, 3u);
        EXPECT_EQ(o.src.strides, st(1));
        EXPECT_EQ(o.dst.inner, 1u);
        EXPECT_EQ(o.dst.strides, st(8));
        EXPECT_EQ(o.aux, format::slot{});
    }
    region offset_table = table_region(kInId, g);
    offset_table.off = 5; // a virtual region has no offset: INDEXED addresses start at 0
    EXPECT_THROW(codelet_pass(b, {8, 1, 3, 1}, offset_table, real_region(t)),
                 std::invalid_argument);
    EXPECT_THROW(codelet_pass(b, {8, 1, 3, 1}, real_region(t), offset_table),
                 std::invalid_argument);

    // A virtual output, as the composer's last passes have: INDEXED DST through a PERM table, with
    // the same strides (3 groups of 8 outputs, 2 vectors).
    std::vector<std::uint32_t> reversed(48);
    for (std::uint32_t i = 0; i < 48; ++i) {
        reversed[i] = 47 - i;
    }
    const std::uint8_t scatter = b.index_table(reversed, perm);
    codelet_pass(b, {8, 1, 3, 2}, real_region(s), table_region(t, scatter));
    {
        const format::op &o = b.peek().ops.back();
        EXPECT_EQ(o.counts, (std::array<std::uint32_t, 4>{2, 3, 1, 1}));
        EXPECT_EQ(o.src.kind, format::kSlotAffine);
        EXPECT_EQ(o.dst.kind, format::kSlotIndexed);
        EXPECT_EQ(o.dst.target, t);
        EXPECT_EQ(o.dst.index, scatter);
        EXPECT_EQ(o.dst.off, 0u);
        EXPECT_EQ(o.dst.inner, 2u);
        EXPECT_EQ(o.dst.strides, st(1, 16));
    }

    // The fused kernel on pass 1: K at a + m*j.
    const std::uint8_t k = b.complex_table(std::vector<std::complex<double>>(24, {1.0, 0.0}));
    codelet_pass(b, {4, 1, 6, 2}, real_region(s), real_region(t), kernel_aux(k, 6));
    {
        const format::op &o = b.peek().ops.back();
        EXPECT_EQ(o.op_flags, format::kDftTwIn);
        EXPECT_EQ(o.counts, (std::array<std::uint32_t, 4>{2, 6, 1, 1}));
        EXPECT_EQ(o.aux.target, k);
        EXPECT_EQ(o.aux.inner, 6u);
        EXPECT_EQ(o.aux.strides, st(0, 1));
    }

    // A generic radix: GENERIC, AUX roots with strides 0.
    const std::uint8_t roots = b.roots(11);
    generic_dft_pass(b, {11, 2, 3, 2}, real_region(s), real_region(t), roots);
    {
        const format::op &o = b.peek().ops.back();
        EXPECT_EQ(o.radix, 11u);
        EXPECT_EQ(o.op_flags, format::kDftGeneric);
        EXPECT_EQ(o.counts, (std::array<std::uint32_t, 4>{2, 2, 3, 1}));
        EXPECT_EQ(o.src.inner, 12u);
        EXPECT_EQ(o.src.strides, st(1, 2, 4));
        EXPECT_EQ(o.dst.inner, 4u);
        EXPECT_EQ(o.dst.strides, st(1, 2, 44));
        EXPECT_EQ(o.aux.target, roots);
        EXPECT_EQ(o.aux.inner, 1u);
        EXPECT_EQ(o.aux.strides, st(0));
    }

    // The twiddle CMUL of a generic pass with l > 1, in place on its input.
    const std::uint8_t tw11 = b.complex_table(pass_twiddles(3, 11, false));
    pass_twiddle_cmul(b, {11, 3, 2, 2}, real_region(s, 4), tw11);
    {
        const format::op &o = b.peek().ops.back();
        EXPECT_EQ(o.opcode, format::kOpCmul);
        EXPECT_EQ(o.ndims, 4u);
        EXPECT_EQ(o.counts, (std::array<std::uint32_t, 4>{2, 3, 2, 11}));
        EXPECT_EQ(o.dst, o.src);
        EXPECT_EQ(o.dst.target, s);
        EXPECT_EQ(o.dst.off, 4u);
        EXPECT_EQ(o.dst.inner, 0u);
        EXPECT_EQ(o.dst.strides, st(1, 2, 6, 12));
        EXPECT_EQ(o.aux.target, tw11);
        EXPECT_EQ(o.aux.strides, st(0, 11, 0, 1));
    }
    EXPECT_THROW(pass_twiddle_cmul(b, {11, 3, 2, 2}, table_region(s, g), tw11),
                 std::invalid_argument);
}

// The hooks a lowering supplies, as a Rader port would: two lazily allocated temps per call
// (deferred SCRATCH, so the layout is set at the end), and tables cached by key.
struct lazy_hooks {
    builder &b;
    std::uint32_t extent;
    std::optional<std::uint8_t> ta, tb;
    std::map<std::pair<std::uint32_t, unsigned>, std::uint8_t> tw;
    std::map<unsigned, std::uint8_t> roots;
    std::vector<std::string> calls;

    pass_hooks get()
    {
        pass_hooks h;
        h.intermediate = [this](const region &cur) {
            calls.push_back("intermediate");
            std::optional<std::uint8_t> &t = (ta && *ta == cur.buf) ? tb : ta;
            if (!t) {
                t = b.deferred_scratch();
            }
            b.reserve(*t, extent);
            return real_region(*t);
        };
        h.twiddles = [this](std::uint32_t l, unsigned r) {
            calls.push_back("twiddles " + std::to_string(l) + " " + std::to_string(r));
            auto it = tw.find({l, r});
            if (it == tw.end()) {
                it = tw.emplace(std::make_pair(l, r),
                                b.complex_table(pass_twiddles(l, r, b.inverse())))
                         .first;
            }
            return it->second;
        };
        h.roots = [this](unsigned r) {
            calls.push_back("roots " + std::to_string(r));
            auto it = roots.find(r);
            if (it == roots.end()) {
                it = roots.emplace(r, b.roots(r)).first;
            }
            return it->second;
        };
        return h;
    }
};

// One plan of length n = len * B: B transforms of length len by batched_dft on the decimated
// input x[j*B + c] (element-major already), then, for B > 1, a radix-B pass with the twiddles
// omega_n^(c*k) on top (decimation in time), so the plan is the DFT of length n.
struct batched_case {
    std::uint32_t len;
    std::uint32_t B;
    bool virtual_src; // pass 1 reads through an identity INDEXED table
    bool kernel;      // pass 1 folds a kernel of powers of i into its input
};

// The kernel: K_j = i^((j*j + j/3) mod 4), exact in double, so x*K is exact in the plan and in
// the reference input alike. The inverse plan takes conj(K), so that it computes
// conj(DFT(x*K)) from conj(x), as the conj trick below needs.
std::complex<double> kernel_value(std::uint64_t j, bool inverse)
{
    static const std::complex<double> pow_i[4] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
    const std::complex<double> v = pow_i[(j * j + j / 3) % 4];
    return inverse ? std::conj(v) : v;
}

format::plan build(const batched_case &c, bool inverse, bool in_place)
{
    const std::uint32_t n = c.len * c.B;
    builder b(n, inverse, in_place);
    const std::uint8_t input = in_place ? kOutId : kInId;
    region src = real_region(input);
    if (c.virtual_src) {
        std::vector<std::uint32_t> identity(n);
        for (std::uint32_t i = 0; i < n; ++i) {
            identity[i] = i;
        }
        src.table = b.index_table(identity);
    }
    std::optional<std::uint8_t> kernel;
    if (c.kernel) {
        std::vector<std::complex<double>> k;
        for (std::uint32_t j = 0; j < c.len; ++j) {
            k.push_back(kernel_value(j, inverse));
        }
        kernel = b.complex_table(k);
    }
    const std::uint8_t v = c.B > 1 ? b.scratch(n) : kOutId;
    lazy_hooks h{b, n, {}, {}, {}, {}, {}};
    batched_dft(b, c.len, c.B, src, real_region(v), h.get(), kernel);
    if (c.B > 1) {
        // X[k + len*k2] = sum_c omega_B^(c*k2) * (omega_n^(c*k) * V[k*B + c]).
        std::vector<std::complex<double>> t;
        for (std::uint64_t k = 0; k < c.len; ++k) {
            for (std::uint64_t cc = 0; cc < c.B; ++cc) {
                t.push_back(omega(n, cc * k, inverse));
            }
        }
        const std::uint8_t tab = b.complex_table(t);
        const slot_spec out = aff(kOutId, 0, c.len, {1});
        if (is_fixed_radix(c.B)) {
            b.dft_tw(c.B, format::kDftTwIn, out, aff(v, 0, 1, {c.B}), {c.len},
                     aff(tab, 0, 1, {c.B}));
        } else {
            const slot_spec cell = aff(v, 0, 0, {1, c.B});
            b.cmul(cell, cell, aff(tab, 0, 0, {1, c.B}), {c.B, c.len});
            b.generic_dft(c.B, out, aff(v, 0, 1, {c.B}), b.roots(c.B), {c.len});
        }
    }
    b.lay_out_scratch();
    return b.take();
}

ref::vec conj(ref::vec x)
{
    for (double &v : x.im) {
        v = -v;
    }
    return x;
}

ref::vec_dd conj(ref::vec_dd y)
{
    for (ref::dd &v : y.im) {
        v = ref::neg(v);
    }
    return y;
}

// Plans made of batched passes: single ops (fixed and generic), fixed and generic passes with
// twiddles (a generic one with l > 1 through its CMUL), B > 1 under a radix-B pass (fixed and
// generic), virtual inputs and the fused kernel, in both directions and placements. Failures are
// collected and reported once.
TEST(Passes, BatchedPlansLoadAndMatchTheReference)
{
    const std::vector<batched_case> cases = {
        {12, 1, false, false},  {16, 1, false, false},  {66, 1, false, false},
        {72, 1, false, false},  {99, 1, false, false},  {121, 1, false, false},
        {143, 1, false, false}, {176, 1, false, false}, {242, 1, false, false},
        {286, 1, false, false}, {363, 1, false, false}, {484, 1, false, false},
        {96, 1, false, true},   {100, 1, false, true},  {72, 1, true, true},
        {99, 1, true, false},   {12, 2, false, false},  {16, 3, false, false},
        {44, 2, true, false},   {66, 2, true, false},   {72, 3, true, true},
        {99, 4, false, false},  {121, 2, false, false}, {16, 11, false, false},
        {12, 11, true, false},  {72, 5, false, true},   {96, 2, false, true},
    };
    std::vector<std::string> failures;
    double worst = 0;
    std::size_t plans = 0;
    for (const batched_case &c : cases) {
        const std::uint32_t n = c.len * c.B;
        fcp::prereg::require_non_test(c.len);
        fcp::prereg::require_non_test(n);
        const double bound = ref::error_bound(ceil_log2(n));
        const std::vector<ref::vec> inputs = ref::accuracy_inputs(n);
        // With a kernel the plan computes DFT_n(z) of z[j*B + cc] = x[j*B + cc] * K_j, exactly.
        std::vector<ref::vec> zs = inputs;
        if (c.kernel) {
            for (ref::vec &z : zs) {
                for (std::size_t i = 0; i < n; ++i) {
                    const std::complex<double> v =
                        std::complex<double>(z.re[i], z.im[i]) * kernel_value(i / c.B, false);
                    z.re[i] = v.real();
                    z.im[i] = v.imag();
                }
            }
        }
        const std::vector<ref::vec_dd> refs = ref::dft_naive_many(zs, -1);
        for (bool inverse : {false, true}) {
            for (bool in_place : {false, true}) {
                const std::string name = "len " + std::to_string(c.len) + " B " +
                                         std::to_string(c.B) + (c.virtual_src ? " virtual" : "") +
                                         (c.kernel ? " kernel" : "") + (inverse ? " inv" : " fwd") +
                                         (in_place ? " in-place" : "");
                format::plan p;
                try {
                    p = build(c, inverse, in_place);
                } catch (const std::exception &e) {
                    failures.push_back(name + ": " + e.what());
                    continue;
                }
                test::loaded_plan lp(format::serialize(p));
                if (lp.status() != FCP_OK) {
                    failures.push_back(name + ": " + fcp_status_name(lp.status()));
                    continue;
                }
                const std::uint32_t flags = fcp_plan_flags(lp.get());
                if (((flags & FCP_PLAN_INVERSE) != 0) != inverse ||
                    ((flags & FCP_PLAN_IN_PLACE) != 0) != in_place) {
                    failures.push_back(name + ": flags " + std::to_string(flags));
                    continue;
                }
                ++plans;
                for (std::size_t i = 0; i < inputs.size(); ++i) {
                    const ref::vec y =
                        lp.run(inverse ? conj(inputs[i]) : inputs[i], test::nan_fill(0x53));
                    const double err = ref::rel_error(y, inverse ? conj(refs[i]) : refs[i]);
                    if (!(err <= bound)) {
                        failures.push_back(name + " input " + std::to_string(i) + ": error " +
                                           std::to_string(err) + " > " + std::to_string(bound));
                    }
                    worst = std::max(worst, err / bound);
                }
            }
        }
    }
    std::string all;
    for (const std::string &f : failures) {
        all += f + "\n";
    }
    EXPECT_TRUE(failures.empty()) << failures.size() << " failures:\n" << all;
    EXPECT_EQ(plans, 4 * cases.size());
    RecordProperty("worst_fraction_of_bound", std::to_string(worst));
}

// The order batched_dft asks for buffers and tables is part of the plan bytes a port must match
// (passes.hpp, pass_hooks): in each pass, intermediate (unless it is the last), then twiddles
// (l > 1), then roots (generic). The expected hook calls, buffers, tables and ops are what
// tools/lowerings/lower_rader.py's _Lowerer.dft gives the same transform: generic passes with and
// without a twiddle CMUL, fixed passes after them, a three-pass fixed transform (ping-pong
// through both temps), and B = 2 with the roots of 11 shared by both passes.
std::string op_signature(const format::op &o)
{
    static const char *const names[] = {"?", "DFT", "CMUL", "COPY", "ZERO", "SUM", "ADDB"};
    std::string s =
        std::string(o.opcode < 7 ? names[o.opcode] : "?") + " r" + std::to_string(o.radix) + " f" +
        std::to_string(o.op_flags) + " d" + std::to_string(o.dst.target) + " s" +
        std::to_string(o.src.target) + " a" +
        (o.aux.kind == format::kSlotNone ? std::string("-") : std::to_string(o.aux.target)) + " c";
    for (std::size_t i = 0; i < 4; ++i) {
        s += (i ? "," : "") + std::to_string(o.counts[i]);
    }
    return s;
}

TEST(Passes, HooksAndTablesComeInTheModelsOrder)
{
    struct order_case {
        std::uint32_t n, B;
        std::vector<std::string> calls;
        std::vector<std::uint32_t> scratch_lens; // SCRATCH buffers 2, 3, ... in id order
        std::vector<std::size_t> table_lens;     // COMPLEX tables 0, 1, ... in id order
        std::vector<std::string> ops;
    };
    const std::vector<order_case> cases = {
        {858,
         1,
         {"intermediate", "roots 13", "intermediate", "twiddles 13 11", "roots 11", "intermediate",
          "twiddles 143 3", "twiddles 429 2"},
         {858, 858},
         {13, 143, 11, 429, 858},
         {"DFT r13 f4 d2 s0 a0 c66,1,1,1", "CMUL r1 f0 d2 s2 a1 c13,6,11,1",
          "DFT r11 f4 d3 s2 a2 c13,6,1,1", "DFT r3 f1 d2 s3 a3 c143,2,1,1",
          "DFT r2 f1 d1 s2 a4 c429,1,1,1"}},
        {1024,
         1,
         {"intermediate", "intermediate", "twiddles 16 16", "twiddles 256 4"},
         {1024, 1024},
         {256, 1024},
         {"DFT r16 f0 d2 s0 a- c64,1,1,1", "DFT r16 f1 d3 s2 a0 c16,4,1,1",
          "DFT r4 f1 d1 s3 a1 c256,1,1,1"}},
        {121,
         2,
         {"intermediate", "roots 11", "twiddles 11 11", "roots 11"},
         {242},
         {11, 121},
         {"DFT r11 f4 d2 s0 a0 c2,11,1,1", "CMUL r1 f0 d2 s2 a1 c2,11,11,1",
          "DFT r11 f4 d1 s2 a0 c2,11,1,1"}},
    };
    for (const order_case &c : cases) {
        fcp::prereg::require_non_test(c.n);
        fcp::prereg::require_non_test(c.n * c.B);
        builder b(c.n * c.B, false, false);
        lazy_hooks h{b, c.n * c.B, {}, {}, {}, {}, {}};
        batched_dft(b, c.n, c.B, real_region(kInId), real_region(kOutId), h.get());
        b.lay_out_scratch();
        const format::plan p = b.take();
        EXPECT_EQ(h.calls, c.calls) << "n " << c.n << " B " << c.B;
        std::vector<std::uint32_t> lens;
        for (std::size_t i = 2; i < p.buffers.size(); ++i) {
            lens.push_back(p.buffers[i].len);
        }
        EXPECT_EQ(lens, c.scratch_lens) << "n " << c.n << " B " << c.B;
        std::vector<std::size_t> tables;
        for (const format::table &t : p.tables) {
            EXPECT_EQ(t.kind, format::kTabComplex);
            tables.push_back(t.re.size());
        }
        EXPECT_EQ(tables, c.table_lens) << "n " << c.n << " B " << c.B;
        std::vector<std::string> ops;
        for (const format::op &o : p.ops) {
            ops.push_back(op_signature(o));
        }
        EXPECT_EQ(ops, c.ops) << "n " << c.n << " B " << c.B;
    }
}

// A prime factor above 64 on pass 1 goes to the nested hook with the block's batch, input and a
// whole intermediate buffer; the passes after it follow with l = q.
TEST(Passes, NestedPassGoesToItsHook)
{
    for (std::uint64_t n : {146u, 438u}) {
        fcp::prereg::require_non_test(n);
    }
    builder b(146, false, false);
    lazy_hooks h{b, 146 * 3, {}, {}, {}, {}, {}};
    pass_hooks hooks = h.get();
    std::vector<nested_pass> got;
    hooks.nested = [&](const nested_pass &np) {
        h.calls.push_back("nested");
        got.push_back(np);
    };
    const std::uint8_t v = b.scratch(146 * 3);
    batched_dft(b, 146, 3, real_region(kInId), real_region(v, 0), hooks);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(got[0].q, 73u);
    EXPECT_EQ(got[0].B, 3u);
    EXPECT_EQ(got[0].m, 2u);
    EXPECT_EQ(got[0].src.buf, kInId);
    EXPECT_EQ(got[0].src.off, 0u);
    EXPECT_FALSE(got[0].src.table.has_value());
    EXPECT_EQ(got[0].dst.off, 0u);
    EXPECT_NE(got[0].dst.buf, v);
    EXPECT_EQ(h.calls, (std::vector<std::string>{"intermediate", "nested", "twiddles 73 2"}));
    ASSERT_EQ(b.peek().ops.size(), 1u); // pass 2: radix 2, l = 73, m = 1, B = 3
    const format::op &o = b.peek().ops[0];
    EXPECT_EQ(o.radix, 2u);
    EXPECT_EQ(o.op_flags, format::kDftTwIn);
    EXPECT_EQ(o.src.target, got[0].dst.buf);
    EXPECT_EQ(o.dst.target, v);
    EXPECT_EQ(o.counts, (std::array<std::uint32_t, 4>{3, 73, 1, 1}));
}

// What batched_dft refuses, it refuses before it calls a hook or emits an op, so the builder is
// as it was: no nested hook; a second prime factor above 64; a prime above 64 on its own; a
// kernel on a generic pass 1 or on a single op; n < 2; B = 0; a hook a later pass needs (the
// twiddles of pass 2, the roots of a generic pass, the intermediate of pass 1).
TEST(Passes, RefusesBeforeAnyHookOrOp)
{
    for (std::uint64_t n : {146u, 12118u, 127u, 66u, 12u, 1u, 1024u, 858u, 11u}) {
        fcp::prereg::require_non_test(n);
    }
    builder c(12118, false, false);
    const std::uint8_t k = c.complex_table(std::vector<std::complex<double>>(66, {1.0, 0.0}));
    lazy_hooks hc{c, 12118, {}, {}, {}, {}, {}};
    const pass_hooks plain = hc.get();
    pass_hooks with_nested = plain;
    with_nested.nested = [&](const nested_pass &) { hc.calls.push_back("nested"); };
    enum class threw { nothing, scope, other_limit, invalid_argument, other };
    // What f throws, and that it left the builder and the hooks untouched.
    auto refusal = [&](const char *what, auto &&f) {
        const format::plan before = c.peek();
        const std::size_t calls = hc.calls.size();
        threw t = threw::nothing;
        try {
            f();
        } catch (const unlowerable &e) {
            t = e.limit() == v1_limit::scope ? threw::scope : threw::other_limit;
        } catch (const std::invalid_argument &) {
            t = threw::invalid_argument;
        } catch (...) {
            t = threw::other;
        }
        EXPECT_TRUE(c.peek() == before) << what << ": the builder changed";
        EXPECT_EQ(hc.calls.size(), calls) << what << ": a hook was called";
        return t;
    };
    const region in = real_region(kInId);
    const region out = real_region(kOutId);
    EXPECT_EQ(refusal("146, no nested hook", [&] { batched_dft(c, 146, 1, in, out, plain); }),
              threw::scope);
    EXPECT_EQ(refusal("12118", [&] { batched_dft(c, 12118, 1, in, out, with_nested); }),
              threw::scope);
    EXPECT_EQ(refusal("127", [&] { batched_dft(c, 127, 1, in, out, with_nested); }),
              threw::invalid_argument);
    EXPECT_EQ(refusal("66, kernel", [&] { batched_dft(c, 66, 1, in, out, plain, k); }),
              threw::invalid_argument);
    EXPECT_EQ(refusal("12, kernel", [&] { batched_dft(c, 12, 1, in, out, plain, k); }),
              threw::invalid_argument);
    EXPECT_EQ(refusal("1", [&] { batched_dft(c, 1, 1, in, out, plain); }), threw::invalid_argument);
    EXPECT_EQ(refusal("1024, B = 0", [&] { batched_dft(c, 1024, 0, in, out, plain); }),
              threw::invalid_argument);
    pass_hooks no_twiddles = plain;
    no_twiddles.twiddles = nullptr;
    EXPECT_EQ(refusal("1024, no twiddles", [&] { batched_dft(c, 1024, 1, in, out, no_twiddles); }),
              threw::invalid_argument);
    pass_hooks no_roots = plain;
    no_roots.roots = nullptr;
    EXPECT_EQ(refusal("858, no roots", [&] { batched_dft(c, 858, 1, in, out, no_roots); }),
              threw::invalid_argument);
    EXPECT_EQ(refusal("11, no roots", [&] { batched_dft(c, 11, 1, in, out, no_roots); }),
              threw::invalid_argument);
    pass_hooks no_intermediate = plain;
    no_intermediate.intermediate = nullptr;
    EXPECT_EQ(refusal("1024, no intermediate",
                      [&] { batched_dft(c, 1024, 1, in, out, no_intermediate); }),
              threw::invalid_argument);
    EXPECT_TRUE(hc.calls.empty());
    EXPECT_EQ(c.peek().ops.size(), 0u);
}

} // namespace
