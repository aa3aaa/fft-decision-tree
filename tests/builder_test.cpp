// The plan builder's M2 additions (planner/builder.hpp): index tables, rotated roots, the
// element-wise ops in canonical form, the deferred SCRATCH layout, and the format v1 caps it
// refuses as it goes. The plans here are hand-built fragments, not transforms of any length, and
// every one that should load is loaded with fcp_load, the judge of canonical form and of the
// layout rules. Even so, every plan length n and every radix here is a non-test length
// (docs/prereg.md section 2), checked with require_non_test at the top of each case.
#include "builder.hpp"
#include "fcp/fcp.h"
#include "fcp/plan.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/errors.hpp"
#include "plan_runner.hpp"
#include "prereg_lengths.hpp"
#include "reference.hpp"

#include <gtest/gtest.h>

#include <array>
#include <complex>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <stdexcept>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::planner;
using fcp::format::kInId;
using fcp::format::kOutId;

// The v1_limit an unlowerable thrown by f names, or nullopt if f throws nothing. Any other
// exception propagates and fails the case.
template <class F> std::optional<v1_limit> limit_of(F &&f)
{
    try {
        f();
    } catch (const unlowerable &e) {
        return e.limit();
    }
    return std::nullopt;
}

std::array<std::uint32_t, 4> strides(std::uint32_t a, std::uint32_t b = 0, std::uint32_t c = 0,
                                     std::uint32_t d = 0)
{
    return {a, b, c, d};
}

fcp_status load_status(const format::plan &p)
{
    return test::loaded_plan(format::serialize(p)).status();
}

void require_non_test(std::initializer_list<std::uint64_t> ns)
{
    for (std::uint64_t n : ns) {
        fcp::prereg::require_non_test(n);
    }
}

TEST(Builder, IndexTableBoundsAndPerm)
{
    require_non_test({4});
    builder b(4, false, false);
    const std::uint8_t plain = b.index_table({3, 1, 4, 1});
    const std::uint8_t bounded = b.index_table({3, 1, 4, 1}, 10);
    const std::uint8_t perm_id = b.index_table({2, 0, 3, 1}, perm);
    const auto &t = b.peek().tables;
    ASSERT_EQ(t.size(), 3u);
    EXPECT_EQ(plain, 0u);
    EXPECT_EQ(bounded, 1u);
    EXPECT_EQ(perm_id, 2u);
    for (const format::table &x : t) {
        EXPECT_EQ(x.kind, format::kTabIndexU32);
        EXPECT_TRUE(x.re.empty() && x.im.empty());
    }
    // fmt_model.py's default bound is max + 1; PERM means bound == len.
    EXPECT_EQ(t[0].flags, 0u);
    EXPECT_EQ(t[0].bound, 5u);
    EXPECT_EQ(t[0].entries, (std::vector<std::uint32_t>{3, 1, 4, 1}));
    EXPECT_EQ(t[1].flags, 0u);
    EXPECT_EQ(t[1].bound, 10u);
    EXPECT_EQ(t[2].flags, format::kTabPerm);
    EXPECT_EQ(t[2].bound, 4u);
    EXPECT_EQ(t[2].entries, (std::vector<std::uint32_t>{2, 0, 3, 1}));

    // T1 needs len >= 1, and a default bound past 2^32 - 1 cannot be written.
    EXPECT_THROW(b.index_table({}), std::invalid_argument);
    EXPECT_THROW(b.index_table({}, 3), std::invalid_argument);
    EXPECT_THROW(b.index_table({}, perm), std::invalid_argument);
    EXPECT_THROW(b.index_table({0xFFFFFFFFu}), std::invalid_argument);
    EXPECT_EQ(b.peek().tables.size(), 3u);

    // The tables load, and the builder leaves T3 and T4 to fcp_load: an entry at its bound, and a
    // PERM table that is not a permutation, build but do not load.
    b.copy(aff(kOutId, 0, 0, {1}), aff(kInId, 0, 0, {1}), {4});
    const format::plan good = b.take();
    EXPECT_EQ(load_status(good), FCP_OK);
    EXPECT_EQ(format::parse(format::serialize(good)), good);

    builder over(4, false, false);
    over.index_table({0, 3}, 3);
    over.copy(aff(kOutId, 0, 0, {1}), aff(kInId, 0, 0, {1}), {4});
    EXPECT_EQ(load_status(over.take()), FCP_E_T3_INDEX_BOUND);

    builder twice(4, false, false);
    twice.index_table({1, 1, 0}, perm);
    twice.copy(aff(kOutId, 0, 0, {1}), aff(kInId, 0, 0, {1}), {4});
    EXPECT_EQ(load_status(twice.take()), FCP_E_T4_PERM);
}

TEST(Builder, RootsTakeARotation)
{
    require_non_test({1, 5});
    for (bool inverse : {false, true}) {
        builder b(1, inverse, false);
        const std::uint8_t plain = b.roots(5);
        const std::uint8_t one = b.roots(5, 1);
        const std::uint8_t two = b.roots(5, 2);
        const std::uint8_t seven = b.roots(5, 7); // 7 = 2 mod 5
        const auto &t = b.peek().tables;
        ASSERT_EQ(t.size(), 4u);
        for (std::uint8_t id : {plain, one, two, seven}) {
            EXPECT_EQ(t[id].kind, format::kTabComplex);
            ASSERT_EQ(t[id].re.size(), 5u);
            ASSERT_EQ(t[id].im.size(), 5u);
        }
        for (std::uint64_t m = 0; m < 5; ++m) {
            const std::complex<double> w1 = omega(5, m, inverse);
            const std::complex<double> w2 = omega(5, 2 * m, inverse);
            EXPECT_EQ(t[plain].re[m], w1.real());
            EXPECT_EQ(t[plain].im[m], w1.imag());
            EXPECT_EQ(t[one].re[m], w1.real());
            EXPECT_EQ(t[one].im[m], w1.imag());
            EXPECT_EQ(t[two].re[m], w2.real());
            EXPECT_EQ(t[two].im[m], w2.imag());
            EXPECT_EQ(t[seven].re[m], w2.real());
            EXPECT_EQ(t[seven].im[m], w2.imag());
        }
    }
}

// ZERO, CMUL and ADDB through their wrappers, each given a loop of count 1 and a nonzero inner on
// one-element slots, and between them a GENERIC DFT of r = 6 over a loop of count 1, whose slots
// have six elements: the ops come out canonical (count-1 loops dropped, counts padded with 1 and
// strides with 0, inner 0 on every one-element slot and kept on the others, NONE slots all zero),
// the plan loads, and it computes what the ops say.
TEST(Builder, ElementwiseOpsAreCanonical)
{
    require_non_test({4, 6});
    builder b(4, false, false);
    const std::uint8_t s = b.scratch(6);
    const std::uint8_t d = b.scratch(6);
    const std::vector<std::complex<double>> t = {{0.5, 0.25}, {-1.0, 2.0}, {0.0, -1.5}, {3.0, 0.0}};
    const std::uint8_t tab = b.complex_table(t);
    const std::uint8_t roots = b.roots(6);

    b.zero(aff(s, 4, 9, {1, 3}), {2, 1});                  // S[4], S[5] = 0
    b.cmul(aff(s, 0, 7, {5, 1}), aff(kInId, 0, 7, {5, 1}), // S[j] = x_j * t_j
           aff(tab, 0, 5, {9, 1}), {1, 4});
    b.generic_dft(6, aff(d, 0, 1, {2}), aff(s, 0, 1, {2}), roots, {1}); // D[0] = the sum of S
    b.addb(aff(kOutId, 0, 1, {7, 1}), aff(s, 0, 1, {7, 1}),             // OUT[j] = S[j] + D[0]
           aff(d, 0, 8, {7, 0}), {1, 4});

    const format::plan p = b.take();
    ASSERT_EQ(p.ops.size(), 4u);
    const format::slot none{};
    const std::array<std::uint32_t, 4> pad_counts{1, 1, 1, 1};

    const format::op &z = p.ops[0];
    EXPECT_EQ(z.opcode, format::kOpZero);
    EXPECT_EQ(z.radix, 1u);
    EXPECT_EQ(z.ndims, 1u);
    EXPECT_EQ(z.counts, (std::array<std::uint32_t, 4>{2, 1, 1, 1}));
    EXPECT_EQ(z.dst.kind, format::kSlotAffine);
    EXPECT_EQ(z.dst.off, 4u);
    EXPECT_EQ(z.dst.inner, 0u);
    EXPECT_EQ(z.dst.strides, strides(1));
    EXPECT_EQ(z.src, none);
    EXPECT_EQ(z.aux, none);

    const format::op &c = p.ops[1];
    EXPECT_EQ(c.opcode, format::kOpCmul);
    EXPECT_EQ(c.radix, 1u);
    EXPECT_EQ(c.ndims, 1u);
    EXPECT_EQ(c.counts, (std::array<std::uint32_t, 4>{4, 1, 1, 1}));
    for (const format::slot *x : {&c.dst, &c.src, &c.aux}) {
        EXPECT_EQ(x->kind, format::kSlotAffine);
        EXPECT_EQ(x->inner, 0u);
        EXPECT_EQ(x->strides, strides(1));
    }
    EXPECT_EQ(c.aux.target, tab);

    const format::op &g = p.ops[2];
    EXPECT_EQ(g.opcode, format::kOpDft);
    EXPECT_EQ(g.radix, 6u);
    EXPECT_EQ(g.op_flags, format::kDftGeneric);
    EXPECT_EQ(g.ndims, 0u);
    EXPECT_EQ(g.counts, pad_counts);
    for (const format::slot *x : {&g.dst, &g.src, &g.aux}) {
        EXPECT_EQ(x->kind, format::kSlotAffine);
        EXPECT_EQ(x->inner, 1u); // six elements keep theirs
        EXPECT_EQ(x->strides, strides(0));
    }
    EXPECT_EQ(g.aux.target, roots);

    const format::op &a = p.ops[3];
    EXPECT_EQ(a.opcode, format::kOpAddb);
    EXPECT_EQ(a.radix, 1u);
    EXPECT_EQ(a.ndims, 1u);
    EXPECT_EQ(a.counts, (std::array<std::uint32_t, 4>{4, 1, 1, 1}));
    for (const format::slot *x : {&a.dst, &a.src, &a.aux}) {
        EXPECT_EQ(x->kind, format::kSlotAffine);
        EXPECT_EQ(x->inner, 0u);
    }
    EXPECT_EQ(a.dst.strides, strides(1));
    EXPECT_EQ(a.src.strides, strides(1));
    EXPECT_EQ(a.aux.target, d);
    EXPECT_EQ(a.aux.strides, strides(0)); // the broadcast: one element for the whole loop

    const std::vector<std::uint8_t> blob = format::serialize(p);
    EXPECT_EQ(format::parse(blob), p);
    test::loaded_plan lp(blob);
    ASSERT_EQ(lp.status(), FCP_OK) << fcp_status_name(lp.status());
    const ref::vec x{{1.0, -2.0, 0.5, 0.75}, {0.25, 1.0, -1.0, 2.0}};
    const ref::vec y = lp.run(x, test::nan_fill(0x51));
    std::complex<double> sum_xt{0.0, 0.0};
    std::vector<std::complex<double>> xt;
    for (std::size_t j = 0; j < 4; ++j) {
        xt.push_back(std::complex<double>(x.re[j], x.im[j]) * t[j]);
        sum_xt += xt.back();
    }
    for (std::size_t j = 0; j < 4; ++j) {
        const std::complex<double> want = xt[j] + sum_xt;
        EXPECT_NEAR(y.re[j], want.real(), 1e-14) << j;
        EXPECT_NEAR(y.im[j], want.imag(), 1e-14) << j;
    }
}

// op() takes only what format section 3's table lists: opcode 5 is no opcode at any radix, and
// the element-wise ops have radix 1 and no flags. The refused ops leave nothing in the plan.
TEST(Builder, RefusesOpsTheFormatDoesNotHave)
{
    require_non_test({2, 64});
    builder b(2, false, false);
    const slot_spec out = aff(kOutId, 0, 1);
    const slot_spec in = aff(kInId, 0, 1);
    for (unsigned r : {1u, 2u, 64u}) {
        EXPECT_THROW(b.op(5, r, 0, {}, aff(kOutId), in), std::invalid_argument) << r;
    }
    for (unsigned r : {0u, 2u, 64u, 65u}) {
        EXPECT_THROW(b.op(format::kOpAddb, r, 0, {}, out, in, aff(kInId)), std::invalid_argument)
            << r;
    }
    EXPECT_THROW(b.op(format::kOpAddb, 1, 1, {}, out, in, aff(kInId)), std::invalid_argument);
    for (std::uint8_t opcode : {format::kOpCmul, format::kOpCopy, format::kOpZero}) {
        EXPECT_THROW(b.op(opcode, 2, 0, {}, out, in), std::invalid_argument) << unsigned{opcode};
    }
    EXPECT_TRUE(b.peek().ops.empty());
}

// Every SCRATCH buffer ends where the next begins, from 0, deferred or not; a deferred buffer
// gets the largest extent reserved for it; take() refuses a layout that is not current; and
// fcp_load's S1 and S2 accept the result.
TEST(Builder, LateScratchLayoutContiguousDisjoint)
{
    require_non_test({6});
    builder b(6, false, false);
    const std::uint8_t fixed_a = b.scratch(5);
    const std::uint8_t d1 = b.deferred_scratch();
    const std::uint8_t d2 = b.deferred_scratch();
    const std::uint8_t fixed_c = b.scratch(3);
    EXPECT_EQ(fixed_a, 2u);
    EXPECT_EQ(d1, 3u);
    EXPECT_EQ(d2, 4u);
    EXPECT_EQ(fixed_c, 5u);
    b.reserve(d1, 4);
    b.reserve(d2, 10);
    b.reserve(d1, 8);
    b.reserve(d1, 2); // smaller than before: no change
    b.copy(aff(d1, 0, 0, {1}), aff(kInId, 0, 0, {1}), {6});
    b.copy(aff(d2, 2, 0, {1}), aff(d1, 0, 0, {1}), {6});
    b.copy(aff(kOutId, 0, 0, {1}), aff(d2, 2, 0, {1}), {6});
    EXPECT_THROW(b.take(), std::logic_error);

    auto expect_layout = [&](const std::vector<std::uint32_t> &lens) {
        const format::plan &p = b.peek();
        ASSERT_EQ(p.buffers.size(), 2 + lens.size());
        std::uint32_t at = 0;
        for (std::size_t i = 0; i < lens.size(); ++i) {
            const format::buffer &buf = p.buffers[2 + i];
            EXPECT_EQ(buf.kind, format::kBufScratch) << i;
            EXPECT_EQ(buf.len, lens[i]) << i;
            EXPECT_EQ(buf.work_off, at) << i; // contiguous, so pairwise disjoint
            at += lens[i];
        }
        EXPECT_EQ(p.work_elems, at);
    };
    b.lay_out_scratch();
    expect_layout({5, 8, 10, 3});

    b.reserve(d2, 11); // the layout is stale again until it is redone
    EXPECT_THROW(b.take(), std::logic_error);
    b.lay_out_scratch();
    expect_layout({5, 8, 11, 3});

    const format::plan p = b.take();
    test::loaded_plan lp(format::serialize(p));
    ASSERT_EQ(lp.status(), FCP_OK) << fcp_status_name(lp.status());
    const ref::vec x{{1, 2, 3, 4, 5, 6}, {-1, -2, -3, -4, -5, -6}};
    const ref::vec y = lp.run(x, test::nan_fill(0x52));
    EXPECT_EQ(y.re, x.re);
    EXPECT_EQ(y.im, x.im);

    // A deferred buffer that was never reserved has no length; reserve() takes deferred
    // buffers only.
    builder bad(6, false, false);
    const std::uint8_t lone = bad.deferred_scratch();
    const std::uint8_t plain = bad.scratch(4);
    EXPECT_THROW(bad.lay_out_scratch(), std::logic_error);
    EXPECT_THROW(bad.reserve(plain, 8), std::invalid_argument);
    EXPECT_THROW(bad.reserve(kInId, 8), std::invalid_argument);
    EXPECT_THROW(bad.reserve(kOutId, 8), std::invalid_argument);
    EXPECT_THROW(bad.reserve(9, 8), std::invalid_argument);
    bad.reserve(lone, 0); // reserving nothing gives it no length either
    EXPECT_THROW(bad.lay_out_scratch(), std::logic_error);

    // Without a deferred buffer the layout is the one scratch() gave, and take() needs none.
    builder fixed(6, false, false);
    fixed.scratch(3);
    fixed.scratch(6);
    const format::plan before = fixed.peek();
    fixed.lay_out_scratch();
    EXPECT_EQ(fixed.peek(), before);
}

// The v1 cap of 4096 ops (docs/format.md section 2.1): a plan of 4096 loads, and the 4097th op
// is refused before it is appended.
TEST(Builder, RefusesMoreThan4096Ops)
{
    require_non_test({1});
    builder b(1, false, false);
    for (int i = 0; i < 4096; ++i) {
        b.copy(aff(kOutId), aff(kInId), {});
    }
    EXPECT_EQ(limit_of([&] { b.copy(aff(kOutId), aff(kInId), {}); }), v1_limit::ops);
    EXPECT_EQ(limit_of([&] { b.zero(aff(kOutId), {}); }), v1_limit::ops);
    EXPECT_EQ(b.peek().ops.size(), 4096u);
    EXPECT_EQ(load_status(b.take()), FCP_OK);
    EXPECT_EQ(builder_limits{}.ops, 4096u);
}

// work_elems <= 2^28 (format section 2.1), for fixed and deferred buffers alike.
TEST(Builder, RefusesAWorkAreaPast2To28)
{
    constexpr std::uint32_t kMax = std::uint32_t{1} << 28;
    EXPECT_EQ(builder_limits{}.work_elems, kMax);
    require_non_test({1});

    builder b(1, false, false);
    b.scratch(kMax - 1);
    b.scratch(1);
    EXPECT_EQ(limit_of([&] { b.scratch(1); }), v1_limit::work_elems);
    EXPECT_EQ(b.peek().buffers.size(), 4u);
    EXPECT_EQ(b.peek().work_elems, kMax);
    b.copy(aff(kOutId), aff(kInId), {});
    EXPECT_EQ(load_status(b.take()), FCP_OK); // loading never touches the work area

    builder d(1, false, false);
    const std::uint8_t big = d.deferred_scratch();
    const std::uint8_t small = d.deferred_scratch();
    d.reserve(big, kMax - 4);
    d.reserve(small, 4);
    EXPECT_EQ(limit_of([&] { d.reserve(small, 5); }), v1_limit::work_elems);
    EXPECT_EQ(limit_of([&] { d.scratch(1); }), v1_limit::work_elems);
    d.lay_out_scratch();
    EXPECT_EQ(d.peek().work_elems, kMax);
    EXPECT_EQ(d.peek().buffers[3].len, 4u);
}

// blob_bytes() is the size serialize() gives, and a builder whose blob cap is that size refuses
// anything that would add a byte. The default cap is FCP_MAX_BLOB_BYTES; reaching 2^31 bytes for
// real would need gigabytes of tables, so the cap is lowered here instead.
TEST(Builder, RefusesABlobPastItsCap)
{
    EXPECT_EQ(builder_limits{}.blob_bytes, FCP_MAX_BLOB_BYTES);
    require_non_test({4});

    builder probe(4, false, false);
    auto same_as_serialize = [&] {
        EXPECT_EQ(probe.blob_bytes(), format::serialize(probe.peek()).size());
    };
    same_as_serialize();
    probe.scratch(4);
    same_as_serialize();
    probe.complex_table({{1.0, 0.0}, {0.0, 1.0}, {-1.0, 0.0}});
    same_as_serialize();
    probe.index_table({0, 2, 1}, perm); // 12 bytes of data, padded to 16
    same_as_serialize();
    probe.copy(aff(kOutId, 0, 0, {1}), aff(kInId, 0, 0, {1}), {4});
    same_as_serialize();
    probe.reserve(probe.deferred_scratch(), 2);
    probe.lay_out_scratch();
    same_as_serialize();

    // 64 header + 2 * 16 buffers + 24 table entry + 2 * 16 data + 128 op = 280 bytes.
    builder_limits small;
    small.blob_bytes = 280;
    builder b(4, false, false, small);
    b.complex_table({{1.0, 0.0}, {2.0, 0.0}});
    b.copy(aff(kOutId, 0, 0, {1}), aff(kInId, 0, 0, {1}), {4});
    EXPECT_EQ(b.blob_bytes(), 280u);
    EXPECT_EQ(limit_of([&] { b.copy(aff(kOutId, 0, 0, {1}), aff(kInId, 0, 0, {1}), {4}); }),
              v1_limit::blob_bytes);
    EXPECT_EQ(limit_of([&] { b.complex_table({{1.0, 0.0}}); }), v1_limit::blob_bytes);
    EXPECT_EQ(limit_of([&] { b.index_table({0}); }), v1_limit::blob_bytes);
    EXPECT_EQ(limit_of([&] { b.scratch(1); }), v1_limit::blob_bytes);
    EXPECT_EQ(limit_of([&] { b.deferred_scratch(); }), v1_limit::blob_bytes);
    EXPECT_EQ(b.blob_bytes(), 280u);
    const format::plan p = b.take();
    EXPECT_EQ(p.ops.size(), 1u);
    EXPECT_EQ(p.tables.size(), 1u);
    EXPECT_EQ(p.buffers.size(), 2u);
    EXPECT_EQ(format::serialize(p).size(), 280u);
}

// 14 SCRATCH buffers, 64 tables and 4 loops of count above 1 are the most v1 has.
TEST(Builder, RefusesMoreBuffersTablesAndLoopsThanV1Has)
{
    require_non_test({1, 3, 36});
    builder b(1, false, false);
    for (int i = 0; i < 13; ++i) {
        b.scratch(1);
    }
    b.deferred_scratch();
    EXPECT_EQ(limit_of([&] { b.scratch(1); }), v1_limit::buffers);
    EXPECT_EQ(limit_of([&] { b.deferred_scratch(); }), v1_limit::buffers);
    EXPECT_EQ(b.peek().buffers.size(), 16u);
    EXPECT_THROW(builder(1, false, false).scratch(0), std::invalid_argument);

    for (int i = 0; i < 64; ++i) {
        b.complex_table({{1.0, 0.0}});
    }
    EXPECT_EQ(limit_of([&] { b.complex_table({{1.0, 0.0}}); }), v1_limit::tables);
    EXPECT_EQ(limit_of([&] { b.index_table({0}); }), v1_limit::tables);
    EXPECT_EQ(limit_of([&] { b.roots(3); }), v1_limit::tables);
    EXPECT_EQ(b.peek().tables.size(), 64u);

    // n = 36 covers the five-loop slot's reach, 1 + 2 + 4 + 8 + 16 = 31.
    builder loops(36, false, false);
    const slot_spec five = aff(kOutId, 0, 0, {1, 2, 4, 8, 16});
    EXPECT_EQ(limit_of([&] { loops.zero(five, {2, 2, 2, 2, 2}); }), v1_limit::dims);
    loops.zero(five, {2, 2, 2, 2, 1}); // a fifth loop of count 1 is dropped
    EXPECT_EQ(loops.peek().ops.size(), 1u);
    EXPECT_EQ(loops.peek().ops[0].ndims, 4u);
    EXPECT_THROW(loops.zero(five, {2, 2, 0, 2, 1}), std::invalid_argument);
}

} // namespace
