// fcp_context's gate, plans, statistics and driver (bench/context.hpp). Nothing here times
// anything: the driver runs on a fake clock and a fake battery, and transforms run once, untimed,
// on train lengths only. The gate's test walks the whole table and reports counts; every other case
// uses lengths that prereg::require_non_test accepts.
#include "context.hpp"

#include "fcp/planner.hpp"
#include "plan_runner.hpp"
#include "prereg_lengths.hpp"
#include "rng.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace fcp::bench::context {
namespace {

using format::kInId;
using format::kOutId;

bool smooth7(std::uint64_t n)
{
    for (std::uint64_t p : {2u, 3u, 5u, 7u}) {
        while (n > 1 && n % p == 0) {
            n /= p;
        }
    }
    return n == 1;
}

// The parents in scope, read from results/prereg/lengths.tsv and not from the code under test.
std::vector<std::uint64_t> smooth_train(std::uint64_t max_n = std::uint64_t{1} << 20)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t n : prereg::lengths_in(1, max_n, prereg::split::train)) {
        if (smooth7(n)) {
            out.push_back(n);
        }
    }
    return out;
}

format::plan plan_of(std::uint64_t n)
{
    prereg::require_non_test(n);
    return planner::plan(n, false, false);
}

const length_table &builtin()
{
    return length_table::builtin();
}

// ---- The gate ----------------------------------------------------------------------------------

TEST(ContextGate, RefusesTestStressUnlisted)
{
    ASSERT_TRUE(builtin().ok());
    std::map<refusal, int> reasons;
    int accepted = 0, mismatches = 0;
    for (std::uint64_t n = 1; n <= std::uint64_t{1} << 20; ++n) {
        refusal want = refusal::parent_unlisted;
        switch (prereg::split_of(n)) {
        case prereg::split::train:
            want = smooth7(n) ? refusal::none : refusal::parent_not_smooth;
            break;
        case prereg::split::test_a:
        case prereg::split::test_b:
            want = refusal::parent_test;
            break;
        case prereg::split::stress:
            want = refusal::parent_stress;
            break;
        case prereg::split::unlisted:
            break;
        }
        const refusal got = refuse_parent(builtin(), n);
        ++reasons[got];
        accepted += got == refusal::none ? 1 : 0;
        mismatches += got == want ? 0 : 1;
    }
    EXPECT_EQ(mismatches, 0);
    EXPECT_EQ(accepted, 69);
    EXPECT_EQ(reasons[refusal::parent_test], 238);
    EXPECT_EQ(reasons[refusal::parent_stress], 8);
    EXPECT_EQ(default_parents(builtin()), smooth_train());

    EXPECT_EQ(refuse_parent(builtin(), 8), refusal::parent_test);
    EXPECT_EQ(refuse_parent(builtin(), 9), refusal::parent_test);
    EXPECT_EQ(refuse_parent(builtin(), 509), refusal::parent_stress);
    EXPECT_EQ(refuse_parent(builtin(), 7), refusal::parent_unlisted);
    EXPECT_EQ(refuse_parent(builtin(), 0), refusal::parent_unlisted);
    EXPECT_EQ(refuse_parent(builtin(), 1024), refusal::none);

    // A table that does not parse refuses everything.
    const length_table bad =
        length_table::parse("n\tclass\tsplit\toctave\n1024\tpow2\ttrian\t10\n");
    ASSERT_FALSE(bad.ok());
    EXPECT_EQ(refuse_parent(bad, 1024), refusal::table);
    EXPECT_EQ(refuse_parent(bad, 7), refusal::table);
    EXPECT_TRUE(default_parents(bad).empty());
}

TEST(ContextGate, RefusesGenericAndMultiOp)
{
    prereg::require_non_test(42);
    const std::vector<unsigned> radices{7, 3, 2};
    const format::plan p = planner::stockham(42, radices, {});
    ASSERT_EQ(p.ops.size(), 3u);
    auto node = [](const format::plan &q, std::size_t op) {
        return refuse_node(builtin(), q, node_ref{op, 1});
    };
    for (std::size_t k = 0; k < p.ops.size(); ++k) {
        EXPECT_EQ(node(p, k), refusal::none) << k;
    }
    for (const node_ref r : {node_ref{0, 2}, node_ref{0, 3}, node_ref{1, 2}, node_ref{0, 0}}) {
        EXPECT_EQ(refuse_node(builtin(), p, r), refusal::multi_op) << r.first_op << " " << r.n_ops;
    }
    EXPECT_EQ(node(p, 3), refusal::bad_index);

    // GENERIC, as the planner makes it and as a flag on any radix of the format.
    planner::stockham_options generic;
    generic.generic_pass = true;
    const format::plan g = planner::stockham(42, radices, generic);
    ASSERT_EQ(g.ops.size(), 3u);
    EXPECT_EQ(node(g, 0), refusal::generic);
    int refused = 0;
    for (int r = 2; r <= 64; ++r) {
        format::plan q = p;
        q.ops[0].op_flags = format::kDftGeneric;
        q.ops[0].radix = static_cast<std::uint8_t>(r);
        refused += node(q, 0) == refusal::generic ? 1 : 0;
    }
    EXPECT_EQ(refused, 63);

    // One edit each of the middle pass, which has twiddles.
    auto edited = [&](auto edit) {
        format::plan q = p;
        edit(q, q.ops[1]);
        return node(q, 1);
    };
    using P = format::plan;
    using O = format::op;
    EXPECT_EQ(edited([](P &, O &o) { o.opcode = format::kOpCmul; }), refusal::opcode);
    EXPECT_EQ(edited([](P &, O &o) { o.op_flags = format::kDftTwOut; }), refusal::tw_out);
    EXPECT_EQ(edited([](P &, O &o) { o.radix = 6; }), refusal::radix);
    EXPECT_EQ(edited([](P &, O &o) { o.src.kind = format::kSlotIndexed; }), refusal::indexed);
    EXPECT_EQ(edited([](P &, O &o) { o.dst.kind = format::kSlotIndexed; }), refusal::indexed);
    EXPECT_EQ(edited([](P &, O &o) { o.aux.kind = format::kSlotIndexed; }), refusal::indexed);
    EXPECT_EQ(edited([](P &q, O &) { q.tables[0].kind = format::kTabIndexU32; }), refusal::indexed);
    EXPECT_EQ(edited([](P &, O &o) { o.src.target = o.dst.target; }), refusal::same_buffer);
    EXPECT_EQ(edited([](P &, O &o) { o.src.off = 1; }), refusal::partial);
    EXPECT_EQ(edited([](P &, O &o) { o.dst.off = 1; }), refusal::partial);
    EXPECT_EQ(edited([](P &, O &o) { o.counts[1] = 1; }), refusal::partial);
    EXPECT_EQ(edited([](P &, O &o) { o.ndims = 4; }), refusal::dims);
    // An AUX that is no slice of its table: no table, twiddles without the flag or the flag
    // without twiddles, and an offset past the end.
    EXPECT_EQ(edited([](P &, O &o) { o.aux.target = 9; }), refusal::indexed);
    EXPECT_EQ(edited([](P &, O &o) { o.op_flags = 0; }), refusal::indexed);
    EXPECT_EQ(edited([](P &, O &o) { o.aux = format::slot{}; }), refusal::indexed);
    EXPECT_EQ(edited([](P &q, O &o) { o.aux.off = q.tables[0].len(); }), refusal::indexed);

    // The parent comes first: no node is reached through a refused one (the header's n is edited;
    // nothing plans these lengths).
    const std::vector<std::pair<std::uint32_t, refusal>> parents{{8, refusal::parent_test},
                                                                 {9, refusal::parent_test},
                                                                 {509, refusal::parent_stress},
                                                                 {7, refusal::parent_unlisted}};
    for (const auto &[n, why] : parents) {
        format::plan q = p;
        q.n = n;
        EXPECT_EQ(node(q, 0), why) << n;
        EXPECT_EQ(refuse_node(builtin(), q, node_ref{0, 2}), why) << n;
    }
    // One op is the whole transform, at no in-parent stride.
    const format::plan p16 = plan_of(16);
    ASSERT_EQ(p16.ops.size(), 1u);
    EXPECT_EQ(node(p16, 0), refusal::whole_plan);

    // The plans refuse what the gate refuses.
    EXPECT_THROW(in_parent_plan(g, 0), std::logic_error);
    EXPECT_THROW(in_parent_plan(p16, 0), std::logic_error);
    EXPECT_THROW(unit_plan(p), std::logic_error);
    // And a blob carries its parent's n, a train length, or is not made.
    EXPECT_THROW(make_blob(builtin(), p, 16), std::logic_error);
    format::plan q = p;
    q.n = 9;
    EXPECT_THROW(make_blob(builtin(), q, 9), std::logic_error);
    EXPECT_EQ(*make_blob(builtin(), p, 42), format::serialize(p));

    std::set<std::string> names;
    for (int r = 0; r <= static_cast<int>(refusal::dims); ++r) {
        names.insert(name(static_cast<refusal>(r)));
    }
    EXPECT_EQ(names.size(), static_cast<std::size_t>(refusal::dims) + 1);
}

TEST(ContextGate, OnlyOneCodeletRadixIsATestLength)
{
    std::vector<unsigned> listed;
    for (unsigned r : kCodeletRadices) {
        if (prereg::is_test_length(r)) {
            listed.push_back(r);
        }
    }
    EXPECT_EQ(listed, std::vector<unsigned>{8});
    const std::set<unsigned> all(kCodeletRadices.begin(), kCodeletRadices.end());
    EXPECT_EQ(all, (std::set<unsigned>{2, 3, 4, 5, 7, 8, 16}));
}

TEST(ContextGate, Radix8UnitNeedsTheFlag)
{
    int radix8 = 0, off = 0, off_with_flag = 0, blobs = 0, timed_with_flag = 0;
    for (std::uint64_t n : smooth_train()) {
        const format::plan p = plan_of(n);
        if (std::none_of(p.ops.begin(), p.ops.end(),
                         [](const format::op &o) { return o.radix == 8; })) {
            continue;
        }
        for (const pass_spec &s : passes_of(builtin(), p, false, true)) {
            if (s.ctx.radix != 8) {
                continue;
            }
            ++radix8;
            off += s.status == pass_status::radix8_unit_off ? 1 : 0;
            blobs += s.ctx_blob || s.unit_blob ? 1 : 0;
        }
        for (const pass_spec &s : passes_of(builtin(), p, true, false)) {
            off_with_flag += s.status == pass_status::radix8_unit_off ? 1 : 0;
            timed_with_flag += s.ctx.radix == 8 && s.status == pass_status::timed ? 1 : 0;
        }
    }
    EXPECT_EQ(radix8, 10);
    EXPECT_EQ(off, 10);
    EXPECT_EQ(blobs, 0);
    EXPECT_EQ(off_with_flag, 0);
    EXPECT_EQ(timed_with_flag, 10);
}

// ---- The two one-op plans ----------------------------------------------------------------------

// The element addresses an op reads and writes, invocation by invocation as the executor makes
// them (dimension 0 innermost), radix addresses each.
struct accesses {
    std::vector<std::uint64_t> src, dst, aux;
};

accesses accesses_of(const format::op &o)
{
    accesses a;
    const auto &c = o.counts;
    for (std::uint64_t i3 = 0; i3 < c[3]; ++i3) {
        for (std::uint64_t i2 = 0; i2 < c[2]; ++i2) {
            for (std::uint64_t i1 = 0; i1 < c[1]; ++i1) {
                for (std::uint64_t i0 = 0; i0 < c[0]; ++i0) {
                    auto at = [&](const format::slot &s, std::uint64_t j) {
                        return s.off + i0 * s.strides[0] + i1 * s.strides[1] + i2 * s.strides[2] +
                               i3 * s.strides[3] + j * s.inner;
                    };
                    for (std::uint64_t j = 0; j < o.radix; ++j) {
                        a.src.push_back(at(o.src, j));
                        a.dst.push_back(at(o.dst, j));
                        if (o.aux.kind != format::kSlotNone) {
                            a.aux.push_back(at(o.aux, j));
                        }
                    }
                }
            }
        }
    }
    return a;
}

ref::vec random_input(std::uint64_t n)
{
    ref::SplitMix64 rng(0x434F4E54455854ULL ^ n);
    ref::vec x{std::vector<double>(n), std::vector<double>(n)};
    for (std::uint64_t i = 0; i < n; ++i) {
        x.re[i] = static_cast<double>(rng.below(1u << 20)) / 1048576.0 - 0.5;
        x.im[i] = static_cast<double>(rng.below(1u << 20)) / 1048576.0 - 0.5;
    }
    return x;
}

TEST(ContextInstance, OnePassPlansLoad)
{
    int plans = 0, loaded = 0, shaped = 0, blobs = 0, blob_mismatches = 0;
    for (std::uint64_t n : smooth_train()) {
        const format::plan p = plan_of(n);
        if (p.ops.size() < 2) {
            continue;
        }
        const bool blobs_too = n <= 65536; // passes_of's blobs are the same bytes
        const std::vector<pass_spec> specs = passes_of(builtin(), p, true, blobs_too);
        ASSERT_EQ(specs.size(), p.ops.size()) << n;
        for (std::size_t k = 0; k < p.ops.size(); ++k) {
            const format::plan ctx = in_parent_plan(p, k);
            const format::plan unit = unit_plan(ctx);
            for (const format::plan *q : {&ctx, &unit}) {
                const std::vector<std::uint8_t> blob = format::serialize(*q);
                const test::loaded_plan l(blob);
                ++plans;
                if (l.status() != FCP_OK) {
                    ADD_FAILURE() << n << " pass " << k + 1 << ": " << fcp_status_name(l.status());
                    continue;
                }
                ++loaded;
                shaped += q->ops.size() == 1 && fcp_plan_n(l.get()) == n &&
                                  fcp_plan_work_elems(l.get()) == 0 && fcp_plan_flags(l.get()) == 0
                              ? 1
                              : 0;
                const blob_ptr &b = q == &ctx ? specs[k].ctx_blob : specs[k].unit_blob;
                if (b) {
                    ++blobs;
                    blob_mismatches += *b == blob ? 0 : 1;
                }
            }
        }
    }
    EXPECT_EQ(plans, 2 * 345);
    EXPECT_EQ(loaded, 2 * 345);
    EXPECT_EQ(shaped, 2 * 345);
    EXPECT_GT(blobs, 0);
    EXPECT_EQ(blob_mismatches, 0);
}

TEST(ContextInstance, CtxIsTheParentsOp)
{
    int passes = 0, with_table = 0;
    for (std::uint64_t n : smooth_train()) {
        const format::plan p = plan_of(n);
        if (p.ops.size() < 2) {
            continue;
        }
        for (std::size_t k = 0; k < p.ops.size(); ++k) {
            const format::op &o = p.ops[k];
            const format::plan ctx = in_parent_plan(p, k);
            ASSERT_EQ(ctx.ops.size(), 1u) << n << " pass " << k + 1;
            ++passes;
            const format::op &c = ctx.ops[0];
            EXPECT_EQ(ctx.n, n);
            EXPECT_EQ(ctx.flags, 0u);
            EXPECT_EQ(ctx.work_elems, 0u);
            EXPECT_EQ(c.src.target, kInId);
            EXPECT_EQ(c.dst.target, kOutId);
            // Everything else in the record is the parent's.
            format::op want = o;
            want.src.target = c.src.target;
            want.dst.target = c.dst.target;
            want.aux.target = c.aux.target;
            want.aux.off = c.aux.off;
            EXPECT_EQ(c, want) << n << " pass " << k + 1;
            if (o.aux.kind == format::kSlotNone) {
                EXPECT_TRUE(ctx.tables.empty()) << n << " pass " << k + 1;
                continue;
            }
            // One table, the parent's entries from the first that the op reads to the last.
            ASSERT_EQ(ctx.tables.size(), 1u) << n << " pass " << k + 1;
            ++with_table;
            EXPECT_EQ(c.aux.target, 0);
            EXPECT_EQ(c.aux.off, 0u);
            std::uint64_t len = 1 + std::uint64_t{o.radix - 1u} * o.aux.inner;
            for (std::size_t d = 0; d < o.ndims; ++d) {
                len += std::uint64_t{o.counts[d] - 1} * o.aux.strides[d];
            }
            const format::table &pt = p.tables[o.aux.target];
            const format::table &ct = ctx.tables[0];
            ASSERT_EQ(ct.len(), len) << n << " pass " << k + 1;
            ASSERT_LE(o.aux.off + len, pt.len()) << n << " pass " << k + 1;
            EXPECT_EQ(ct.kind, format::kTabComplex);
            const auto at = static_cast<std::ptrdiff_t>(o.aux.off);
            EXPECT_TRUE(std::equal(ct.re.begin(), ct.re.end(), pt.re.begin() + at)) << n;
            EXPECT_TRUE(std::equal(ct.im.begin(), ct.im.end(), pt.im.begin() + at)) << n;
            if (n <= 4320) {
                const accesses a = accesses_of(c);
                EXPECT_EQ(*std::min_element(a.aux.begin(), a.aux.end()), 0u) << n;
                EXPECT_EQ(*std::max_element(a.aux.begin(), a.aux.end()), len - 1) << n;
            }
        }
    }
    EXPECT_EQ(passes, 345);
    EXPECT_EQ(with_table, 345 - 68); // the first pass has no twiddles
}

TEST(ContextInstance, ChainOfPassesIsTheParent)
{
    int parents = 0, equal = 0;
    for (std::uint64_t n : smooth_train(4096)) {
        const format::plan p = plan_of(n);
        if (p.ops.size() < 2) {
            continue;
        }
        const ref::vec x = random_input(n);
        ref::vec y = x;
        for (std::size_t k = 0; k < p.ops.size(); ++k) {
            const format::plan ctx = in_parent_plan(p, k);
            ASSERT_EQ(ctx.ops.size(), 1u) << n << " pass " << k + 1;
            const test::loaded_plan l(format::serialize(ctx));
            ASSERT_EQ(l.status(), FCP_OK) << n << " pass " << k + 1;
            y = l.run(y, test::nan_fill(1));
        }
        const test::loaded_plan whole(format::serialize(p));
        ASSERT_EQ(whole.status(), FCP_OK) << n;
        const ref::vec want = whole.run(x, test::nan_fill(2));
        ++parents;
        equal += y.re == want.re && y.im == want.im ? 1 : 0;
    }
    EXPECT_EQ(parents, static_cast<int>(smooth_train(4096).size()) - 1); // 16 has one pass
    EXPECT_EQ(equal, parents);
}

// Runs the two plans of one pass, unit on the same values moved to where it reads them, and
// compares value by value where they are written, and the twiddle reads in order.
struct butterflies {
    bool ran = false, outputs = false, twiddles = false;
};

butterflies compare_butterflies(const format::plan &ctx, const format::plan &unit)
{
    butterflies r;
    const test::loaded_plan lc(format::serialize(ctx));
    const test::loaded_plan lu(format::serialize(unit));
    if (lc.status() != FCP_OK || lu.status() != FCP_OK || ctx.ops.size() != 1 ||
        unit.ops.size() != 1) {
        return r;
    }
    const accesses ac = accesses_of(ctx.ops[0]);
    const accesses au = accesses_of(unit.ops[0]);
    const std::size_t n = ctx.n;
    const std::set<std::uint64_t> read(au.src.begin(), au.src.end());
    const std::set<std::uint64_t> written(au.dst.begin(), au.dst.end());
    if (ac.src.size() != n || au.src.size() != n || read.size() != n || written.size() != n ||
        *read.rbegin() != n - 1 || *written.rbegin() != n - 1) {
        return r;
    }
    const ref::vec x = random_input(n);
    ref::vec xu = x;
    for (std::size_t i = 0; i < n; ++i) {
        xu.re[au.src[i]] = x.re[ac.src[i]];
        xu.im[au.src[i]] = x.im[ac.src[i]];
    }
    const ref::vec y = lc.run(x, test::nan_fill(1));
    const ref::vec yu = lu.run(xu, test::nan_fill(2));
    r.ran = true;
    r.outputs = true;
    for (std::size_t i = 0; i < n; ++i) {
        r.outputs =
            r.outputs && yu.re[au.dst[i]] == y.re[ac.dst[i]] && yu.im[au.dst[i]] == y.im[ac.dst[i]];
    }
    r.twiddles = ac.aux == au.aux;
    return r;
}

TEST(ContextInstance, UnitDoesTheSameButterflies)
{
    int passes = 0, ran = 0, outputs = 0, twiddles = 0, tables = 0;
    int controls = 0, control_outputs = 0, control_twiddles = 0;
    for (std::uint64_t n : smooth_train(4096)) {
        const format::plan p = plan_of(n);
        for (std::size_t k = 0; p.ops.size() >= 2 && k < p.ops.size(); ++k) {
            const format::plan ctx = in_parent_plan(p, k);
            const format::plan unit = unit_plan(ctx);
            ASSERT_EQ(ctx.ops.size(), 1u) << n << " pass " << k + 1;
            ASSERT_EQ(unit.ops.size(), 1u) << n << " pass " << k + 1;
            ++passes;
            const butterflies r = compare_butterflies(ctx, unit);
            ran += r.ran ? 1 : 0;
            outputs += r.outputs ? 1 : 0;
            twiddles += r.twiddles ? 1 : 0;
            tables += ctx.tables == unit.tables ? 1 : 0;
            // The control: two AUX strides of unit swapped, when that still loads.
            format::plan bad = unit;
            std::array<std::uint32_t, format::kMaxDims> &s = bad.ops[0].aux.strides;
            std::swap(s[0], s[bad.ops[0].ndims > 0 ? bad.ops[0].ndims - 1 : 0]);
            if (s == unit.ops[0].aux.strides) {
                continue;
            }
            const butterflies b = compare_butterflies(ctx, bad);
            if (b.ran) {
                ++controls;
                control_outputs += b.outputs ? 1 : 0;
                control_twiddles += b.twiddles ? 1 : 0;
            }
        }
    }
    EXPECT_EQ(passes, 121); // 82 of them with N <= 1024
    EXPECT_EQ(ran, passes);
    EXPECT_EQ(outputs, passes);
    EXPECT_EQ(twiddles, passes);
    EXPECT_EQ(tables, passes);
    EXPECT_GT(controls, 0);
    EXPECT_EQ(control_outputs, 0);
    EXPECT_EQ(control_twiddles, 0);

    // Beyond 4096 the addresses alone, for one parent.
    const format::plan p = plan_of(4320);
    for (std::size_t k = 0; k < p.ops.size(); ++k) {
        const format::plan ctx = in_parent_plan(p, k);
        const format::plan unit = unit_plan(ctx);
        ASSERT_EQ(ctx.ops.size(), 1u);
        ASSERT_EQ(unit.ops.size(), 1u);
        EXPECT_EQ(accesses_of(ctx.ops[0]).aux, accesses_of(unit.ops[0]).aux) << k;
    }
}

TEST(ContextInstance, UnitStridesAreUnit)
{
    const std::vector<std::array<std::uint32_t, 3>> blocks{
        {2, 16, 2},   {64, 16, 64},  {65, 16, 13},   {128, 16, 64}, {625, 16, 25},
        {343, 3, 49}, {343, 2, 343}, {2187, 3, 243}, {256, 4, 256}, {16807, 4, 49}};
    for (const auto &[v, r, want] : blocks) {
        EXPECT_EQ(block_of(v, r), want) << v << " " << r;
    }
    int passes = 0, unit_batch = 0, dense = 0, largest = 0, vector_unit = 0, canonical = 0;
    for (std::uint64_t n : smooth_train()) {
        const format::plan p = plan_of(n);
        if (p.ops.size() < 2) {
            continue;
        }
        const std::vector<pass_spec> specs = passes_of(builtin(), p, true, false);
        ASSERT_EQ(specs.size(), p.ops.size()) << n;
        for (const pass_spec &s : specs) {
            ++passes;
            const format::op &u = s.unit;
            const std::uint32_t v = s.ctx.counts[0];
            const std::uint32_t r = s.ctx.radix;
            const std::uint32_t b = s.block;
            ASSERT_GT(b, 0u) << n << " pass " << s.pass;
            // Both batch strides 1 (a loop of one block has none), the radix elements a block
            // apart, and the blocks one after another.
            unit_batch += (b == 1 || (u.counts[0] == b && u.src.strides[0] == 1)) &&
                                  u.src.inner == b && u.src.off == 0 &&
                                  u.src.strides == u.dst.strides && u.src.inner == u.dst.inner &&
                                  u.src.off == u.dst.off
                              ? 1
                              : 0;
            std::uint64_t next = std::uint64_t{r} * b;
            bool tight = true;
            std::uint64_t product = r;
            for (std::size_t d = 0; d < u.ndims; ++d) {
                if (d > 0 || b == 1) {
                    tight = tight && u.src.strides[d] == next;
                    next *= u.counts[d];
                }
                product *= u.counts[d];
            }
            dense += tight && product == n ? 1 : 0;
            bool is_largest = v % b == 0 && (r * b <= kMaxRun || b == 1);
            for (std::uint32_t d = b + 1; d <= v && std::uint64_t{r} * d <= kMaxRun; ++d) {
                is_largest = is_largest && v % d != 0;
            }
            largest += is_largest ? 1 : 0;
            vector_unit += vector_loop(u) ? 1 : 0;
            bool canon = true;
            for (std::size_t d = 0; d < format::kMaxDims; ++d) {
                canon = canon && (d < u.ndims ? u.counts[d] > 1
                                              : u.counts[d] == 1 && u.src.strides[d] == 0 &&
                                                    u.dst.strides[d] == 0 && u.aux.strides[d] == 0);
            }
            canonical += canon ? 1 : 0;
        }
    }
    EXPECT_EQ(passes, 345);
    EXPECT_EQ(unit_batch, 345);
    EXPECT_EQ(dense, 345);
    EXPECT_EQ(largest, 345);
    EXPECT_EQ(vector_unit, 345);
    EXPECT_EQ(canonical, 345);
}

TEST(ContextInstance, DefaultSetHasTheStatedPasses)
{
    pass_counts counts;
    std::map<std::string, int> position, timed_position, identical_position, twins;
    std::map<unsigned, int> radix;
    int max_timed = 0, probes = 0, batches = 0, general_first = 0, vector_rest = 0;
    int cut = 0, odd = 0;
    std::uint32_t min_cut_block = 0xffffffffu;
    std::size_t rank = 0;
    for (std::uint64_t n : default_parents(builtin())) {
        const std::vector<pass_spec> specs = passes_of(builtin(), plan_of(n), false, false);
        counts.add(specs);
        int timed = 0;
        for (const pass_spec &s : specs) {
            EXPECT_EQ(s.n, n);
            if (s.status == pass_status::refused) {
                EXPECT_EQ(n, 16u);
                EXPECT_EQ(s.why, refusal::whole_plan);
                continue;
            }
            EXPECT_EQ(s.why, refusal::none);
            const std::string where = s.pass == 1          ? "first"
                                      : s.pass == s.passes ? "last"
                                                           : "middle";
            ++position[where];
            ++radix[s.ctx.radix];
            if (s.status == pass_status::identical) {
                ++identical_position[where];
                EXPECT_EQ(s.ctx, s.unit);
            }
            if (s.status != pass_status::timed) {
                continue;
            }
            ++timed;
            ++timed_position[where];
            general_first += s.pass == 1 && !s.vector_ctx ? 1 : 0;
            vector_rest += s.pass > 1 && s.vector_ctx ? 1 : 0;
            if (s.block < s.ctx.counts[0]) {
                ++cut;
                odd += s.block % 2;
                min_cut_block = std::min(min_cut_block, s.block);
            }
        }
        const int twin = twin_pass(specs, rank);
        if (timed == 0) {
            EXPECT_EQ(twin, 0) << n;
            continue;
        }
        ++rank;
        ASSERT_GE(twin, 1) << n;
        ASSERT_LE(twin, static_cast<int>(specs.size())) << n;
        EXPECT_EQ(specs[static_cast<std::size_t>(twin - 1)].status, pass_status::timed) << n;
        ++twins[twin == 1 ? "first" : twin == static_cast<int>(specs.size()) ? "last" : "middle"];
        max_timed = std::max(max_timed, timed);
        probes += 2 * timed;
        batches += 31 * (1 + 2 * timed + 1);
    }
    EXPECT_EQ(counts.parents, 69);
    EXPECT_EQ(counts.parents_timed, 68);
    EXPECT_EQ(counts.passes, 346); // with the refused one of n = 16
    EXPECT_EQ(counts.refused, 1);
    EXPECT_EQ(counts.identical, 27);
    EXPECT_EQ(counts.radix8_off, 10);
    EXPECT_EQ(counts.timed, 308);
    using by_position = std::map<std::string, int>;
    EXPECT_EQ(position, (by_position{{"first", 68}, {"middle", 209}, {"last", 68}}));
    EXPECT_EQ(identical_position, (by_position{{"last", 27}}));
    EXPECT_EQ(timed_position, (by_position{{"first", 61}, {"middle", 207}, {"last", 40}}));
    EXPECT_EQ(twins, (by_position{{"first", 22}, {"middle", 41}, {"last", 5}}));
    EXPECT_EQ(radix, (std::map<unsigned, int>{
                         {2, 17}, {3, 125}, {4, 17}, {5, 49}, {7, 72}, {8, 10}, {16, 55}}));
    EXPECT_EQ(max_timed, 11);
    EXPECT_EQ(probes, 616);
    EXPECT_EQ(batches, 23312);
    EXPECT_EQ(general_first, 61);
    EXPECT_EQ(vector_rest, 247);
    EXPECT_EQ(cut, 167);
    EXPECT_EQ(min_cut_block, 42u);
    EXPECT_EQ(odd, 46);
}

// ---- The output --------------------------------------------------------------------------------

// A pass with this status, its strides as a parent would have them.
pass_row make_row(std::uint64_t n, int pass, int passes, unsigned radix, bool tw, bool vector_ctx,
                  pass_status status = pass_status::timed)
{
    pass_row r;
    r.spec.n = n;
    r.spec.pass = pass;
    r.spec.passes = passes;
    r.spec.status = status;
    r.spec.ctx.opcode = format::kOpDft;
    r.spec.ctx.radix = static_cast<std::uint8_t>(radix);
    r.spec.ctx.op_flags = tw ? format::kDftTwIn : 0;
    r.spec.ctx.ndims = 2;
    r.spec.ctx.counts = {16, 18, 1, 1};
    r.spec.ctx.src = {format::kSlotAffine, kInId, 0, 0, 288, {1, 16, 0, 0}};
    r.spec.ctx.dst = {format::kSlotAffine, kOutId, 0, 0, 16, {1, 112, 0, 0}};
    if (tw) {
        r.spec.ctx.aux = {format::kSlotAffine, 0, 0, 0, 16, {1, 0, 0, 0}};
    }
    r.spec.block = status == pass_status::refused ? 0 : 16;
    r.spec.vector_ctx = vector_ctx;
    return r;
}

void measure(pass_row &r, double t_ctx, double t_unit, double ins_ctx, double ins_unit)
{
    r.m_ctx = 32;
    r.m_unit = 64;
    r.T_ctx = t_ctx;
    r.T_unit = t_unit;
    r.c = std::log(t_ctx) - std::log(t_unit);
    r.cyc_ctx = 12.5;
    r.cyc_unit = 10.25;
    r.ins_ctx = ins_ctx;
    r.ins_unit = ins_unit;
}

// Eight rows: a first pass, two middle passes, a last pass, a middle pass with its unit cell
// missing, and one of each untimed kind. The second middle pass has c = 0.008464, between the mean
// |a| and the largest |a| of the two twins, and the largest |a| is of a negative a: only the
// largest |a| as the threshold leaves that pass inside the null.
std::vector<pass_row> sample_rows()
{
    std::vector<pass_row> v;
    v.push_back(make_row(2016, 1, 5, 16, false, false));
    measure(v.back(), 300, 200, 90, 45);
    v.push_back(make_row(2016, 2, 5, 7, true, true));
    measure(v.back(), 220, 200, 96, 100);
    v.back().T_twin = 217.8; // a = ln 0.99
    v.back().null_a = std::log(0.99);
    v.push_back(make_row(65536, 4, 4, 16, true, true));
    measure(v.back(), 180, 200, 99, 100);
    v.push_back(make_row(65536, 3, 4, 16, true, true));
    measure(v.back(), 201.7, 200, 100, 100); // inside the null
    v.back().T_twin = 202.7;
    v.back().null_a = std::log(202.7 / 201.7);
    v.push_back(make_row(1024, 2, 3, 16, true, true)); // the unit cell is missing
    v.back().m_ctx = 32;
    v.back().m_unit = 64;
    v.back().T_ctx = 250;
    v.back().cyc_ctx = 12.5;
    v.back().ins_ctx = 96;
    v.back().missing = true;
    v.push_back(make_row(1024, 3, 3, 4, true, true, pass_status::identical));
    v.push_back(make_row(72, 1, 3, 8, false, false, pass_status::radix8_unit_off));
    v.push_back(make_row(16, 1, 1, 16, false, false, pass_status::refused));
    v.back().spec.why = refusal::whole_plan;
    v.back().spec.ctx.ndims = 0;
    v.back().spec.ctx.counts = {1, 1, 1, 1};
    v.back().spec.ctx.src = {format::kSlotAffine, kInId, 0, 0, 1, {}};
    v.back().spec.ctx.dst = {format::kSlotAffine, kOutId, 0, 0, 1, {}};
    return v;
}

TEST(ContextOutput, PassRowsAndSummary)
{
    EXPECT_EQ(pass_row::static_header(),
              "n\tband\tpass\tpasses\tradix\ttw\tstatus\treason\tcounts\tsrc_inner\tsrc_s0\t"
              "dst_inner\tdst_s0\taux_inner\taux_s0\tpath_ctx\tblock");
    EXPECT_EQ(pass_row::header(),
              pass_row::static_header() +
                  "\tm_ctx\tm_unit\tT_ctx_ns\tT_unit_ns\tratio\tc\tcyc_ctx\tcyc_unit\tins_ctx\t"
                  "ins_unit\ttwin_T_ns\tnull_a\tmissing");
    const std::vector<pass_row> rows = sample_rows();
    const std::vector<std::string> want{
        "2016\t1\t1\t5\t16\tnone\ttimed\tnone\t16,18\t288\t1\t16\t1\tNA\tNA\tgeneral\t16"
        "\t32\t64\t300.000\t200.000\t1.50000\t0.405465\t12.500\t10.250\t90.000\t45.000\tNA\tNA\t0",
        "2016\t1\t2\t5\t7\tin\ttimed\tnone\t16,18\t288\t1\t16\t1\t16\t1\tvector\t16"
        "\t32\t64\t220.000\t200.000\t1.10000\t0.095310\t12.500\t10.250\t96.000\t100.000\t217.800"
        "\t-0.010050\t0",
        "65536\t3\t4\t4\t16\tin\ttimed\tnone\t16,18\t288\t1\t16\t1\t16\t1\tvector\t16"
        "\t32\t64\t180.000\t200.000\t0.90000\t-0.105361\t12.500\t10.250\t99.000\t100."
        "000\tNA\tNA\t0",
        "65536\t3\t3\t4\t16\tin\ttimed\tnone\t16,18\t288\t1\t16\t1\t16\t1\tvector\t16"
        "\t32\t64\t201.700\t200.000\t1.00850\t0.008464\t12.500\t10.250\t100.000\t100.000\t202.700"
        "\t0.004946\t0",
        "1024\t1\t2\t3\t16\tin\ttimed\tnone\t16,18\t288\t1\t16\t1\t16\t1\tvector\t16"
        "\t32\t64\t250.000\tNA\tNA\tNA\t12.500\tNA\t96.000\tNA\tNA\tNA\t1",
        "1024\t1\t3\t3\t4\tin\tidentical\tnone\t16,18\t288\t1\t16\t1\t16\t1\tvector\t16"
        "\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA",
        "72\t0\t1\t3\t8\tnone\tradix8_unit_off\tnone\t16,18\t288\t1\t16\t1\tNA\tNA\tgeneral\t16"
        "\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA",
        "16\t0\t1\t1\t16\tnone\trefused\twhole_plan\t1\t1\t0\t1\t0\tNA\tNA\tNA\tNA"
        "\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA\tNA"};
    ASSERT_EQ(rows.size(), want.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        EXPECT_EQ(rows[i].format(), want[i]) << i;
        EXPECT_EQ(rows[i].static_format(), want[i].substr(0, rows[i].static_format().size())) << i;
    }

    EXPECT_EQ(group_row::header(),
              "group\tkey\tpasses\tpresent\tratio_median\tratio_geomean\t"
              "ratio_min\tratio_max\tins_ratio_median\tabove_null\tbelow_null");
    // By hand. path same: ratios 1.1, 0.9 and 1.0085, median 1.0085, geometric mean
    // (1.1 * 0.9 * 1.0085)^(1/3) = 0.999471; instructions 0.96, 0.99 and 1. The null's largest |a|
    // is -ln 0.99 = 0.010050, so 1.1 is above it, 0.9 below it and 1.0085 inside. A first pass
    // counts in path changed only, and in no band.
    const std::string none = "\t0\t0\tNA\tNA\tNA\tNA\tNA\t0\t0";
    const std::string first = "\t1\t1\t1.50000\t1.50000\t1.50000\t1.50000\t2.00000\t1\t0";
    const std::string seven = "\t1\t1\t1.10000\t1.10000\t1.10000\t1.10000\t0.96000\t1\t0";
    std::vector<std::string> groups{
        "path\tsame\t4\t3\t1.00850\t0.99947\t0.90000\t1.10000\t0.99000\t1\t1",
        "path\tchanged" + first,
        "band\t0" + none,
        "band\t1\t2\t1\t1.10000\t1.10000\t1.10000\t1.10000\t0.96000\t1\t0",
        "band\t2" + none,
        "band\t3\t2\t2\t0.95425\t0.95271\t0.90000\t1.00850\t0.99500\t0\t1",
        "position\tfirst" + first,
        "position\tmiddle\t3\t2\t1.05425\t1.05326\t1.00850\t1.10000\t0.98000\t1\t0",
        "position\tlast\t1\t1\t0.90000\t0.90000\t0.90000\t0.90000\t0.99000\t0\t1"};
    for (const char *k : {"2", "3", "4", "5", "7", "8", "16"}) {
        const std::string key = std::string("kernel\t") + k;
        const bool r16 = std::string(k) == "16";
        groups.push_back(key + "/none" + (r16 ? first : none));
        groups.push_back(key + "/in" +
                         (r16 ? "\t3\t2\t0.95425\t0.95271\t0.90000\t1.00850\t0.99500\t0\t1"
                          : std::string(k) == "7" ? seven
                                                  : none));
    }
    const std::vector<group_row> got = summarise(rows);
    ASSERT_EQ(got.size(), groups.size());
    for (std::size_t i = 0; i < got.size(); ++i) {
        EXPECT_EQ(got[i].format(), groups[i]) << i;
    }

    const null_stat nul = summarise_null(rows);
    EXPECT_EQ(nul.count, 2);
    EXPECT_NEAR(nul.max_abs, -std::log(0.99), 1e-15);
    std::vector<std::string> lines = groups;
    lines.push_back("# null: 2 twins, mean a -0.002552, mean |a| 0.007498, max |a| 0.010050");
    lines.push_back("# still flagged after their re-runs: 5 of 752 logical batches (information)");
    lines.push_back("# incomplete 0");
    lines.push_back("# exploratory, no pass or fail");
    EXPECT_EQ(summary_lines(rows, 5, 752), lines);

    // Without a null no pass is above or below it; without a row every group is empty.
    std::vector<pass_row> no_null = rows;
    for (pass_row &r : no_null) {
        r.null_a = kNaN;
    }
    const std::vector<group_row> g2 = summarise(no_null);
    ASSERT_EQ(g2.size(), groups.size());
    EXPECT_EQ(g2[0].format(),
              "path\tsame\t4\t3\t1.00850\t0.99947\t0.90000\t1.10000\t0.99000\tNA\tNA");
    EXPECT_EQ(summarise_null(no_null).line(), "null: no twin was timed");
    EXPECT_EQ(summarise({}).size(), groups.size());

    // C6: incomplete above a quarter of the timed passes, not at it.
    std::vector<pass_row> many(8, rows[1]);
    many.push_back(rows[5]); // an untimed pass counts on neither side
    many[0].missing = many[1].missing = true;
    EXPECT_FALSE(incomplete(many));
    many[2].missing = true;
    EXPECT_TRUE(incomplete(many));
    EXPECT_FALSE(incomplete({}));
}

ledger_row batch_row(int round, int round_try, const std::string &id, std::uint64_t m,
                     std::uint64_t cycles_per_call, bool accepted = true, int batch_try = 0)
{
    ledger_row r;
    r.n = 2016;
    r.round = round;
    r.round_try = round_try;
    r.id = id;
    r.batch_try = batch_try;
    r.b.m = m;
    r.b.cycles = cycles_per_call * m;
    r.b.instructions = 3 * cycles_per_call * m;
    r.b.flags = accepted ? 0u : static_cast<unsigned>(kFlagFrequency);
    r.accepted = accepted;
    return r;
}

TEST(ContextOutput, CostsUseKeptBatchesOnly)
{
    EXPECT_EQ(id_of(3, "ctx"), "p3.ctx");
    EXPECT_EQ(id_of(11, "twin"), "p11.twin");
    // Round 0 is re-run for a round flag, so its first try does not count; round 1's first batch is
    // flagged and re-run; p1.ctx is not p11.ctx.
    ledger_row marker = batch_row(0, 0, "round", 1, 0, false);
    const std::vector<ledger_row> rows{
        batch_row(0, 0, "p1.ctx", 4, 900000),        marker,
        batch_row(0, 1, "p1.ctx", 4, 2000),          batch_row(0, 1, "p11.ctx", 4, 777000),
        batch_row(1, 0, "p1.ctx", 4, 800000, false), batch_row(1, 0, "p1.ctx", 4, 2200, true, 1),
        batch_row(2, 0, "p1.ctx", 4, 2600),          batch_row(2, 0, "sentinel", 64, 5)};
    const per_butterfly c = butterfly_costs(rows, "p1.ctx", 100);
    EXPECT_DOUBLE_EQ(c.cycles, 22);
    EXPECT_DOUBLE_EQ(c.instructions, 66);
    EXPECT_TRUE(std::isnan(butterfly_costs(rows, "p2.ctx", 100).cycles));
    EXPECT_TRUE(std::isnan(butterfly_costs({}, "p1.ctx", 100).instructions));

    // The row of a pass: T from the cells, and nothing but a cell's own values when one is missing.
    pass_spec s = make_row(2016, 1, 5, 16, false, false).spec;
    length_result res;
    res.n = 2016;
    res.cells = {{"p1.ctx", 4, {}, false, 600},
                 {"p1.unit", 8, {}, false, 400},
                 {"p1.twin", 4, {}, false, 606},
                 {"p11.ctx", 16, {}, false, 1}};
    const pass_row r = measured_row(s, res, rows);
    EXPECT_EQ(r.m_ctx, 4u);
    EXPECT_EQ(r.m_unit, 8u);
    EXPECT_DOUBLE_EQ(r.T_ctx, 600);
    EXPECT_DOUBLE_EQ(r.T_unit, 400);
    EXPECT_NEAR(r.c, std::log(1.5), 1e-15);
    EXPECT_NEAR(r.null_a, std::log(1.01), 1e-15);
    EXPECT_DOUBLE_EQ(r.T_twin, 606);
    EXPECT_FALSE(r.missing);
    EXPECT_NEAR(r.cyc_ctx, 2200.0 / (2016 / 16), 1e-12); // 126 butterflies of radix 16
    res.cells[1] = {"p1.unit", 8, {}, true, 0};
    const pass_row m = measured_row(s, res, rows);
    EXPECT_TRUE(m.missing);
    EXPECT_DOUBLE_EQ(m.T_ctx, 600);
    EXPECT_TRUE(std::isnan(m.T_unit));
    EXPECT_TRUE(std::isnan(m.c));
    EXPECT_NEAR(m.null_a, std::log(1.01), 1e-15); // the twin's own pair is there
}

TEST(ContextOutput, ConfigHoldsNoPrivateField)
{
    options o;
    o.run = 3;
    o.out = "results/dev/m2-context-3";
    o.release_native = true;
    pass_counts counts;
    counts.parents = 69;
    counts.parents_timed = 68;
    counts.passes = 346;
    counts.timed = 308;
    counts.identical = 27;
    counts.radix8_off = 10;
    counts.refused = 1;
    const std::vector<check> checks{{"bench_lock", true, "/Users/someone/.lock held"},
                                    {"battery_idle", true, "InstantAmperage 0 mA"}};
    host_facts host{
        "Mac16,12", "Apple M4", "26.5", "25F71", "Release", true, "2027-01-01T00:00:00Z"};
    const aa::key_values head = config_head(o, counts, checks, host, "/Users/someone");
    run_data d;
    d.order = {2016, 1024};
    d.sp.ref = {4.4147e9, 1744.25, 64};
    const aa::key_values tail = config_tail(d, "2027-01-01T01:00:00Z", 2700.5, 0);

    const std::string pinned =
        "tool test exploratory pass_fail mode run frequency_tol sentinel_tol max_csw "
        "max_host_load rounds max_reruns batch_pause_s batch_pause_kind batch_pause_place "
        "probe_pause_s probe_pause_place probe_min_ns round_pause_s load_window_s "
        "ref_batches ref_warm_s ref_frequency_guard sentinel_n flag6_extra_trigger void_b "
        "seed bands max_load15 lengths lengths_sha256 battery_gate battery_during deviation "
        "parents parents_timed max_run radix8_unit twin_rule passes passes_timed "
        "passes_identical passes_radix8_off preflight.bench_lock preflight.battery_idle "
        "hw_model cpu_brand macos_version macos_build build_type native started_utc "
        "parent_order sentinel_m sentinel_ns reference_frequency_hz ended_utc wall_s exit";
    std::string keys;
    std::map<std::string, std::string> values;
    for (const aa::key_values *kv : {&head, &tail}) {
        for (const auto &[k, v] : *kv) {
            keys += (keys.empty() ? "" : " ") + k;
            EXPECT_TRUE(values.emplace(k, v).second) << "repeated key " << k;
            EXPECT_EQ(v.find("/Users/someone"), std::string::npos) << k;
        }
    }
    EXPECT_EQ(keys, pinned);
    const std::map<std::string, std::string> some{{"tool", "fcp_context"},
                                                  {"test", "context matters, docs/plan.md M2 row; "
                                                           "docs/context-test.md"},
                                                  {"exploratory", "yes"},
                                                  {"pass_fail", "none"},
                                                  {"mode", "full"},
                                                  {"run", "3"},
                                                  {"rounds", "31"},
                                                  {"seed", "0x4643504354585433"},
                                                  {"lengths", "68"},
                                                  {"deviation", "5"},
                                                  {"parents", "69"},
                                                  {"parents_timed", "68"},
                                                  {"max_run", "1024"},
                                                  {"radix8_unit", "0"},
                                                  {"passes", "346"},
                                                  {"passes_timed", "308"},
                                                  {"passes_identical", "27"},
                                                  {"passes_radix8_off", "10"},
                                                  {"preflight.bench_lock", "ok ~/.lock held"},
                                                  {"native", "1"},
                                                  {"parent_order", "2016,1024"},
                                                  {"sentinel_m", "64"},
                                                  {"sentinel_ns", "1744.250"},
                                                  {"exit", "0"}};
    for (const auto &[k, v] : some) {
        EXPECT_EQ(values[k], v) << k;
    }
}

// ---- The driver, on a fake machine -------------------------------------------------------------

std::uint64_t ticks_for(double secs)
{
    return static_cast<std::uint64_t>(std::llround(secs * 1e9 / ticks_to_ns(1)));
}

struct machine;

// What the machine takes a blob for, from its bytes alone and not from the driver's labels.
struct fake_ctx {
    machine *m = nullptr;
    std::string who;              // "sentinel", "2016:ctx3", "2016:unit3", "2016:twin3" or "?"
    std::uint64_t call_ticks = 0; // per call
    std::uint64_t call_cycles = 0, call_instructions = 0;
};

// A clock in the Mac's timebase that moves with the spins and the calls, the other cores at 0.1
// core, and an idle battery. Every event goes into one log.
struct machine {
    std::vector<std::string> log;
    std::uint64_t t0 = ticks_for(1000.0);
    std::uint64_t t = t0;
    double thread_ns = 0;
    double f_sentinel = 4.415e9;
    bool sentinel_csw = false;             // every sentinel batch with a context switch
    int sentinel_calls = 0, csw_from = -1; // or four of them, from this one on (counted from 0)
    std::set<std::string> low;             // who runs at 4.1 GHz (flag 2) in every batch
    bool files_exist = false, qos_ok = true, create_fails = false, config_fails = false;
    std::string resolved;
    std::vector<check> checks{{"ac_power", true, "AC"},
                              {"bench_lock", true, "/Users/someone/.fcp-bench.lock held"},
                              {"no_fuzz_processes", true, "none"}};
    std::vector<std::unique_ptr<fake_ctx>> ctxs;
    std::map<const void *, int> made; // factories per blob; alive keeps every address taken
    std::vector<blob_ptr> alive;
    std::map<std::uint64_t, format::plan> plans;
    aa::key_values config;
    std::vector<std::string> said;
    // The values the hooks gave, for the rows that must hold them: the n-th thermal read gives
    // 20 + n and the n-th thread count 3 + n, both from 0, and a battery read takes 0.5 ms.
    int thermal_reads = 0, thread_reads = 0;
    std::vector<double> power_us, batch_end_us;
    struct sizes {
        std::size_t ledger = 0, passes = 0, power = 0, summary = 0;
        bool operator==(const sizes &) const = default;
    };
    std::vector<sizes> flushed; // how many rows each flush could write

    double us() const // since the session's origin, which drive() puts at t0
    {
        return ticks_to_ns(t - t0) / 1e3;
    }
    void advance(std::uint64_t ticks)
    {
        t += ticks;
        thread_ns += ticks_to_ns(ticks);
    }
    int events(const std::string &e) const
    {
        return static_cast<int>(std::count(log.begin(), log.end(), e));
    }
    // What the session wrote to config.tsv under this key: "" for none, "twice" for a repeat.
    std::string config_value(const std::string &key) const
    {
        std::string out;
        int found = 0;
        for (const auto &[k, v] : config) {
            if (k == key) {
                out = v;
                ++found;
            }
        }
        return found > 1 ? "twice" : out;
    }
    // Lines of stdout with this text in them.
    int said_with(const std::string &text) const
    {
        return static_cast<int>(std::count_if(said.begin(), said.end(), [&](const std::string &l) {
            return l.find(text) != std::string::npos;
        }));
    }
};

const format::plan &parent_of(machine &m, std::uint64_t n)
{
    auto it = m.plans.find(n);
    if (it == m.plans.end()) {
        it = m.plans.emplace(n, plan_of(n)).first;
    }
    return it->second;
}

// The entries an op reads of its table, first to last (empty without twiddles).
std::pair<std::vector<double>, std::vector<double>> slice(const format::plan &p,
                                                          const format::op &o)
{
    if (o.aux.kind == format::kSlotNone || o.aux.target >= p.tables.size()) {
        return {};
    }
    std::size_t len = 1 + std::size_t{o.radix - 1u} * o.aux.inner;
    for (std::size_t d = 0; d < format::kMaxDims; ++d) {
        len += std::size_t{o.counts[d] - 1} * o.aux.strides[d];
    }
    const format::table &t = p.tables[o.aux.target];
    if (o.aux.off + len > t.len()) {
        return {};
    }
    const auto b = static_cast<std::ptrdiff_t>(o.aux.off);
    const auto e = b + static_cast<std::ptrdiff_t>(len);
    return {{t.re.begin() + b, t.re.begin() + e}, {t.im.begin() + b, t.im.begin() + e}};
}

// The unit side takes 3 us plus 100 ns per pass number, the ctx side twice that.
fake_ctx identify(machine &m, const blob_ptr &blob)
{
    fake_ctx f;
    f.m = &m;
    f.who = "?";
    const format::plan p = format::parse(*blob);
    const format::plan &parent = parent_of(m, p.n);
    if (p == parent) {
        f.who = "sentinel";
        f.call_ticks = ticks_for(1744e-9);
        f.call_cycles = 7700;
        f.call_instructions = 30000;
        return f;
    }
    if (p.ops.size() != 1) {
        return f;
    }
    const format::op &o = p.ops[0];
    for (std::size_t k = 0; k < parent.ops.size(); ++k) {
        const format::op &q = parent.ops[k];
        if (o.radix != q.radix || slice(p, o) != slice(parent, q) ||
            (o.aux.kind == format::kSlotNone) != (q.aux.kind == format::kSlotNone)) {
            continue;
        }
        format::op same = q;
        same.src.target = o.src.target;
        same.dst.target = o.dst.target;
        same.aux.target = o.aux.target;
        same.aux.off = o.aux.off;
        const bool ctx = o == same;
        if (!ctx && (o.src.strides[0] != 1 || o.dst.strides[0] != 1)) {
            continue;
        }
        const std::string side = !ctx ? "unit" : m.made[blob.get()] == 0 ? "ctx" : "twin";
        f.who = std::to_string(p.n) + ":" + side + std::to_string(k + 1);
        const std::uint64_t butterflies = p.n / o.radix;
        f.call_ticks = (ctx ? 2 : 1) * ticks_for(3e-6 + 1e-7 * static_cast<double>(k + 1));
        f.call_cycles = butterflies * (ctx ? 30 : 20);
        f.call_instructions = butterflies * (ctx ? 90 : 100);
        return f;
    }
    return f;
}

void fake_run(void *ctx)
{
    auto *c = static_cast<fake_ctx *>(ctx);
    c->m->log.push_back("run " + c->who);
    c->m->advance(c->call_ticks);
}

factory fake_factory(machine &m, const blob_ptr &blob)
{
    if (!blob || blob->empty()) {
        ADD_FAILURE() << "a factory for an empty blob";
        return [](ref::SplitMix64 &) { return instance{[](void *) {}, nullptr, [] {}, {}}; };
    }
    const fake_ctx f = identify(m, blob);
    ++m.made[blob.get()];
    m.alive.push_back(blob);
    return [&m, f](ref::SplitMix64 &rng) {
        rng.below(32); // two offsets, as plan_factory draws one per buffer
        rng.below(32);
        m.log.push_back("make " + f.who);
        m.ctxs.push_back(std::make_unique<fake_ctx>(f));
        instance inst;
        inst.run = fake_run;
        inst.ctx = m.ctxs.back().get();
        inst.layout = f.who; // the ledger row then says what was really timed
        inst.release = [&m, f] { m.log.push_back("release " + f.who); };
        return inst;
    };
}

bench_env fake_env(machine &m)
{
    bench_env e;
    e.time = [&m](const instance &inst, std::uint64_t mm) {
        const auto *c = static_cast<const fake_ctx *>(inst.ctx);
        m.log.push_back("time " + c->who + " " + std::to_string(mm));
        batch b;
        b.m = mm;
        b.ticks = c->call_ticks * mm;
        b.frequency_hz = c->who == "sentinel"       ? m.f_sentinel
                         : m.low.count(c->who) != 0 ? 3.9e9 // 11.7% under: flag 2 at 10%
                                                    : 4.415e9;
        b.cycles = b.pcycles = c->call_cycles * mm;
        b.instructions = c->call_instructions * mm;
        if (c->who == "sentinel") {
            const int k = m.sentinel_calls++;
            b.csw = m.sentinel_csw || (m.csw_from >= 0 && k >= m.csw_from && k < m.csw_from + 4);
        }
        m.advance(b.ticks);
        m.batch_end_us.push_back(m.us());
        return b;
    };
    e.spin = [&m](double secs) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "spin %g", secs);
        m.log.push_back(buf);
        m.advance(ticks_for(secs));
    };
    e.now = [&m] { return m.t; };
    e.cpu = [&m] {
        const double elapsed_ns = ticks_to_ns(m.t - m.t0);
        cpu_ticks c;
        c.ncpu = 10;
        c.total = static_cast<std::uint64_t>(10 * elapsed_ns / 1e7);
        c.busy = static_cast<std::uint64_t>((m.thread_ns + 0.1 * elapsed_ns) / 1e7);
        c.thread_ns = static_cast<std::uint64_t>(m.thread_ns);
        c.ok = true;
        return c;
    };
    return e;
}

power_sample idle_battery()
{
    power_sample p;
    p.instant_amperage_ma = 0;
    p.external_connected = 1;
    p.is_charging = 0;
    p.fully_charged = 1;
    return p;
}

hooks fake_hooks(machine &m)
{
    hooks h;
    h.files_absent = [&m](std::string &why) {
        m.log.push_back("absent");
        why = m.files_exist ? "out/config.tsv exists" : "";
        return !m.files_exist;
    };
    h.resolve = [&m](const std::string &p) { return m.resolved.empty() ? p : m.resolved; };
    h.preflight = [&m](power_sample *gate) {
        m.log.push_back("preflight");
        if (gate != nullptr) {
            *gate = idle_battery();
        }
        return m.checks;
    };
    h.qos = [&m] {
        m.log.push_back("qos");
        return m.qos_ok;
    };
    h.power = [&m] {
        m.log.push_back("power");
        m.power_us.push_back(m.us());
        m.advance(ticks_for(5e-4));
        return idle_battery();
    };
    h.thermal = [&m] { return 20.0 + m.thermal_reads++; };
    h.threads = [&m] { return 3 + m.thread_reads++; };
    h.create_files = [&m](std::string &why) {
        m.log.push_back("create");
        why = m.create_fails ? "cannot create out/ledger.tsv" : "";
        return !m.create_fails;
    };
    h.host = [&m] {
        m.log.push_back("host");
        return host_facts{"Mac16,12", "Apple M4", "26.5", "25F71", "Release", true, "start"};
    };
    h.config = [&m](const aa::key_values &kv) {
        m.log.push_back("config");
        m.config.insert(m.config.end(), kv.begin(), kv.end());
        return !m.config_fails;
    };
    h.flush = [&m](const run_data &d) {
        m.log.push_back("flush");
        m.flushed.push_back({d.ledger.size(), d.passes.size(), d.power.size(), d.summary.size()});
    };
    h.say = [&m](const std::string &s) { m.said.push_back(s); };
    h.env = fake_env(m);
    h.to_ns = [](std::uint64_t x) { return ticks_to_ns(x); };
    h.parent_plan = [&m](std::uint64_t n) { return parent_of(m, n); };
    h.make_factory = [&m](const blob_ptr &b) { return fake_factory(m, b); };
    return h;
}

// Six train parents: 16 has nothing to time, 72 has a radix-8 pass first and one timed pass.
const std::vector<std::uint64_t> kFew{16, 42, 72, 1024, 2016, 4320};

std::string table_rows(const std::vector<std::uint64_t> &ns, std::uint64_t refused = 0)
{
    std::string rows = "n\tclass\tsplit\toctave\n";
    for (std::uint64_t n : ns) {
        rows += std::to_string(n) + "\tsmooth\t" + (n == refused ? "testA" : "train") + "\t1\n";
    }
    return rows;
}

options full_run(int run = 1)
{
    options o;
    o.run = run;
    o.out = "out";
    o.release_native = true;
    return o;
}

int drive(machine &m, const options &o, run_data &d, const std::string &rows = table_rows(kFew))
{
    return run_context(length_table::parse(rows), o, "/Users/someone", m.t0, fake_hooks(m), d);
}

TEST(ContextSession, RefusesBeforeAnyHook)
{
    for (std::uint64_t n : kFew) {
        prereg::require_non_test(n);
    }
    const options smoke = [] {
        options o;
        o.smoke = true;
        o.out = "/tmp/smoke";
        return o;
    }();
    struct refusal_case {
        const char *what;
        options o;
        std::string rows, resolved;
    };
    std::vector<refusal_case> cases{
        {"a table that does not parse", full_run(), "n\tclass\n", ""},
        {"no parent", full_run(), table_rows({16 * 1024 + 1}), ""},
        {"the sentinel is not a train length", full_run(), table_rows({42, 2016}), ""},
        {"the sentinel is a test length", full_run(), table_rows(kFew, 1024), ""},
        {"a smoke parent is a test length", smoke, table_rows({1024, 2016, 65536}, 2016), ""},
        {"a smoke parent is not listed", smoke, table_rows({1024, 2016}), ""},
        {"run 0", full_run(0), table_rows(kFew), ""},
        {"run 10", full_run(10), table_rows(kFew), ""},
        {"the resolved path", full_run(), table_rows(kFew), "/x/results/raw/y"},
    };
    cases.push_back({"not a Release build with FCP_NATIVE", full_run(), table_rows(kFew), ""});
    cases.back().o.release_native = false;
    for (const char *bad : {"", "results/raw/x", "results/prereg", "a/../b", "RESULTS/Raw",
                            "/Users/someone/x/results/raw/y"}) {
        cases.push_back({bad, full_run(), table_rows(kFew), ""});
        cases.back().o.out = bad;
    }
    cases.push_back({"smoke under results/", smoke, table_rows({1024, 2016, 65536}), ""});
    cases.back().o.out = "results/dev/smoke";
    for (const refusal_case &c : cases) {
        machine m;
        m.resolved = c.resolved;
        run_data d;
        EXPECT_EQ(drive(m, c.o, d, c.rows), 2) << c.what;
        EXPECT_TRUE(m.log.empty()) << c.what << ": " << m.log.front();
        EXPECT_TRUE(d.passes.empty()) << c.what;
        EXPECT_EQ(m.said.size(), 1u) << c.what; // why, without the home directory's path
        EXPECT_EQ(m.said_with("refus"), 1) << c.what;
        EXPECT_EQ(m.said_with("/Users/someone"), 0) << c.what;
    }
    machine m;
    m.files_exist = true;
    run_data d;
    EXPECT_EQ(drive(m, full_run(), d), 8);
    EXPECT_EQ(m.log, std::vector<std::string>{"absent"});
}

TEST(ContextSession, StopsAtTheGatesAndTheReference)
{
    using log = std::vector<std::string>;
    {
        machine m;
        m.checks.push_back({"load_average", false, "15-min 1.7"});
        run_data d;
        EXPECT_EQ(drive(m, full_run(), d), 6);
        EXPECT_EQ(m.log, (log{"absent", "preflight"}));
    }
    {
        machine m;
        m.qos_ok = false;
        run_data d;
        EXPECT_EQ(drive(m, full_run(), d), 6);
        EXPECT_EQ(m.log, (log{"absent", "preflight", "qos"}));
    }
    {
        machine m;
        m.create_fails = true;
        run_data d;
        EXPECT_EQ(drive(m, full_run(), d), 8);
        EXPECT_EQ(m.log, (log{"absent", "preflight", "qos", "create"}));
    }
    // From here the files exist. A stop before the first parent leaves the gate's battery row and
    // the two lines of summary.tsv in them, flushed last.
    const std::vector<machine::sizes> untimed{{0, 0, 1, 2}};
    {
        // config.tsv is the record of the values in force, so not even the sentinel runs without
        // it.
        machine m;
        m.config_fails = true;
        run_data d;
        EXPECT_EQ(drive(m, full_run(), d), 3);
        EXPECT_EQ(m.log, (log{"absent", "preflight", "qos", "create", "host", "config", "flush"}));
        EXPECT_EQ(m.flushed, untimed);
        ASSERT_EQ(d.summary.size(), 2u);
        EXPECT_EQ(d.summary[0].text, "# no parent was timed: exit 3");
        EXPECT_EQ(m.said_with("cannot write config.tsv"), 1);
    }
    {
        machine m;
        m.sentinel_csw = true;
        run_data d;
        EXPECT_EQ(drive(m, full_run(), d), 1);
        EXPECT_TRUE(d.order.empty());
        EXPECT_EQ(m.events("power"), 0);
        EXPECT_EQ(m.log.back(), "flush");
        EXPECT_EQ(m.flushed, untimed);
        ASSERT_EQ(d.summary.size(), 2u);
        EXPECT_EQ(d.summary[0].text, "# no parent was timed: exit 1");
    }
    options smoke;
    smoke.smoke = true;
    smoke.out = "/tmp/smoke";
    for (const bool is_smoke : {false, true}) {
        // The reference 2.6% low: a full run stops before its first parent, smoke goes on. Smoke
        // also needs only the lock and no fuzz processes.
        machine m;
        m.f_sentinel = 4.30e9;
        if (is_smoke) {
            m.checks.push_back({"load_average", false, "15-min 1.7"});
        }
        run_data d;
        EXPECT_EQ(drive(m, is_smoke ? smoke : full_run(), d, table_rows({1024, 2016, 65536})),
                  is_smoke ? 0 : 5);
        EXPECT_EQ(d.order.size(), is_smoke ? 3u : 0u);
        ASSERT_FALSE(d.summary.empty());
        EXPECT_EQ(d.summary[0].text == "# no parent was timed: exit 5", !is_smoke);
        EXPECT_EQ(d.summary.back().text, "# exploratory, no pass or fail");
        EXPECT_EQ(m.events("power"), is_smoke ? 4 : 0);
        EXPECT_EQ(m.log.back(), "flush");
        ASSERT_FALSE(m.flushed.empty());
        EXPECT_EQ(m.flushed.back().summary, d.summary.size());
        EXPECT_EQ(m.flushed == untimed, !is_smoke);
        EXPECT_EQ(m.config_value("mode"), is_smoke ? "smoke" : "full");
        EXPECT_EQ(m.config_value("rounds"), is_smoke ? "3" : "31");
    }
}

// The values in force, against docs/prereg.md section 3 and deviation 4 and not against the
// harness's own defaults.
TEST(ContextSession, TheProcedureIsFcpAas)
{
    options smoke;
    smoke.smoke = true;
    for (const bool is_smoke : {false, true}) {
        const session_config c = session_of(is_smoke ? smoke : full_run());
        EXPECT_EQ(c.rounds, is_smoke ? 3 : 31);
        EXPECT_EQ(c.max_reruns, 3);
        EXPECT_DOUBLE_EQ(c.th.frequency_tol, 0.10); // flag 2, as set after Stage B's run 1
        EXPECT_DOUBLE_EQ(c.th.sentinel_tol, 0.10);  // flag 6, likewise (deviation 4 had 6%)
        EXPECT_EQ(c.th.max_csw, 0u);                // flag 3
        EXPECT_DOUBLE_EQ(c.th.max_host_load, 0.5);  // flag 4
        EXPECT_DOUBLE_EQ(c.round_pause_s, 1);
        EXPECT_DOUBLE_EQ(c.load_window_s, 1);
        EXPECT_DOUBLE_EQ(c.batch_pause_s, 0.1);
        EXPECT_DOUBLE_EQ(c.probe_pause_s, 0.1);
        EXPECT_DOUBLE_EQ(c.probe_min_ns, 100e3);
    }
    EXPECT_EQ(seed_of(full_run(1)), 0x4643504354585431ULL);
    EXPECT_EQ(seed_of(full_run(9)), 0x4643504354585439ULL);
}

// One instance's life in the log: made, one untimed call, the 0.1 s spin, the timed batches,
// released. The log between two of them holds the session's own events.
struct life {
    std::string who;
    std::vector<std::uint64_t> ms; // one batch, or a probe's doublings
};

// Splits the log into lives and other events; a life that breaks the order is counted.
std::vector<std::pair<std::string, life>> lives_of(const std::vector<std::string> &log, int &broken)
{
    std::vector<std::pair<std::string, life>> out; // the event, or "life"
    for (std::size_t i = 0; i < log.size(); ++i) {
        if (log[i].rfind("make ", 0) != 0) {
            broken += log[i].rfind("run ", 0) == 0 || log[i].rfind("time ", 0) == 0 ||
                              log[i].rfind("release ", 0) == 0
                          ? 1
                          : 0;
            out.push_back({log[i], {}});
            continue;
        }
        life l;
        l.who = log[i].substr(5);
        std::size_t k = i + 1;
        const bool opened =
            k + 1 < log.size() && log[k] == "run " + l.who && log[k + 1] == "spin 0.1";
        k += opened ? 2 : 0;
        const std::string timed = "time " + l.who + " ";
        for (; k < log.size() && log[k].rfind(timed, 0) == 0; ++k) {
            l.ms.push_back(std::stoull(log[k].substr(timed.size())));
        }
        const bool closed = k < log.size() && log[k] == "release " + l.who;
        broken += opened && closed && !l.ms.empty() ? 0 : 1;
        out.push_back({"life", l});
        i = closed ? k : i;
    }
    return out;
}

// The order the parents must have, made here from the seed that config.tsv records. The sentinel's
// probe and its 31 batches come first. Each draws two offsets below 32 (fake_factory), one number
// per offset because 32 divides 2^64. Then the parents are shuffled from the end.
std::vector<std::uint64_t> order_from(const std::string &seed, std::vector<std::uint64_t> v)
{
    ref::SplitMix64 rng(std::strtoull(seed.c_str(), nullptr, 16));
    for (int i = 0; i < 2 * (1 + 31); ++i) {
        rng.next();
    }
    for (std::size_t i = v.size() - 1; i > 0; --i) {
        std::swap(v[i], v[static_cast<std::size_t>(rng.below(i + 1))]);
    }
    return v;
}

TEST(ContextSession, MakesTheStepsInOrder)
{
    machine m;
    run_data d;
    ASSERT_EQ(drive(m, full_run(), d), 0);
    ASSERT_GE(m.log.size(), 7u);
    const std::vector<std::string> start(m.log.begin(), m.log.begin() + 7);
    EXPECT_EQ(start, (std::vector<std::string>{"absent", "preflight", "qos", "create", "host",
                                               "config", "spin 0.3"}));
    EXPECT_EQ(m.events("?"), 0);

    // The counts: 16 is refused, 72's radix-8 pass is off, and 42, 72 and 1024 end in an identical
    // pass.
    EXPECT_EQ(d.counts.parents, 6);
    EXPECT_EQ(d.counts.parents_timed, 5);
    EXPECT_EQ(d.counts.refused, 1);
    EXPECT_EQ(d.counts.radix8_off, 1);
    EXPECT_EQ(d.counts.identical, 3);
    EXPECT_EQ(d.counts.timed, 16);
    EXPECT_EQ(d.counts.passes, 21);

    // The order is the recorded seed's shuffle of the five timed parents; the refused pass of 16 is
    // the first row.
    const std::vector<std::uint64_t> ascending{42, 72, 1024, 2016, 4320};
    EXPECT_EQ(m.config_value("seed"), "0x4643504354585431");
    ASSERT_EQ(d.order, order_from(m.config_value("seed"), ascending));
    EXPECT_NE(d.order, ascending);
    ASSERT_EQ(d.passes.size(), 21u);
    EXPECT_EQ(d.passes[0].spec.n, 16u);
    EXPECT_EQ(d.passes[0].spec.status, pass_status::refused);
    std::size_t at = 1;
    std::map<std::uint64_t, std::vector<int>> timed; // the timed passes' numbers, by parent
    for (std::uint64_t n : d.order) {
        const int passes = static_cast<int>(parent_of(m, n).ops.size());
        for (int k = 1; k <= passes; ++k, ++at) {
            ASSERT_LT(at, d.passes.size());
            EXPECT_EQ(d.passes[at].spec.n, n);
            EXPECT_EQ(d.passes[at].spec.pass, k);
            if (d.passes[at].spec.status == pass_status::timed) {
                timed[n].push_back(k);
            }
        }
    }
    EXPECT_EQ(timed[42], (std::vector<int>{1, 2}));
    EXPECT_EQ(timed[72], (std::vector<int>{2}));
    EXPECT_EQ(timed[1024], (std::vector<int>{1, 2}));
    EXPECT_EQ(timed[2016], (std::vector<int>{1, 2, 3, 4, 5}));
    EXPECT_EQ(timed[4320], (std::vector<int>{1, 2, 3, 4, 5, 6}));

    // The whole log after the start: every batch follows its untimed call and a 0.1 s spin. First
    // the sentinel's probe and 31 batches and a flush; then per parent one battery read, the probes
    // in candidate order, the 1 s load window, 31 rounds of the sentinel and every candidate once,
    // and a flush; then the last battery read and the last flush.
    int broken = 0;
    const auto events = lives_of(m.log, broken);
    EXPECT_EQ(broken, 0);
    std::size_t e = 7;
    auto next = [&]() -> std::pair<std::string, life> {
        return e < events.size() ? events[e++] : std::pair<std::string, life>{"end", {}};
    };
    for (int i = 0; i < 1 + 31; ++i) {
        ASSERT_EQ(next().second.who, "sentinel") << i;
    }
    ASSERT_EQ(next().first, "flush");
    std::map<std::string, std::uint64_t> m_of;
    for (std::uint64_t n : d.order) {
        ASSERT_EQ(next().first, "power") << n;
        const auto rank = static_cast<std::size_t>(
            std::find(ascending.begin(), ascending.end(), n) - ascending.begin());
        const int twin = timed[n][rank % timed[n].size()];
        const std::string p = std::to_string(n) + ":";
        std::multiset<std::string> all;
        for (int k : timed[n]) {
            for (const char *side : {"ctx", "unit"}) {
                const std::string who = p + side + std::to_string(k);
                const life probe = next().second;
                ASSERT_EQ(probe.who, who);
                ASSERT_FALSE(probe.ms.empty());
                EXPECT_EQ(probe.ms.front(), 1u) << who;
                m_of[who] = probe.ms.back();
                all.insert(who);
            }
        }
        const std::string twin_who = p + "twin" + std::to_string(twin);
        m_of[twin_who] = m_of[p + "ctx" + std::to_string(twin)]; // the twin takes its ctx's m
        all.insert(twin_who);
        ASSERT_EQ(next().first, "spin 1") << n;
        for (int r = 0; r < 31; ++r) {
            ASSERT_EQ(next().second.who, "sentinel") << n << " round " << r;
            std::multiset<std::string> seen;
            for (std::size_t c = 0; c < all.size(); ++c) {
                const life l = next().second;
                seen.insert(l.who);
                ASSERT_EQ(l.ms, std::vector<std::uint64_t>{m_of[l.who]}) << l.who;
            }
            ASSERT_EQ(seen, all) << n << " round " << r;
        }
        ASSERT_EQ(next().first, "flush") << n;
    }
    EXPECT_EQ(next().first, "power");
    EXPECT_EQ(next().first, "flush");
    EXPECT_EQ(next().first, "end");
    EXPECT_NE(m_of["2016:ctx1"], m_of["2016:unit1"]); // each side has its own m

    // The battery rows: the gate's sample, one per timed parent and the final one, each with the
    // values its hooks gave. The gate's has the thread count after the preflight, as fcp_aa's has.
    ASSERT_EQ(d.power.size(), 1u + 5u + 1u);
    EXPECT_EQ(d.power.front().kind, "gate");
    EXPECT_DOUBLE_EQ(d.power.front().p.instant_amperage_ma, 0);
    EXPECT_EQ(d.power.front().threads, 3);
    EXPECT_TRUE(std::isnan(d.power.front().t_us));
    ASSERT_EQ(m.power_us.size(), 5u + 1u);
    for (std::size_t i = 0; i < m.power_us.size(); ++i) {
        const power_row &r = d.power[1 + i];
        EXPECT_EQ(r.sample, static_cast<int>(i) + 1);
        EXPECT_DOUBLE_EQ(r.t_us, m.power_us[i]) << i;
        EXPECT_NEAR(r.read_us, 500, 0.1) << i;
        EXPECT_DOUBLE_EQ(r.thermal, 20 + static_cast<double>(i)) << i;
        EXPECT_EQ(r.threads, 4 + static_cast<int>(i)) << i;
    }
    for (std::size_t i = 0; i < d.order.size(); ++i) {
        EXPECT_EQ(d.power[1 + i].kind, "length_start");
        EXPECT_EQ(d.power[1 + i].n, d.order[i]);
        EXPECT_EQ(d.power[1 + i].pos, static_cast<int>(i) + 1);
    }
    EXPECT_EQ(d.power.back().kind, "final");

    // The ledger: ids p<pass>.<side> and the sentinel only, each the plan its label says, and t_us
    // the time its batch ended.
    int wrong = 0;
    std::size_t end = 0;
    for (std::size_t i = 0; i < d.ledger.size(); ++i) {
        const ledger_row &r = d.ledger[i].r;
        std::string who = r.id;
        const std::size_t dot = r.id.find('.');
        if (dot != std::string::npos && r.id[0] == 'p') {
            who = std::to_string(r.n) + ":" + r.id.substr(dot + 1) + r.id.substr(1, dot - 1);
        }
        wrong += r.b.layout == who ? 0 : 1;
        while (end < m.batch_end_us.size() && m.batch_end_us[end] != d.ledger[i].t_us) {
            ++end; // a probe's batch, or the preflight's: neither is in the ledger
        }
        wrong += end < m.batch_end_us.size() ? 0 : 1;
        ++end;
    }
    EXPECT_EQ(wrong, 0);
    const int batches = 31 * (5 * 2 + 2 * 16); // a sentinel and a twin per parent, 16 pairs
    EXPECT_EQ(d.ledger.size(), static_cast<std::size_t>(batches));
    EXPECT_EQ(d.logical_batches, batches);
    EXPECT_EQ(d.still_flagged, 0);
    EXPECT_FALSE(d.summary.empty());

    // What the files hold when: the gate row and the row of 16 before the first parent, everything
    // at the end.
    ASSERT_EQ(m.flushed.size(), 1u + 5u + 1u);
    EXPECT_EQ(m.flushed.front(), (machine::sizes{0, 1, 1, 0}));
    EXPECT_EQ(m.flushed.back(),
              (machine::sizes{d.ledger.size(), d.passes.size(), d.power.size(), d.summary.size()}));

    // config.tsv as the driver wrote it.
    const std::map<std::string, std::string> recorded{
        {"mode", "full"},           {"run", "1"},
        {"radix8_unit", "0"},       {"max_load15", "1"},
        {"lengths", "5"},           {"parents", "6"},
        {"parents_timed", "5"},     {"passes", "21"},
        {"passes_timed", "16"},     {"passes_identical", "3"},
        {"passes_radix8_off", "1"}, {"preflight.bench_lock", "ok ~/.fcp-bench.lock held"},
        {"hw_model", "Mac16,12"},   {"started_utc", "start"}};
    for (const auto &[k, v] : recorded) {
        EXPECT_EQ(m.config_value(k), v) << k;
    }

    // stdout: the preflight's three lines, the values in force, the sentinel, one line per parent,
    // the battery report over the six reads after the gate's, and the summary's two path lines and
    // null. No line holds the home directory's path.
    const std::vector<group_row> groups = summarise(d.passes);
    ASSERT_GE(groups.size(), 2u);
    EXPECT_EQ(groups[0].group + " " + groups[0].key, "path same");
    EXPECT_EQ(groups[1].group + " " + groups[1].key, "path changed");
    ASSERT_EQ(m.said.size(), 3u + 1u + 1u + 5u + 1u + 4u);
    EXPECT_EQ(m.said[3].rfind("values ", 0), 0u) << m.said[3];
    EXPECT_NE(m.said[3].find("; seed 0x4643504354585431; "), std::string::npos) << m.said[3];
    EXPECT_EQ(m.said[4].rfind("sentinel m ", 0), 0u) << m.said[4];
    EXPECT_EQ(m.said[10].rfind("battery: 6 reads, 6 distinct updates, 6 in condition", 0), 0u)
        << m.said[10];
    EXPECT_EQ(m.said[11], "exploratory, no pass or fail; " + group_row::header());
    EXPECT_EQ(m.said[12], groups[0].format());
    EXPECT_EQ(m.said[13], groups[1].format());
    EXPECT_EQ(m.said[14], summarise_null(d.passes).line());
    EXPECT_EQ(m.said_with("~/.fcp-bench.lock held"), 1);
    EXPECT_EQ(m.said_with("/Users/someone"), 0);

    // The same seed gives the same session, another run number another order.
    machine again, other;
    run_data d2, d3;
    ASSERT_EQ(drive(again, full_run(), d2), 0);
    EXPECT_EQ(d2.order, d.order);
    EXPECT_TRUE(again.log == m.log);
    ASSERT_EQ(drive(other, full_run(2), d3), 0);
    EXPECT_FALSE(other.log == m.log);
    EXPECT_EQ(other.config_value("run"), "2");
    EXPECT_EQ(other.config_value("seed"), "0x4643504354585432");
    EXPECT_EQ(d3.order, order_from(other.config_value("seed"), ascending));
    EXPECT_NE(d3.order, d.order);
}

TEST(ContextSession, Radix8IsTimedOnlyWithTheFlag)
{
    // 72's first pass has radix 8. MakesTheStepsInOrder has the session without the flag, where no
    // event names that pass. With it both sides are timed, and config.tsv says so.
    machine m;
    options o = full_run();
    o.radix8_unit = true;
    o.max_load15 = 1.5;
    run_data d;
    ASSERT_EQ(drive(m, o, d), 0);
    EXPECT_EQ(d.counts.radix8_off, 0);
    EXPECT_EQ(d.counts.timed, 17);
    EXPECT_EQ(m.config_value("radix8_unit"), "1");
    EXPECT_EQ(m.config_value("max_load15"), "1.5");
    EXPECT_EQ(m.config_value("passes_timed"), "17");
    EXPECT_EQ(m.config_value("passes_radix8_off"), "0");
    int radix8 = 0, timed = 0;
    for (const pass_row &r : d.passes) {
        timed += r.spec.status == pass_status::timed ? 1 : 0;
        if (r.spec.status == pass_status::refused || r.spec.ctx.radix != 8) {
            continue;
        }
        ++radix8;
        EXPECT_EQ(r.spec.n, 72u);
        EXPECT_EQ(r.spec.pass, 1);
        EXPECT_EQ(r.spec.status, pass_status::timed);
        EXPECT_FALSE(r.missing);
        EXPECT_NEAR(std::exp(r.c), 2, 1e-12);
    }
    EXPECT_EQ(radix8, 1);
    EXPECT_EQ(timed, 17);
    EXPECT_EQ(m.events("make 72:unit1"), 1 + 31); // the probe and one batch per round
    // Its ctx too. The twin of 72 repeats a ctx of 72, so it has its own name in the log.
    EXPECT_EQ(m.events("make 72:ctx1"), 1 + 31);
}

TEST(ContextSession, RatiosFromAKnownMachine)
{
    // Every ctx takes twice its unit; 2016's third pass has a unit side that is always at a clock
    // more than flag 2's 10% under the reference, and 4320's fifth a twin that is.
    machine m;
    m.low = {"2016:unit3", "4320:twin5"};
    // One opening sentinel stays flagged through its four tries, so its round is run again.
    m.csw_from = 60;
    run_data d;
    ASSERT_EQ(drive(m, full_run(), d), 0);
    int present = 0, missing = 0, nulls = 0;
    for (const pass_row &r : d.passes) {
        if (r.spec.status != pass_status::timed) {
            EXPECT_TRUE(std::isnan(r.T_ctx) && std::isnan(r.c)) << r.format();
            EXPECT_FALSE(r.missing) << r.format();
            continue;
        }
        const bool lost = r.spec.n == 2016 && r.spec.pass == 3;
        EXPECT_EQ(r.missing, lost) << r.format();
        missing += r.missing ? 1 : 0;
        nulls += std::isnan(r.null_a) ? 0 : 1;
        const double unit_ns =
            ticks_to_ns(ticks_for(3e-6 + 1e-7 * static_cast<double>(r.spec.pass)));
        EXPECT_NEAR(r.T_ctx / (2 * unit_ns), 1, 1e-12) << r.format();
        EXPECT_NEAR(r.cyc_ctx, 30, 1e-9) << r.format();
        EXPECT_NEAR(r.ins_ctx, 90, 1e-9) << r.format();
        if (lost) {
            EXPECT_TRUE(std::isnan(r.T_unit) && std::isnan(r.c)) << r.format();
            continue;
        }
        ++present;
        EXPECT_NEAR(std::exp(r.c), 2, 1e-12) << r.format();
        EXPECT_NEAR(r.cyc_unit, 20, 1e-9) << r.format();
        EXPECT_NEAR(r.ins_unit, 100, 1e-9) << r.format();
    }
    EXPECT_EQ(present, 15);
    EXPECT_EQ(missing, 1);
    EXPECT_EQ(nulls, 4); // five parents, one twin missing
    const null_stat n = summarise_null(d.passes);
    EXPECT_NEAR(n.mean, 0, 1e-12);
    EXPECT_NEAR(n.max_abs, 0, 1e-12);
    // The logical batches, counted again from the ledger: the tries of one batch are one, and it is
    // still flagged when none was accepted.
    std::map<std::tuple<std::uint64_t, int, int, std::string>, bool> logical;
    for (const clockdiag2::ledger_rec &rec : d.ledger) {
        if (rec.r.id != "round") {
            logical[{rec.r.n, rec.r.round, rec.r.round_try, rec.r.id}] |= rec.r.accepted;
        }
    }
    int flagged = 0, sentinels = 0;
    for (const auto &[key, accepted] : logical) {
        flagged += accepted ? 0 : 1;
        sentinels += !accepted && std::get<3>(key) == "sentinel" ? 1 : 0;
    }
    EXPECT_EQ(sentinels, 1);
    EXPECT_GE(flagged, 2 * 31 + 1);
    EXPECT_EQ(d.still_flagged, flagged);
    EXPECT_EQ(d.logical_batches, static_cast<int>(logical.size()));
    const std::vector<group_row> groups = summarise(d.passes);
    ASSERT_GE(groups.size(), 2u);
    EXPECT_EQ(groups[0].passes, 12);
    EXPECT_EQ(groups[0].present, 11);
    EXPECT_NEAR(groups[0].ratio_median, 2, 1e-12);
    EXPECT_EQ(groups[1].passes, 4); // the first passes of 42, 1024, 2016 and 4320
    EXPECT_EQ(groups[1].present, 4);
    EXPECT_NEAR(groups[1].ratio_geomean, 2, 1e-12);
    EXPECT_NEAR(groups[1].ins_ratio_median, 0.9, 1e-12);
    std::vector<std::string> summary;
    for (const text_row &t : d.summary) {
        summary.push_back(t.text);
    }
    EXPECT_EQ(summary, summary_lines(d.passes, d.still_flagged, d.logical_batches));
}

TEST(ContextSession, OptionsNameNoLength)
{
    auto parse = [](const std::vector<std::string> &args, options *out = nullptr) {
        options o;
        const command c = parse_args(args, o);
        if (out != nullptr) {
            *out = o;
        }
        return c;
    };
    options o;
    EXPECT_EQ(parse({"--out", "d"}, &o), command::run);
    EXPECT_EQ(o.out, "d");
    EXPECT_EQ(o.run, 1);
    EXPECT_FALSE(o.smoke || o.radix8_unit || o.release_native);
    EXPECT_DOUBLE_EQ(o.max_load15, 1.0);
    EXPECT_EQ(parse({"--run", "2", "--radix8-unit", "--max-load15", "1.5", "--out", "d"}, &o),
              command::run);
    EXPECT_EQ(o.run, 2);
    EXPECT_TRUE(o.radix8_unit);
    EXPECT_DOUBLE_EQ(o.max_load15, 1.5);
    EXPECT_EQ(parse({"--smoke", "--out", "d"}, &o), command::run);
    EXPECT_TRUE(o.smoke);
    EXPECT_EQ(parse({"--list"}), command::list);
    EXPECT_EQ(parse({"--list", "--radix8-unit"}, &o), command::list);
    EXPECT_TRUE(o.radix8_unit);
    const std::vector<std::vector<std::string>> refused{{},
                                                        {"--help"},
                                                        {"--out"},
                                                        {"--out", ""},
                                                        {"--run", "1"},
                                                        {"--out", "d", "--run", "0"},
                                                        {"--out", "d", "--run", "10"},
                                                        {"--out", "d", "--run", "1x"},
                                                        {"--out", "d", "--max-load15", "0"},
                                                        {"--out", "d", "--max-load15", "nan"},
                                                        {"--out", "d", "--max-load15", "inf"},
                                                        {"--out", "d", "--out", "e"},
                                                        {"--smoke"},
                                                        {"--smoke", "--out", "d", "--run", "2"},
                                                        {"--smoke", "--out", "d", "--radix8-unit"},
                                                        {"--list", "--out", "d"},
                                                        {"--list", "--smoke"},
                                                        {"--out", "d", "1024"},
                                                        {"--out", "d", "--n", "1024"},
                                                        {"--out", "d", "--lengths", "1024"},
                                                        {"--out", "d", "--parents", "1024"},
                                                        {"--out", "d", "--rounds", "3"},
                                                        {"--out", "d", "--seed", "1"}};
    for (std::size_t i = 0; i < refused.size(); ++i) {
        EXPECT_EQ(parse(refused[i]), command::usage) << i;
    }
    EXPECT_EQ(parents_of(builtin(), full_run()), smooth_train());
    EXPECT_EQ(parents_of(builtin(), o), smooth_train());
    o.smoke = true;
    EXPECT_EQ(parents_of(builtin(), o), (std::vector<std::uint64_t>{1024, 2016, 65536}));

    // --list: the static columns of every pass, n ascending, and nothing measured.
    machine m;
    const std::vector<std::string> list =
        list_lines(length_table::parse(table_rows(kFew)), false,
                   [&m](std::uint64_t n) { return parent_of(m, n); });
    ASSERT_EQ(list.size(), 1u + 21u);
    EXPECT_EQ(list[0], pass_row::static_header());
    EXPECT_EQ(list[1], "16\t0\t1\t1\t16\tnone\trefused\twhole_plan\t1\t1\t0\t1\t0\tNA\tNA\tNA\tNA");
    EXPECT_EQ(list[2], "42\t0\t1\t3\t7\tnone\ttimed\tnone\t6\t6\t1\t1\t7\tNA\tNA\tgeneral\t6");
    EXPECT_TRUE(m.log.empty());
}

} // namespace
} // namespace fcp::bench::context
