// The IR validator (fcp/planner/validate.hpp): the innermost-stride rule of docs/plan.md section 3
// with its exemption for staged DFT ops (decision D15), tree well-formedness, and the header
// against the tree. The plans are M1's Stockham plans or built here by hand from the lowering
// docs; nothing is executed. Every length a case uses on its own is a non-test length
// (docs/prereg.md section 2); the one aggregate case skips test lengths too.
#include "fcp/fcp.h"
#include "fcp/plan.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/tree.hpp"
#include "fcp/planner/validate.hpp"
#include "plan_runner.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <complex>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::planner;

void require_non_test_tree(const tree &t)
{
    fcp::prereg::require_non_test(t.n);
    if (t.m != 0) {
        fcp::prereg::require_non_test(t.m);
    }
    for (const tree &c : t.children) {
        require_non_test_tree(c);
    }
}

// The first violation validate_tree reports for t, or "" if it accepts t. Anything else it
// throws (not_implemented from a stub, say) propagates and fails the case.
std::string tree_violation(const tree &t)
{
    try {
        validate_tree(t);
    } catch (const ir_violation &e) {
        return e.what();
    }
    return "";
}

std::string violation(const tree &t, const format::plan &p, bool inverse, bool in_place)
{
    try {
        validate(t, p, inverse, in_place);
    } catch (const ir_violation &e) {
        return e.what();
    }
    return "";
}

bool contains(const std::string &s, const std::string &part)
{
    return s.find(part) != std::string::npos;
}

// ---- Building plans by hand (docs/format.md sections 2 and 3) --------------------------------

format::slot aff(std::uint8_t target, std::uint32_t off, std::uint32_t inner,
                 std::initializer_list<std::uint32_t> strides)
{
    format::slot s;
    s.kind = format::kSlotAffine;
    s.target = target;
    s.off = off;
    s.inner = inner;
    std::size_t d = 0;
    for (std::uint32_t v : strides) {
        s.strides[d++] = v;
    }
    return s;
}

format::slot idx(std::uint8_t target, std::uint8_t table, std::uint32_t inner,
                 std::initializer_list<std::uint32_t> strides)
{
    format::slot s = aff(target, 0, inner, strides);
    s.kind = format::kSlotIndexed;
    s.index = table;
    return s;
}

format::op make_op(std::uint8_t opcode, std::uint8_t radix, std::uint8_t flags,
                   std::initializer_list<std::uint32_t> counts, format::slot dst,
                   format::slot src = {}, format::slot aux = {})
{
    format::op o;
    o.opcode = opcode;
    o.radix = radix;
    o.op_flags = flags;
    o.ndims = static_cast<std::uint8_t>(counts.size());
    std::size_t d = 0;
    for (std::uint32_t c : counts) {
        o.counts[d++] = c;
    }
    o.dst = dst;
    o.src = src;
    o.aux = aux;
    return o;
}

constexpr std::uint8_t kS = 2; // the plan's one SCRATCH buffer

// IN, OUT and one SCRATCH of n elements, and Good-Thomas's two index tables for n = n1 * n2
// (good-thomas.md section 4): table 0 is R, (n2 a + n1 b) mod n at n2 a + b, bound n; table 1
// is C, the CRT map, PERM.
format::plan gt_frame(std::uint32_t n1, std::uint32_t n2)
{
    const std::uint32_t n = n1 * n2;
    format::plan p;
    p.n = n;
    p.work_elems = n;
    p.buffers = {{format::kBufIn, n, 0}, {format::kBufOut, n, 0}, {format::kBufScratch, n, 0}};
    format::table r;
    r.kind = format::kTabIndexU32;
    r.bound = n;
    format::table c = r;
    c.flags = format::kTabPerm;
    r.entries.resize(n);
    c.entries.resize(n);
    for (std::uint32_t a = 0; a < n1; ++a) {
        for (std::uint32_t b = 0; b < n2; ++b) {
            r.entries[n2 * a + b] = (n2 * a + n1 * b) % n;
        }
    }
    for (std::uint32_t k = 0; k < n; ++k) {
        c.entries[n2 * (k % n1) + k % n2] = k; // CRT(a, b) is the k with k = a mod n1, b mod n2
    }
    p.tables = {r, c};
    return p;
}

std::uint8_t add_complex(format::plan &p, const std::vector<std::complex<double>> &v)
{
    format::table t;
    t.kind = format::kTabComplex;
    for (const auto &z : v) {
        t.re.push_back(z.real());
        t.im.push_back(z.imag());
    }
    p.tables.push_back(t);
    return static_cast<std::uint8_t>(p.tables.size() - 1);
}

// tw[q ka + jb] = w_{p q}^(ka jb), the twiddles of lower_gt_ct's second pass.
std::vector<std::complex<double>> ct_twiddles(std::uint64_t pp, std::uint64_t q)
{
    std::vector<std::complex<double>> v;
    for (std::uint64_t ka = 0; ka < pp; ++ka) {
        for (std::uint64_t jb = 0; jb < q; ++jb) {
            v.push_back(omega(pp * q, ka * jb, false));
        }
    }
    return v;
}

// lower_goodthomas.py's lower_gt(5, 7) in the scratch variant, n = 35 (good-thomas.md
// sections 3 and 5): op 0 gathers through R and has stride 1 on both slots; op 1 scatters
// through C, and both of its slots step n2 = 7 per invocation.
format::plan gt35()
{
    format::plan p = gt_frame(5, 7);
    p.ops = {
        make_op(format::kOpDft, 5, 0, {7}, aff(kS, 0, 7, {1}), idx(format::kInId, 0, 7, {1})),
        make_op(format::kOpDft, 7, 0, {5}, idx(format::kOutId, 1, 1, {7}), aff(kS, 0, 1, {7})),
    };
    return p;
}

// lower_gt_ct(3, 16, 16), n = 768 = 3 x 256 (good-thomas.md section 7). Op 1 is the in-place
// first Cooley-Tukey pass over S, loops (k1, jb) with strides (n2, 1): the loop order of the M1
// model, which puts stride n2 in dimension 0 of both slots of an AFFINE codelet op. With
// unit_first the loops are swapped, (jb, k1) with strides (1, n2), as the M2 port writes it.
format::plan gt_ct_768(bool unit_first)
{
    format::plan p = gt_frame(3, 256);
    const std::uint8_t tw = add_complex(p, ct_twiddles(16, 16));
    const format::slot pass1 = unit_first ? aff(kS, 0, 16, {1, 256}) : aff(kS, 0, 16, {256, 1});
    p.ops = {
        make_op(format::kOpDft, 3, 0, {256}, aff(kS, 0, 256, {1}), idx(format::kInId, 0, 256, {1})),
        unit_first ? make_op(format::kOpDft, 16, 0, {16, 3}, pass1, pass1)
                   : make_op(format::kOpDft, 16, 0, {3, 16}, pass1, pass1),
        make_op(format::kOpDft, 16, format::kDftTwIn, {3, 16}, idx(format::kOutId, 1, 16, {256, 1}),
                aff(kS, 0, 1, {256, 16}), aff(tw, 0, 1, {0, 16})),
    };
    return p;
}

// lower_gt_ct(7, 10, 10), n = 700 = 7 x 100: both CT radices are generic, so the twiddles are an
// in-place CMUL on S before the second pass (good-thomas.md section 7). The M1 model's CMUL has
// loops (k1, ka, jb), strides (n2, q, 1): stride n2 in dimension 0 of both slots, and a CMUL is
// never staged. Op 1 has the same loop order, but it is GENERIC, so it is staged and exempt.
format::plan gt_ct_700(bool unit_first)
{
    format::plan p = gt_frame(7, 100);
    std::vector<std::complex<double>> roots;
    for (std::uint64_t m = 0; m < 10; ++m) {
        roots.push_back(omega(10, m, false));
    }
    const std::uint8_t r10 = add_complex(p, roots);
    const std::uint8_t tw = add_complex(p, ct_twiddles(10, 10));
    const format::slot pass1 = aff(kS, 0, 10, {100, 1});
    const format::slot cell =
        unit_first ? aff(kS, 0, 0, {1, 10, 100}) : aff(kS, 0, 0, {100, 10, 1});
    const format::slot cell_tw = unit_first ? aff(tw, 0, 0, {1, 10, 0}) : aff(tw, 0, 0, {0, 10, 1});
    p.ops = {
        make_op(format::kOpDft, 7, 0, {100}, aff(kS, 0, 100, {1}), idx(format::kInId, 0, 100, {1})),
        make_op(format::kOpDft, 10, format::kDftGeneric, {7, 10}, pass1, pass1,
                aff(r10, 0, 1, {0, 0})),
        unit_first ? make_op(format::kOpCmul, 1, 0, {10, 10, 7}, cell, cell, cell_tw)
                   : make_op(format::kOpCmul, 1, 0, {7, 10, 10}, cell, cell, cell_tw),
        make_op(format::kOpDft, 10, format::kDftGeneric, {7, 10},
                idx(format::kOutId, 1, 10, {100, 1}), aff(kS, 0, 1, {100, 10}),
                aff(r10, 0, 1, {0, 0})),
    };
    return p;
}

fcp_status load_status(const format::plan &p)
{
    return test::loaded_plan(format::serialize(p)).status();
}

const tree &gt35_tree()
{
    static const tree t = gt_node(gt_variant::scratch, {codelet_node(5), codelet_node(7)});
    return t;
}

// ---- The innermost-stride rule ---------------------------------------------------------------

TEST(Validate, RejectsAffineOpWithoutUnitStream)
{
    fcp::prereg::require_non_test(1024);
    const tree t = stockham_tree(1024, greedy_desc(1024), split_order::dit, false);
    const format::plan good = plan(1024, false, false); // passes 16, 16, 4: AFFINE codelets
    ASSERT_EQ(good.ops.size(), 3u);
    EXPECT_EQ(violation(t, good, false, false), ""); // the control
    for (std::size_t i = 0; i < good.ops.size(); ++i) {
        SCOPED_TRACE("op " + std::to_string(i));
        format::plan bad = good;
        bad.ops[i].src.strides[0] = 2;
        bad.ops[i].dst.strides[0] = 3;
        EXPECT_FALSE(is_staged(bad.ops[i]));
        EXPECT_FALSE(has_unit_stream(bad.ops[i]));
        EXPECT_TRUE(contains(violation(t, bad, false, false), "op " + std::to_string(i)));
        EXPECT_THROW(check_unit_streams(bad), ir_violation);
        EXPECT_THROW(check_innermost_stride(bad), ir_violation); // M1's check is the same rule
        // One unit stream is enough, on either slot.
        bad.ops[i].src.strides[0] = 1;
        EXPECT_TRUE(has_unit_stream(bad.ops[i]));
        bad.ops[i].src.strides[0] = 2;
        bad.ops[i].dst.strides[0] = 1;
        EXPECT_TRUE(has_unit_stream(bad.ops[i]));
    }
    // AUX never counts: pass 2's twiddles have stride 1 along dimension 0.
    format::op tw = good.ops[1];
    ASSERT_EQ(tw.op_flags, format::kDftTwIn);
    ASSERT_EQ(tw.aux.strides[0], 1u);
    tw.src.strides[0] = 2;
    tw.dst.strides[0] = 3;
    EXPECT_FALSE(has_unit_stream(tw));
    // Element-wise AFFINE ops: CMUL, COPY, ZERO.
    const format::op cmul = make_op(format::kOpCmul, 1, 0, {4, 4}, aff(kS, 0, 0, {4, 1}),
                                    aff(kS, 0, 0, {4, 1}), aff(3, 0, 0, {1, 0}));
    EXPECT_FALSE(has_unit_stream(cmul));
    EXPECT_FALSE(
        has_unit_stream(make_op(format::kOpCopy, 1, 0, {8}, aff(1, 0, 0, {2}), aff(0, 0, 0, {2}))));
    EXPECT_FALSE(has_unit_stream(make_op(format::kOpZero, 1, 0, {8}, aff(kS, 0, 0, {2}))));
    EXPECT_TRUE(has_unit_stream(make_op(format::kOpZero, 1, 0, {8}, aff(kS, 0, 0, {1}))));
    // An op without a loop has nothing to vectorise over.
    EXPECT_TRUE(
        has_unit_stream(make_op(format::kOpCopy, 1, 0, {}, aff(1, 0, 0, {}), aff(0, 0, 0, {}))));
}

// Decision D15: the executor stages a GENERIC DFT and a DFT with an INDEXED DST or SRC
// (core/load.c, core/exec.c), so such an op needs no unit stream; nothing else is exempt.
TEST(Validate, ExemptsStagedOps)
{
    const format::slot s7 = aff(kS, 0, 1, {7});
    const format::op generic = make_op(format::kOpDft, 7, format::kDftGeneric, {5}, s7,
                                       aff(0, 0, 1, {7}), aff(3, 0, 1, {0}));
    EXPECT_TRUE(is_staged(generic));
    EXPECT_TRUE(has_unit_stream(generic));
    format::op codelet = generic; // the null control: the same op as a codelet
    codelet.op_flags = 0;
    codelet.aux = {};
    EXPECT_FALSE(is_staged(codelet));
    EXPECT_FALSE(has_unit_stream(codelet));

    format::op gather = codelet; // INDEXED SRC
    gather.src = idx(0, 0, 1, {7});
    EXPECT_TRUE(is_staged(gather));
    EXPECT_TRUE(has_unit_stream(gather));
    format::op scatter = codelet; // INDEXED DST
    scatter.dst = idx(1, 1, 1, {7});
    EXPECT_TRUE(is_staged(scatter));
    EXPECT_TRUE(has_unit_stream(scatter));
    format::op tw_in = scatter; // a TW_IN codelet scatters too (lower_gt_ct's last pass)
    tw_in.op_flags = format::kDftTwIn;
    tw_in.aux = aff(3, 0, 1, {0});
    EXPECT_TRUE(is_staged(tw_in));
    format::op aux_only = codelet; // AUX is never INDEXED in a valid plan, and never stages
    aux_only.aux = idx(3, 0, 1, {0});
    EXPECT_FALSE(is_staged(aux_only));
    EXPECT_FALSE(has_unit_stream(aux_only));

    // Element-wise ops are never staged: an INDEXED slot exempts nothing, but its stride 1 is
    // a unit stream, as M1's check counted it.
    const format::op cmul7 = make_op(format::kOpCmul, 1, 0, {5}, aff(kS, 0, 0, {7}),
                                     idx(0, 0, 0, {7}), aff(3, 0, 0, {1}));
    EXPECT_FALSE(is_staged(cmul7));
    EXPECT_FALSE(has_unit_stream(cmul7));
    const format::op cmul1 = make_op(format::kOpCmul, 1, 0, {5}, aff(kS, 0, 0, {7}),
                                     idx(0, 0, 0, {1}), aff(3, 0, 0, {1}));
    EXPECT_TRUE(has_unit_stream(cmul1));
    EXPECT_TRUE(has_unit_stream(
        make_op(format::kOpCopy, 1, 0, {35}, idx(1, 1, 0, {1}), aff(kS, 0, 0, {5}))));
    EXPECT_TRUE(has_unit_stream(make_op(format::kOpAddb, 1, 0, {5}, idx(1, 1, 0, {1}),
                                        aff(kS, 0, 0, {3}), aff(4, 0, 0, {0}))));
    EXPECT_FALSE(has_unit_stream(make_op(format::kOpAddb, 1, 0, {5}, idx(1, 1, 0, {3}),
                                         aff(kS, 0, 0, {3}), aff(4, 0, 0, {1}))));

    // A whole plan: Good-Thomas 35 = 5 x 7 in the scratch variant, whose op 1 steps 7 on both
    // slots. The core loads it, and the validator accepts it, as M1's check now does.
    fcp::prereg::require_non_test(35);
    const format::plan p = gt35();
    ASSERT_EQ(load_status(p), FCP_OK);
    EXPECT_FALSE(has_unit_stream(make_op(format::kOpDft, 7, 0, {5}, aff(1, 0, 1, {7}),
                                         aff(kS, 0, 1, {7})))); // op 1 unstaged would fail
    EXPECT_TRUE(is_staged(p.ops[1]));
    EXPECT_EQ(violation(gt35_tree(), p, false, false), "");
    EXPECT_NO_THROW(check_innermost_stride(p));
}

// A permanent negative (M2 critique D5): the loop order of lower_gt_ct in the M1 model puts
// stride n2 in dimension 0 of both slots of an AFFINE unstaged op: op 1, the first Cooley-Tukey
// pass, and the twiddle CMUL when the second radix is generic. fcp_load accepts both plans (the
// rule is a planner invariant, not a safety rule); the validator rejects them, and accepts the
// same plans with the unit-stride loop first.
TEST(Validate, RejectsTheOldGoodThomasCtLoopOrder)
{
    const tree t768 =
        gt_node(gt_variant::scratch, {codelet_node(3), stockham_node({16, 16}, split_order::dit)});
    const tree t700 =
        gt_node(gt_variant::scratch, {codelet_node(7), stockham_node({10, 10}, split_order::dit)});
    require_non_test_tree(t768);
    require_non_test_tree(t700);

    const format::plan old768 = gt_ct_768(false);
    ASSERT_EQ(load_status(old768), FCP_OK);
    EXPECT_FALSE(is_staged(old768.ops[1]));
    EXPECT_FALSE(has_unit_stream(old768.ops[1]));
    EXPECT_TRUE(is_staged(old768.ops[2])); // the scatter through C: staged, exempt
    EXPECT_TRUE(contains(violation(t768, old768, false, false), "op 1"));
    EXPECT_THROW(check_innermost_stride(old768), ir_violation);
    const format::plan new768 = gt_ct_768(true);
    ASSERT_EQ(load_status(new768), FCP_OK);
    EXPECT_EQ(violation(t768, new768, false, false), "");

    const format::plan old700 = gt_ct_700(false);
    ASSERT_EQ(load_status(old700), FCP_OK);
    EXPECT_TRUE(has_unit_stream(old700.ops[1])); // GENERIC: staged, even in the old order
    EXPECT_FALSE(has_unit_stream(old700.ops[2]));
    EXPECT_TRUE(contains(violation(t700, old700, false, false), "op 2"));
    const format::plan new700 = gt_ct_700(true);
    ASSERT_EQ(load_status(new700), FCP_OK);
    EXPECT_EQ(violation(t700, new700, false, false), "");
}

// Every Stockham plan the M1 lowering writes for a non-test 7-smooth n validates against its
// tree: M1's planner for n <= 4096 in both directions and placements, and for n <= 512 every
// variant the accuracy tests run (three radix orders, DIT and DIF, the GENERIC twiddle-free
// pass, in place with either odd-k ending). One aggregate case; it prints nothing per length.
TEST(Validate, EveryM1StockhamPlanValidates)
{
    std::size_t plans = 0;
    std::size_t failed = 0;
    std::string first;
    auto check = [&](const tree &t, const format::plan &p, bool inverse, bool in_place) {
        ++plans;
        std::string v;
        try {
            validate(t, p, inverse, in_place);
        } catch (const std::exception &e) {
            v = e.what();
        }
        if (!v.empty() && failed++ == 0) {
            first = v;
        }
    };
    for (std::uint64_t n = 1; n <= 4096; ++n) {
        if (!is_smooth7(n) || fcp::prereg::is_test_length(n)) {
            continue;
        }
        const std::vector<unsigned> greedy = n == 1 ? std::vector<unsigned>{} : greedy_desc(n);
        for (bool inverse : {false, true}) {
            for (bool in_place : {false, true}) {
                check(stockham_tree(n, greedy, split_order::dit, false), plan(n, inverse, in_place),
                      inverse, in_place);
            }
        }
        if (n == 1 || n > 512) {
            continue;
        }
        for (const auto &order : {greedy_desc(n), greedy_asc(n), primes_asc(n)}) {
            for (int bits = 0; bits < 32; ++bits) {
                stockham_options opt;
                opt.inverse = (bits & 1) != 0;
                opt.in_place = (bits & 2) != 0;
                opt.tw = (bits & 4) != 0 ? twiddles::dif : twiddles::dit;
                opt.odd = (bits & 8) != 0 ? odd_last::copy : odd_last::in_place;
                opt.generic_pass = (bits & 16) != 0;
                const split_order o = opt.tw == twiddles::dif ? split_order::dif : split_order::dit;
                check(stockham_tree(n, order, o, opt.generic_pass), stockham(n, order, opt),
                      opt.inverse, opt.in_place);
            }
        }
    }
    // 194 non-test 7-smooth n <= 4096 (n = 1 included) x 4, and the 70 of them in [2, 512] x 3
    // radix orders x 32 option sets.
    EXPECT_EQ(plans, 7496u);
    EXPECT_EQ(failed, 0u) << "the first: " << first;
}

// ---- Tree well-formedness --------------------------------------------------------------------

TEST(Validate, RejectsMalformedTrees)
{
    // Well-formed trees of every kind, the controls.
    for (const char *s : {
             "codelet 16",
             "direct 1",
             "direct 63",
             "stockham 1024 dit [16 16 4]",
             "stockham 64 dif [4 16] (direct 16)",
             "stockham 64 dit [16 4] (direct 16)",
             "stockham 44 dit [11 4]",
             "stockham 44 dif [4 11]",
             "stockham 88 dit [8 11]",
             "gt 35 scratch (codelet 5) (codelet 7)",
             "gt 70 direct (codelet 7) (direct 10)",
             "gt 42 rotated (codelet 2) (codelet 3) (codelet 7)",
             "gt 768 scratch (codelet 3) (stockham 256 dit [16 16])",
             "rader 43 a M=42 (direct 42) (direct 42)",
             "rader 89 a M=88 fuse (stockham 88 dit [8 11]) (stockham 88 dit [8 11])",
             "rader 89 b M=175 (stockham 175 dit [7 5 5]) (stockham 175 dit [7 5 5])",
             "rader 89 b M=256 K=8 (stockham 256 dit [16 16]) (stockham 256 dit [16 16])",
             "stockham 178 dit [89 2] (rader 89 a M=88 (stockham 88 dit [11 8]) "
             "(stockham 88 dit [11 8]))",
             // Two different transforms of one convolution (tree_test.cpp, uneven179).
             "rader 179 a M=178 K=8 (stockham 178 dit [89 2] (rader 89 a M=88 K=7 "
             "(stockham 88 dit [11 8]) (stockham 88 dit [11 8]))) (stockham 178 dit [89 2] "
             "(rader 89 b M=175 K=8 (stockham 175 dit [7 5 5]) (stockham 175 dit [7 5 5])))",
             "bluestein 1031 M=2100 K=12 (stockham 2100 dit [7 5 5 4 3]) "
             "(stockham 2100 dit [7 5 5 4 3])",
             "bluestein 1 M=1 (direct 1) (direct 1)",
             // One child per pass: a twiddled pass that is not the default, with the defaults of
             // the others written out.
             "stockham 178 dit [2 89] (codelet 2) (rader 89 a M=88 (stockham 88 dit [11 8]) "
             "(stockham 88 dit [11 8]))",
             "stockham 178 dif [89 2] (rader 89 a M=88 (stockham 88 dit [11 8]) "
             "(stockham 88 dit [11 8])) (codelet 2)",
             "stockham 44 dit [11 4] (direct 11) (direct 4)",
             "stockham 1024 dit [16 16 4] (codelet 16) (stockham 16 dit [4 4]) (codelet 4)",
             "rader 89 a M=88 fuse (stockham 88 dit [8 11]) (stockham 88 dit [4 2 11] (codelet 4) "
             "(codelet 2) (rader 11 a M=10 (direct 10) (direct 10)))",
             "adapter 1024 in_place_by_copy (stockham 1024 dit [16 16 4])",
         }) {
        const tree t = from_text(s);
        require_non_test_tree(t);
        EXPECT_EQ(tree_violation(t), "") << s;
    }

    // Each malformed tree, and a word of the violation it must report first.
    const std::vector<std::pair<std::string, std::string>> cases = {
        {"stockham 1023 dit [16 16 4]", "multiply"},
        {"stockham 16 dit [16]", "two radices"},
        {"stockham 16 dit [1 16]", "below 2"},
        {"stockham 178 dit [89 2]", "needs a child"},
        {"stockham 178 dit [2 89] (rader 89 a M=88 (stockham 88 dit [11 8]) "
         "(stockham 88 dit [11 8]))",
         "above 64"},
        {"stockham 64 dit [4 16] (direct 16)", "twiddle-free pass"},
        {"stockham 64 dif [16 4] (direct 16)", "twiddle-free pass"},
        {"stockham 44 dit [11 4] (direct 11)", "default"},
        {"stockham 64 dit [16 4] (codelet 16)", "default"},
        {"stockham 64 dit [16 4] (direct 16) (direct 16)", "at most one child"},
        {"stockham 64 dit [16 4] (codelet 16) (codelet 4)", "every twiddled pass is the default"},
        {"stockham 64 dit [16 4] (direct 16) (codelet 4)", "every twiddled pass is the default"},
        {"stockham 64 dif [4 16] (codelet 4) (direct 16)", "every twiddled pass is the default"},
        {"stockham 44 dif [11 4] (direct 11) (direct 4)", "every twiddled pass is the default"},
        {"stockham 1024 dit [16 16 4] (codelet 16) (direct 16)", "2 children for 3 passes"},
        {"stockham 178 dit [2 89] (rader 89 a M=88 (stockham 88 dit [11 8]) "
         "(stockham 88 dit [11 8])) (codelet 2)",
         "child 1 has n = 89, but pass 1 has radix 2"},
        {"stockham 178 dit [2 89] (codelet 2) (direct 89)", "at most 64"},
        {"codelet 6", "2, 3, 4, 5, 7, 8 or 16"},
        {"codelet 16 (codelet 16)", "no children"},
        {"direct 65", "64"},
        {"direct 0", "n = 0"},
        {"gt 64 scratch (codelet 4) (codelet 16)", "coprime"},
        {"gt 35 scratch (codelet 5)", "two factors"},
        {"gt 36 scratch (codelet 4) (codelet 7)", "multiply"},
        {"gt 35 scratch (direct 1) (codelet 5) (codelet 7)", "factor"},
        {"rader 1023 a M=1022 (direct 1) (direct 1)", "odd prime"},
        {"rader 2 a M=1 (direct 1) (direct 1)", "odd prime"},
        {"rader 89 a M=89 (direct 1) (direct 1)", "p - 1"},
        {"rader 89 b M=168 (direct 1) (direct 1)", "7-smooth"},
        {"rader 89 b M=270 (direct 1) (direct 1)", "7-smooth"},
        {"rader 89 b M=176 (direct 1) (direct 1)", "7-smooth"},
        {"rader 89 a M=88 (stockham 88 dit [11 8])", "two children"},
        {"rader 89 a M=88 (stockham 88 dit [11 8]) (direct 63)", "M = 88"},
        {"rader 89 a M=88 fuse (stockham 88 dit [11 8]) (stockham 88 dit [11 8])", "fuse"},
        {"rader 89 a M=88 fuse (stockham 88 dit [8 11]) (stockham 88 dif [8 11])", "fuse"},
        {"rader 43 a M=42 fuse (direct 42) (direct 42)", "fuse"},
        {"rader 89 a M=88 fuse (stockham 88 dit [8 11]) (stockham 88 dit [4 2 11] (direct 4))",
         "fuse"},
        {"rader 89 a M=88 fuse (stockham 88 dit [8 11]) (stockham 88 dit [4 2 11] (direct 4) "
         "(codelet 2) (rader 11 a M=10 (direct 10) (direct 10)))",
         "fuse"},
        {"bluestein 1031 M=2058 (direct 1) (direct 1)", "7-smooth"},
        {"bluestein 1031 M=4116 (direct 1) (direct 1)", "7-smooth"},
        {"bluestein 1031 M=2062 (direct 1) (direct 1)", "7-smooth"},
        {"bluestein 1031 M=2100 (stockham 2100 dit [7 5 5 4 3])", "two children"},
        {"adapter 1024 to_scratch", "one child"},
        {"adapter 1023 to_scratch (stockham 1024 dit [16 16 4])", "child"},
        // A violation deep inside is found: 16 x 12 is not 256.
        {"gt 768 scratch (codelet 3) (stockham 256 dit [16 12])", "multiply"},
        {"direct 4294967296", "2^32 - 1"},
        {"bluestein 1031 M=4294967296 (direct 1) (direct 1)", "2^32 - 1"},
    };
    for (const auto &[s, word] : cases) {
        const tree t = from_text(s);
        require_non_test_tree(t);
        const std::string v = tree_violation(t);
        EXPECT_TRUE(contains(v, word)) << s << "\n  reported: " << v;
    }

    // Fields no text can hold: an out-of-range kind or enum, a field the kind does not use.
    std::vector<std::pair<tree, std::string>> built;
    tree t = codelet_node(16);
    t.kind = static_cast<candidate>(0);
    built.emplace_back(t, "unknown kind");
    t = codelet_node(16);
    t.kind = static_cast<candidate>(9);
    built.emplace_back(t, "unknown kind");
    t = codelet_node(16);
    t.m = 16;
    built.emplace_back(t, "not used");
    t = stockham_node({16, 16, 4}, split_order::dit);
    t.variant = gt_variant::rotated;
    built.emplace_back(t, "not used");
    t = stockham_node({16, 16, 4}, split_order::dit);
    t.order = static_cast<split_order>(2);
    built.emplace_back(t, "split order");
    t = from_text("bluestein 1031 M=2100 (stockham 2100 dit [7 5 5 4 3]) "
                  "(stockham 2100 dit [7 5 5 4 3])");
    t.fuse = true;
    built.emplace_back(t, "not used");
    t = gt_node(gt_variant::scratch, {codelet_node(5), codelet_node(7)});
    t.variant = static_cast<gt_variant>(3);
    built.emplace_back(t, "variant 3");
    t = adapter_node(adapter_kind::to_scratch, codelet_node(16));
    t.adapter = static_cast<adapter_kind>(2);
    built.emplace_back(t, "adapter kind 2");
    t = adapter_node(adapter_kind::to_scratch, codelet_node(16));
    t.children[0].kernel_depth = 4; // deep in a child
    built.emplace_back(t, "not used");
    for (const auto &[b, word] : built) {
        require_non_test_tree(b);
        const std::string v = tree_violation(b);
        EXPECT_TRUE(contains(v, word)) << "reported: " << v;
    }
}

// (iii): the plan's header against the tree, after the tree itself.
TEST(Validate, ChecksTheHeaderAgainstTheTree)
{
    fcp::prereg::require_non_test(1024);
    fcp::prereg::require_non_test(16);
    const tree t = from_text("stockham 1024 dit [16 16 4]");
    const format::plan fwd = plan(1024, false, false);
    const format::plan inv_ip = plan(1024, true, true);
    EXPECT_EQ(violation(t, fwd, false, false), "");
    EXPECT_EQ(violation(t, inv_ip, true, true), "");
    EXPECT_TRUE(contains(violation(t, fwd, true, false), "flags"));
    EXPECT_TRUE(contains(violation(t, fwd, false, true), "flags"));
    EXPECT_TRUE(contains(violation(t, inv_ip, false, true), "flags"));
    format::plan extra = fwd;
    extra.flags |= 1u << 2;
    EXPECT_TRUE(contains(violation(t, extra, false, false), "flags"));
    EXPECT_TRUE(contains(violation(codelet_node(16), fwd, false, false), "header"));
    // The tree is checked first.
    EXPECT_TRUE(contains(violation(from_text("stockham 1023 dit [16 16 4]"), fwd, false, false),
                         "multiply"));
    // An in-place-by-copy adapter at the root is for an IN_PLACE plan.
    const tree by_copy = adapter_node(adapter_kind::in_place_by_copy, t);
    EXPECT_EQ(violation(by_copy, plan(1024, false, true), false, true), "");
    EXPECT_TRUE(contains(violation(by_copy, fwd, false, false), "in_place_by_copy"));
    EXPECT_EQ(violation(adapter_node(adapter_kind::to_scratch, t), fwd, false, false), "");
}

} // namespace
