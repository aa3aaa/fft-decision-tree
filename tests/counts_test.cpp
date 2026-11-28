// The exact operation counts of M2 PR P8 (include/fcp/planner/counts.hpp): executed counts of the
// lowered code, trivial twiddle multiplies included (decision D4), checked against the generated
// codelets, hand counts of Stockham plans, hand-built plans of every other op, and, for the
// textbook convention, a radix-2 FFT run on a counting type.
//
// Lengths (docs/prereg.md section 2): the planned lengths are 1, 16, 256 and 1024, and the
// hand-built plans have n = 4, 33 and 72, all train or unlisted (require_non_test checks each). The
// textbook FFT runs every power of two in [4, 4096], test lengths among them, in one fixed
// aggregate case that uses no planner and prints nothing per length.
#include "fcp/fcp.h"
#include "fcp/planner.hpp"
#include "fcp/planner/counts.hpp"
#include "plan_runner.hpp"
#include "prereg_lengths.hpp"
#include "reference.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <map>
#include <numbers>
#include <regex>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::format;
using planner::codelet_counts;
using planner::op_count;
using planner::op_counts;

constexpr std::uint8_t kNone = 0;

// A path under the source tree, found from FCP_LENGTHS_TSV, which is
// <source>/results/prereg/lengths.tsv.
std::string source_file(const std::string &rel)
{
    const std::string tsv = FCP_LENGTHS_TSV;
    const std::string suffix = "results/prereg/lengths.tsv";
    if (tsv.size() < suffix.size() ||
        tsv.compare(tsv.size() - suffix.size(), suffix.size(), suffix) != 0) {
        throw std::logic_error("counts_test: FCP_LENGTHS_TSV does not end in " + suffix);
    }
    return tsv.substr(0, tsv.size() - suffix.size()) + rel;
}

// ---- Hand-built plans ----------------------------------------------------------------------

slot affine(std::uint8_t target, std::uint32_t off, std::uint32_t inner,
            std::array<std::uint32_t, kMaxDims> strides = {})
{
    slot s;
    s.kind = kSlotAffine;
    s.target = target;
    s.off = off;
    s.inner = inner;
    s.strides = strides;
    return s;
}

slot indexed(std::uint8_t target, std::uint8_t table, std::uint32_t inner)
{
    slot s = affine(target, 0, inner);
    s.kind = kSlotIndexed;
    s.index = table;
    return s;
}

// An op in canonical form: ndims is the number of counts given, each at least 2.
op make_op(std::uint8_t opcode, unsigned radix, std::uint8_t flags,
           const std::vector<std::uint32_t> &counts, const slot &dst, const slot &src = {},
           const slot &aux = {})
{
    op o;
    o.opcode = opcode;
    o.radix = static_cast<std::uint8_t>(radix);
    o.op_flags = flags;
    o.ndims = static_cast<std::uint8_t>(counts.size());
    for (std::size_t d = 0; d < counts.size(); ++d) {
        o.counts[d] = counts[d];
    }
    o.dst = dst;
    o.src = src;
    o.aux = aux;
    return o;
}

// IN, OUT and SCRATCH buffers of the given lengths, laid out one after another.
plan make_plan(std::uint32_t n, bool inverse, const std::vector<std::uint32_t> &scratch)
{
    plan p;
    p.n = n;
    p.flags = inverse ? kFlagInverse : 0u;
    p.buffers.push_back({kBufIn, n, 0});
    p.buffers.push_back({kBufOut, n, 0});
    for (std::uint32_t len : scratch) {
        p.buffers.push_back({kBufScratch, len, p.work_elems});
        p.work_elems += len;
    }
    return p;
}

std::uint8_t add_complex(plan &p, std::size_t len)
{
    table t;
    t.kind = kTabComplex;
    for (std::size_t i = 0; i < len; ++i) {
        t.re.push_back(0.5 + static_cast<double>(i));
        t.im.push_back(-0.25 * static_cast<double>(i));
    }
    p.tables.push_back(std::move(t));
    return static_cast<std::uint8_t>(p.tables.size() - 1);
}

std::uint8_t add_perm(plan &p, std::vector<std::uint32_t> entries)
{
    table t;
    t.kind = kTabIndexU32;
    t.flags = kTabPerm;
    t.bound = static_cast<std::uint32_t>(entries.size());
    t.entries = std::move(entries);
    p.tables.push_back(std::move(t));
    return static_cast<std::uint8_t>(p.tables.size() - 1);
}

fcp_status load_status(const plan &p)
{
    return test::loaded_plan(serialize(p)).status();
}

// ---- Counts.TableMatchesGenerator ----------------------------------------------------------

TEST(Counts, TableMatchesGenerator)
{
    // The rows: format.md section 3's seven fixed radices, each untwiddled, TW_IN and TW_OUT,
    // forward then inverse, in that order.
    const std::vector<unsigned> radices = {2, 3, 4, 5, 7, 8, 16};
    const std::array<std::uint8_t, 3> tws = {kNone, kDftTwIn, kDftTwOut};
    const auto rows = planner::codelet_table();
    ASSERT_EQ(rows.size(), radices.size() * tws.size() * 2);
    std::size_t i = 0;
    for (unsigned r : radices) {
        for (std::uint8_t tw : tws) {
            for (bool inv : {false, true}) {
                EXPECT_EQ(rows[i].radix, r) << "row " << i;
                EXPECT_EQ(rows[i].tw, tw) << "row " << i;
                EXPECT_EQ(rows[i].inverse, inv) << "row " << i;
                EXPECT_EQ(codelet_counts(r, tw, inv), rows[i].per_invocation) << "row " << i;
                ++i;
            }
        }
    }

    // Every function of core/codelets/codelets.c opens with the generator's comment stating its
    // counts, which gen_codelets.py --check keeps byte for byte what the generator writes. Each
    // row must be stated twice, out of place and in place, with the row's counts.
    const std::string path = source_file("core/codelets/codelets.c");
    std::ifstream in(path);
    ASSERT_TRUE(in) << "cannot read " << path;
    const std::regex head(R"(/\* r = (\d+), (forward|inverse), twiddles (none|in|out))"
                          R"((, in place \(DST and SRC are the same slot\))?: )"
                          R"((\d+) add, (\d+) mul, (\d+) fma\. \*/)");
    std::map<std::tuple<unsigned, std::uint8_t, bool>, unsigned> forms; // bit 0 out of, 1 in place
    std::size_t functions = 0;
    std::string line;
    while (std::getline(in, line)) {
        if (line.rfind("/* r = ", 0) != 0) {
            continue;
        }
        std::smatch m;
        if (!std::regex_match(line, m, head)) {
            ADD_FAILURE() << "a codelet comment of another form: " << line;
            continue;
        }
        const unsigned r = static_cast<unsigned>(std::stoul(m[1].str()));
        const bool inv = m[2].str() == "inverse";
        const std::uint8_t tw = m[3].str() == "none" ? kNone
                                : m[3].str() == "in" ? kDftTwIn
                                                     : kDftTwOut;
        const bool ip = m[4].matched;
        std::string sig;
        std::getline(in, sig);
        EXPECT_EQ(sig, "static void fcp_dft" + m[1].str() + (inv ? "_inv_" : "_fwd_") + m[3].str() +
                           (ip ? "_ip" : "") + "(const fcp_dft_run *run)");
        const op_count stated{std::stoull(m[5].str()), std::stoull(m[6].str()),
                              std::stoull(m[7].str())};
        EXPECT_EQ(codelet_counts(r, tw, inv), stated) << line;
        unsigned &seen = forms[{r, tw, inv}];
        EXPECT_EQ(seen & (ip ? 2u : 1u), 0u) << "stated twice: " << line;
        seen |= ip ? 2u : 1u;
        ++functions;
    }
    EXPECT_EQ(functions, 2 * rows.size());
    EXPECT_EQ(forms.size(), rows.size());
    for (const planner::codelet_count &row : rows) {
        const unsigned seen = forms[std::make_tuple(row.radix, row.tw, row.inverse)];
        EXPECT_EQ(seen, 3u) << "r = " << row.radix << ", tw " << unsigned{row.tw} << ", inverse "
                            << row.inverse;
    }
}

// ---- Counts.StockhamHandCounts -------------------------------------------------------------

TEST(Counts, StockhamHandCounts)
{
    // Per invocation, from planner/codelet_counts.inc (add, mul, fma), the same both directions:
    //   r = 16 untwiddled (136, 16, 8); r = 16 TW_IN or TW_OUT (136, 48, 40);
    //   r = 4 untwiddled (16, 0, 0); r = 4 TW_IN or TW_OUT (16, 8, 8).
    // A pass of radix r over (l, m) is l*m invocations (stockham.cpp). DIT twiddles the inputs
    // of every pass but the first and DIF the outputs of every pass but the last, trivial
    // twiddles (w^0 = 1 for j = 0 or k = 0) multiplied like the rest.
    //   N = 16, radices {16}: one untwiddled invocation, (136, 16, 8).
    //   N = 256, {16, 16}: DIT 16 x (136, 16, 8) + 16 x (136, 48, 40)
    //     = (2176, 256, 128) + (2176, 768, 640) = (4352, 1024, 768); DIF the same two terms.
    //   N = 1024, {16, 16, 4}: DIT 64 x (136, 16, 8) + 64 x (136, 48, 40) + 256 x (16, 8, 8)
    //     = (8704, 1024, 512) + (8704, 3072, 2560) + (4096, 2048, 2048) = (21504, 6144, 5120);
    //     DIF 64 x (136, 48, 40) + 64 x (136, 48, 40) + 256 x (16, 0, 0)
    //     = (8704, 3072, 2560) + (8704, 3072, 2560) + (4096, 0, 0) = (21504, 6144, 5120).
    const op_count r16{136, 16, 8};
    const op_count r16tw{136, 48, 40};
    const op_count r4{16, 0, 0};
    const op_count r4tw{16, 8, 8};
    struct hand {
        std::uint64_t n;
        std::vector<op_count> dit; // per op, in order
        std::vector<op_count> dif;
        op_count total;
    };
    const std::vector<hand> cases = {
        {16, {r16}, {r16}, {136, 16, 8}},
        {256,
         {op_count{2176, 256, 128}, op_count{2176, 768, 640}},
         {op_count{2176, 768, 640}, op_count{2176, 256, 128}},
         {4352, 1024, 768}},
        {1024,
         {op_count{8704, 1024, 512}, op_count{8704, 3072, 2560}, op_count{4096, 2048, 2048}},
         {op_count{8704, 3072, 2560}, op_count{8704, 3072, 2560}, op_count{4096, 0, 0}},
         {21504, 6144, 5120}},
    };
    // The terms above are the table's rows times the invocation counts.
    for (bool inv : {false, true}) {
        EXPECT_EQ(codelet_counts(16, kNone, inv), r16);
        EXPECT_EQ(codelet_counts(16, kDftTwIn, inv), r16tw);
        EXPECT_EQ(codelet_counts(16, kDftTwOut, inv), r16tw);
        EXPECT_EQ(codelet_counts(4, kNone, inv), r4);
        EXPECT_EQ(codelet_counts(4, kDftTwIn, inv), r4tw);
        EXPECT_EQ(codelet_counts(4, kDftTwOut, inv), r4tw);
    }
    EXPECT_EQ(cases[1].dit[1], 16 * r16tw);
    EXPECT_EQ(cases[2].dit[2], 256 * r4tw);
    EXPECT_EQ(cases[2].dif[2], 256 * r4);

    for (const hand &h : cases) {
        prereg::require_non_test(h.n);
        for (bool inv : {false, true}) {
            for (bool in_place : {false, true}) {
                const std::string what = "n = " + std::to_string(h.n) + (inv ? " inverse" : "") +
                                         (in_place ? " in place" : "");
                // M1's plan: DIT over greedy_desc, the odd last pass in place.
                const plan p = planner::plan(h.n, inv, in_place);
                ASSERT_EQ(p.ops.size(), h.dit.size()) << what;
                for (std::size_t k = 0; k < p.ops.size(); ++k) {
                    EXPECT_EQ(op_counts(p.ops[k], inv), h.dit[k]) << what << ", op " << k;
                }
                EXPECT_EQ(op_counts(p), h.total) << what;
                planner::stockham_options opt;
                opt.inverse = inv;
                opt.in_place = in_place;
                opt.tw = planner::twiddles::dif;
                const plan q = planner::stockham(h.n, planner::greedy_desc(h.n), opt);
                ASSERT_EQ(q.ops.size(), h.dif.size()) << what << " DIF";
                for (std::size_t k = 0; k < q.ops.size(); ++k) {
                    EXPECT_EQ(op_counts(q.ops[k], inv), h.dif[k]) << what << " DIF, op " << k;
                }
                EXPECT_EQ(op_counts(q), h.total) << what << " DIF";
                // With IN_PLACE and an odd number of passes, ending with a COPY adds nothing.
                opt.tw = planner::twiddles::dit;
                opt.odd = planner::odd_last::copy;
                EXPECT_EQ(op_counts(planner::stockham(h.n, planner::greedy_desc(h.n), opt)),
                          h.total)
                    << what << " ending in a COPY";
            }
        }
    }

    // The textbook comparison (docs/plan.md, the appendix on exact counts): the untwiddled r = 4
    // and r = 8 codelets execute 16 and 56 real operations, no fma among them, which is the
    // exact radix-2 count 5N log2 N - 10N + 16 at N = 4 and 8. They are read off the table, not
    // by planning N = 8 (a test length).
    for (bool inv : {false, true}) {
        EXPECT_EQ(codelet_counts(4, kNone, inv), (op_count{16, 0, 0}));
        EXPECT_EQ(codelet_counts(8, kNone, inv), (op_count{52, 4, 0}));
        EXPECT_EQ(planner::objective(codelet_counts(4, kNone, inv)), 16u);
        EXPECT_EQ(planner::objective(codelet_counts(8, kNone, inv)), 56u);
    }
}

// ---- Counts.GenericAndElementwiseOps -------------------------------------------------------

TEST(Counts, GenericAndElementwiseOps)
{
    // GENERIC DFTs, n = 33 = 3 x 11: an r = 11 pass with 3 invocations, then an r = 3 pass with
    // 11. exec_generic does 4r^2 mul and 4r^2 add per invocation: 3 x (484, 484, 0) +
    // 11 x (36, 36, 0) = (1452, 1452, 0) + (396, 396, 0) = (1848, 1848, 0), with the roots' 1s
    // multiplied like any other value.
    prereg::require_non_test(33);
    for (bool inv : {false, true}) {
        plan p = make_plan(33, inv, {33});
        const std::uint8_t roots11 = add_complex(p, 11);
        const std::uint8_t roots3 = add_complex(p, 3);
        p.ops.push_back(make_op(kOpDft, 11, kDftGeneric, {3}, affine(2, 0, 3, {1}),
                                affine(kInId, 0, 3, {1}), affine(roots11, 0, 1)));
        p.ops.push_back(make_op(kOpDft, 3, kDftGeneric, {11}, affine(kOutId, 0, 11, {1}),
                                affine(2, 0, 1, {3}), affine(roots3, 0, 1)));
        ASSERT_EQ(load_status(p), FCP_OK);
        EXPECT_EQ(planner::per_invocation(p.ops[0], inv), (op_count{484, 484, 0}));
        EXPECT_EQ(planner::per_invocation(p.ops[1], inv), (op_count{36, 36, 0}));
        EXPECT_EQ(op_counts(p.ops[0], inv), (op_count{1452, 1452, 0}));
        EXPECT_EQ(op_counts(p.ops[1], inv), (op_count{396, 396, 0}));
        EXPECT_EQ(op_counts(p), (op_count{1848, 1848, 0}));
    }

    // A fixed radix run as GENERIC costs the direct sum, not the codelet: Stockham's generic
    // pass at N = 16 is one GENERIC r = 16 invocation, 4 x 256 = (1024, 1024, 0), against the
    // codelet's (136, 16, 8).
    prereg::require_non_test(16);
    {
        planner::stockham_options opt;
        opt.generic_pass = true;
        const std::vector<unsigned> radices = {16};
        const plan p = planner::stockham(16, radices, opt);
        ASSERT_EQ(p.ops.size(), 1u);
        ASSERT_EQ(p.ops[0].op_flags, kDftGeneric);
        EXPECT_EQ(op_counts(p), (op_count{1024, 1024, 0}));
    }

    // The element-wise ops, n = 4 (unlisted), SCRATCH S2 of 4 elements and S3 of 1:
    //   ZERO S3                                  nothing
    //   CMUL S2 = IN x T, loops (2, 2)           4 x (2 add, 4 mul) = (8, 16, 0)
    //   SUM S3 = S2[0] + ... + S2[3]             2 x 4 add = (8, 0, 0)
    //   ADDB OUT[j] = S2[j] + S3, r = 4          2 x 4 add = (8, 0, 0)
    //   COPY OUT = S2, loop 4                    nothing
    // In all (24, 16, 0).
    prereg::require_non_test(4);
    {
        plan p = make_plan(4, false, {4, 1});
        const std::uint8_t t = add_complex(p, 4);
        p.ops.push_back(make_op(kOpZero, 1, 0, {}, affine(3, 0, 0)));
        p.ops.push_back(make_op(kOpCmul, 1, 0, {2, 2}, affine(2, 0, 0, {1, 2}),
                                affine(kInId, 0, 0, {1, 2}), affine(t, 0, 0, {1, 2})));
        p.ops.push_back(make_op(kOpSum, 4, 0, {}, affine(3, 0, 0), affine(2, 0, 1)));
        p.ops.push_back(
            make_op(kOpAddb, 4, 0, {}, affine(kOutId, 0, 1), affine(2, 0, 1), affine(3, 0, 0)));
        p.ops.push_back(
            make_op(kOpCopy, 1, 0, {4}, affine(kOutId, 0, 0, {1}), affine(2, 0, 0, {1})));
        ASSERT_EQ(load_status(p), FCP_OK);
        const std::vector<op_count> per = {{0, 0, 0}, {2, 4, 0}, {8, 0, 0}, {8, 0, 0}, {0, 0, 0}};
        const std::vector<op_count> each = {{0, 0, 0}, {8, 16, 0}, {8, 0, 0}, {8, 0, 0}, {0, 0, 0}};
        for (std::size_t k = 0; k < p.ops.size(); ++k) {
            EXPECT_EQ(planner::per_invocation(p.ops[k], false), per[k]) << "op " << k;
            EXPECT_EQ(op_counts(p.ops[k], false), each[k]) << "op " << k;
        }
        EXPECT_EQ(op_counts(p), (op_count{24, 16, 0}));
    }

    // An op with all four loops: CMUL OUT = IN x T at n = 72 (train) over loops (2, 3, 4, 3),
    // strides (1, 2, 6, 24), 72 x (2 add, 4 mul) = (144, 288, 0). Leaving out any one loop count
    // would give 24, 18 or 36 invocations instead.
    prereg::require_non_test(72);
    {
        plan p = make_plan(72, false, {});
        const std::uint8_t t = add_complex(p, 72);
        p.ops.push_back(make_op(kOpCmul, 1, 0, {2, 3, 4, 3}, affine(kOutId, 0, 0, {1, 2, 6, 24}),
                                affine(kInId, 0, 0, {1, 2, 6, 24}),
                                affine(t, 0, 0, {1, 2, 6, 24})));
        ASSERT_EQ(load_status(p), FCP_OK);
        EXPECT_EQ(op_counts(p.ops[0], false), (op_count{144, 288, 0}));
        EXPECT_EQ(op_counts(p), (op_count{144, 288, 0}));
    }

    // Codelets behind INDEXED slots, which the executor stages: the same codelet runs, so the
    // same counts. n = 4, inverse: an untwiddled r = 4 DFT gathering IN through a PERM table,
    // then a TW_IN one scattering to OUT through it: (16, 0, 0) + (16, 8, 8) = (32, 8, 8).
    {
        plan p = make_plan(4, true, {4});
        const std::uint8_t perm = add_perm(p, {0, 2, 1, 3});
        const std::uint8_t tw = add_complex(p, 4);
        p.ops.push_back(make_op(kOpDft, 4, 0, {}, affine(2, 0, 1), indexed(kInId, perm, 1)));
        p.ops.push_back(make_op(kOpDft, 4, kDftTwIn, {}, indexed(kOutId, perm, 1), affine(2, 0, 1),
                                affine(tw, 0, 1)));
        ASSERT_EQ(load_status(p), FCP_OK);
        EXPECT_EQ(op_counts(p.ops[0], true), (op_count{16, 0, 0}));
        EXPECT_EQ(op_counts(p.ops[1], true), (op_count{16, 8, 8}));
        EXPECT_EQ(op_counts(p), (op_count{32, 8, 8}));
    }

    // N = 1 is one COPY (unlisted), and an empty plan executes nothing.
    prereg::require_non_test(1);
    EXPECT_EQ(op_counts(planner::plan(1, false, false)), (op_count{0, 0, 0}));
    EXPECT_EQ(op_counts(plan{}), (op_count{0, 0, 0}));

    // The objective (D4) weighs an fma twice.
    EXPECT_EQ(planner::objective(op_count{136, 48, 40}), 264u);
    EXPECT_EQ(planner::objective(op_count{1848, 1848, 0}), 3696u);
}

// ---- Counts.RefusesWhatO1RejectsAndOverflow -------------------------------------------------

TEST(Counts, RefusesWhatO1RejectsAndOverflow)
{
    // (opcode, radix, op_flags) that fcp_load's rule O1 rejects: no executed count exists.
    const std::vector<std::tuple<std::uint8_t, unsigned, std::uint8_t>> bad = {
        {0, 1, 0},
        {7, 1, 0},
        {kOpDft, 6, 0},                      // no codelet of radix 6
        {kOpDft, 9, kDftTwIn},               // nor of 9
        {kOpDft, 1, 0},                      // nor of 1
        {kOpDft, 4, kDftTwIn | kDftTwOut},   // both twiddle bits
        {kOpDft, 4, kDftGeneric | kDftTwIn}, // GENERIC takes no twiddles
        {kOpDft, 1, kDftGeneric},            // GENERIC r in [2, 64]
        {kOpDft, 65, kDftGeneric},           //
        {kOpDft, 4, 8},                      // an undefined flag
        {kOpCmul, 2, 0},                     // CMUL, COPY and ZERO have r = 1
        {kOpCmul, 1, 1},                     // and no flags
        {kOpCopy, 0, 0},                     //
        {kOpZero, 2, 0},                     //
        {kOpSum, 1, 0},                      // SUM r in [2, 64]
        {kOpSum, 65, 0},                     //
        {kOpSum, 4, 1},                      //
        {kOpAddb, 0, 0},                     // ADDB r in [1, 64]
        {kOpAddb, 65, 0},                    //
    };
    for (const auto &[opcode, radix, flags] : bad) {
        const op o = make_op(opcode, radix, flags, {}, affine(kOutId, 0, 0));
        EXPECT_THROW(planner::per_invocation(o, false), std::invalid_argument)
            << "opcode " << unsigned{opcode} << ", r " << radix << ", flags " << unsigned{flags};
    }
    // The edges O1 accepts.
    EXPECT_EQ(planner::per_invocation(make_op(kOpDft, 2, kDftGeneric, {}, {}), false),
              (op_count{16, 16, 0}));
    EXPECT_EQ(planner::per_invocation(make_op(kOpDft, 64, kDftGeneric, {}, {}), false),
              (op_count{16384, 16384, 0}));
    EXPECT_EQ(planner::per_invocation(make_op(kOpSum, 2, 0, {}, {}), false), (op_count{4, 0, 0}));
    EXPECT_EQ(planner::per_invocation(make_op(kOpSum, 64, 0, {}, {}), false),
              (op_count{128, 0, 0}));
    EXPECT_EQ(planner::per_invocation(make_op(kOpAddb, 1, 0, {}, {}), false), (op_count{2, 0, 0}));
    EXPECT_EQ(planner::per_invocation(make_op(kOpAddb, 64, 0, {}, {}), false),
              (op_count{128, 0, 0}));
    EXPECT_THROW(codelet_counts(6, kNone, false), std::invalid_argument);
    EXPECT_THROW(codelet_counts(4, kDftTwIn | kDftTwOut, false), std::invalid_argument);

    // Past 2^64 - 1. COPY over loops (2^28)^4: the loop product passes it. GENERIC r = 64 over
    // (2^28)^2: its 2^56 invocations fit (CMUL over the same loops counts (2^57, 2^58, 0)), but
    // times its 2^14 add and 2^14 mul per invocation they pass it, so only the last product
    // throws. Then the sums and the objective.
    const std::uint32_t big = 1u << 28;
    EXPECT_THROW(op_counts(make_op(kOpCopy, 1, 0, {big, big, big, big}, {}), false),
                 std::overflow_error);
    EXPECT_EQ(op_counts(make_op(kOpCmul, 1, 0, {big, big}, {}), false),
              (op_count{std::uint64_t{1} << 57, std::uint64_t{1} << 58, 0}));
    EXPECT_THROW(op_counts(make_op(kOpDft, 64, kDftGeneric, {big, big}, {}), false),
                 std::overflow_error);
    const std::uint64_t max = std::numeric_limits<std::uint64_t>::max();
    EXPECT_THROW((op_count{max, 0, 0} + op_count{1, 0, 0}), std::overflow_error);
    EXPECT_THROW((op_count{0, 0, max} + op_count{0, 0, 1}), std::overflow_error);
    EXPECT_THROW((2 * op_count{0, max / 2 + 1, 0}), std::overflow_error);
    EXPECT_THROW(planner::objective(op_count{0, 0, max / 2 + 1}), std::overflow_error);
    EXPECT_THROW(planner::objective(op_count{max, 1, 0}), std::overflow_error);
    EXPECT_EQ(planner::objective(op_count{max - 2, 0, 1}), max);
    EXPECT_EQ((op_count{1, 2, 3} + op_count{10, 20, 30}), (op_count{11, 22, 33}));
    EXPECT_EQ((3 * op_count{1, 2, 3}), (op_count{3, 6, 9}));
    EXPECT_EQ((0 * op_count{max, max, max}), (op_count{0, 0, 0}));
}

// ---- Counts.TextbookRadix2OnACountingType --------------------------------------------------

// The real operations done on `counted` values so far. The cases of this binary run one at a
// time, so one tally serves.
struct tally {
    std::uint64_t add = 0;
    std::uint64_t mul = 0;
};
tally g_tally;

// A real number that counts the additions and multiplications done on it. A negation is a sign
// flip, not counted, as in the codelets.
struct counted {
    double v = 0.0;
};
counted operator+(counted a, counted b)
{
    ++g_tally.add;
    return {a.v + b.v};
}
counted operator-(counted a, counted b)
{
    ++g_tally.add;
    return {a.v - b.v};
}
counted operator*(counted a, counted b)
{
    ++g_tally.mul;
    return {a.v * b.v};
}
counted operator-(counted a)
{
    return {-a.v};
}

struct cnum {
    counted re;
    counted im;
};

enum class textbook : std::uint8_t {
    pm1_pmi,      // skips the multiplies by 1 and -i only
    eighth_roots, // also multiplies by (+-1 - i)/sqrt(2) in 2 add and 2 mul
};

// x * w_m^k, w_m = exp(-2 pi i / m), for 0 <= k < m/2: forward, so the only trivial factors are
// w^0 = 1, w^(m/4) = -i and the eighth roots w^(m/8) = (1 - i)/sqrt 2, w^(3m/8) = (-1 - i)/sqrt 2.
cnum twiddle(const cnum &x, std::uint64_t k, std::uint64_t m, textbook t)
{
    if (k == 0) {
        return x;
    }
    if (4 * k == m) { // (a + ib)(-i) = b - ia
        return {x.im, -x.re};
    }
    if (t == textbook::eighth_roots && (8 * k == m || 8 * k == 3 * m)) {
        const counted c{std::numbers::sqrt2 / 2};
        const counted s = x.re + x.im; // a + b
        const counted d = x.im - x.re; // b - a
        if (8 * k == m) {              // (a + ib)(1 - i) = (a + b) + i(b - a)
            return {s * c, d * c};
        }
        return {d * c, -(s * c)}; // (a + ib)(-1 - i) = (b - a) - i(a + b)
    }
    const double angle = -2.0 * std::numbers::pi * static_cast<double>(k) / static_cast<double>(m);
    const counted wr{std::cos(angle)};
    const counted wi{std::sin(angle)};
    return {x.re * wr - x.im * wi, x.re * wi + x.im * wr};
}

// The iterative radix-2 decimation-in-time FFT of the textbooks, forward, for n a power of two:
// a bit-reversal permutation (data movement), then log2 n stages of n/2 butterflies.
std::vector<cnum> textbook_fft(std::vector<cnum> x, textbook t)
{
    const std::size_t n = x.size();
    for (std::size_t i = 1, j = 0; i < n; ++i) {
        std::size_t bit = n >> 1;
        for (; (j & bit) != 0; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            std::swap(x[i], x[j]);
        }
    }
    for (std::size_t m = 2; m <= n; m *= 2) {
        for (std::size_t base = 0; base < n; base += m) {
            for (std::size_t k = 0; k < m / 2; ++k) {
                const cnum u = x[base + k];
                const cnum v = twiddle(x[base + k + m / 2], k, m, t);
                x[base + k] = {u.re + v.re, u.im + v.im};
                x[base + k + m / 2] = {u.re - v.re, u.im - v.im};
            }
        }
    }
    return x;
}

TEST(Counts, TextbookRadix2OnACountingType)
{
    // For n = 2^L >= 4: L stages of n/2 butterflies of 4 add each, 2nL add. Stage m (m = 4, ...,
    // n) has n/m groups of m/2 twiddles w_m^k; k = 0 and k = m/4 are free; for m >= 8, k = m/8
    // and 3m/8 are the eighth roots, so there are E = sum over m >= 8 of 2n/m = n/2 - 2 of them,
    // and the rest, G = sum over m >= 8 of n/m (m/2 - 4) = (L - 4) n/2 + 4, are general
    // multiplies of 4 mul and 2 add.
    //   pm1_pmi (eighth roots as general multiplies): add 2nL + 2(G + E), mul 4(G + E),
    //     in all 5nL - 9n + 12;
    //   eighth_roots (2 add and 2 mul each): add 2nL + 2G + 2E = 2nL + (L - 3)n + 4,
    //     mul 4G + 2E = (2L - 7)n + 12, in all 5nL - 10n + 16, the exact radix-2 count of
    //     docs/plan.md's appendix (56 at n = 8, against the report's 120).
    // The counts do not depend on the data. So that they are counts of a DFT, the counting FFT
    // is also held to the accuracy check of docs/prereg.md section 4 on each of its runs: the four
    // pre-registered inputs, the naive double-double DFT, and 8*u*L with L = log2 n, D3's depth of
    // a length-n factorisation into single-op leaves. At n = 4 and 8 its eighth_roots counts are
    // those of the generated codelets of radix 4 and 8.
    std::vector<std::string> failures;
    std::size_t lengths = 0;
    for (std::int64_t n = 4; n <= 4096; n *= 2) {
        ++lengths;
        std::int64_t L = 0;
        while ((std::int64_t{1} << L) < n) {
            ++L;
        }
        const double bound = ref::error_bound(static_cast<unsigned>(L));
        const std::vector<ref::vec> inputs = ref::accuracy_inputs(static_cast<std::size_t>(n));
        const std::vector<ref::vec_dd> refs = ref::dft_naive_many(inputs, -1);
        const std::int64_t E = n / 2 - 2;
        const std::int64_t G = (L - 4) * n / 2 + 4;
        const std::array<std::pair<textbook, std::array<std::int64_t, 3>>, 2> modes = {{
            {textbook::pm1_pmi, {2 * n * L + 2 * (G + E), 4 * (G + E), 5 * n * L - 9 * n + 12}},
            {textbook::eighth_roots,
             {2 * n * L + (L - 3) * n + 4, (2 * L - 7) * n + 12, 5 * n * L - 10 * n + 16}},
        }};
        for (const auto &[mode, expect] : modes) {
            const char *name = mode == textbook::pm1_pmi ? "pm1_pmi" : "eighth_roots";
            tally got;
            for (std::size_t i = 0; i < inputs.size(); ++i) {
                const std::string what =
                    "n = " + std::to_string(n) + " " + name + " input " + std::to_string(i);
                std::vector<cnum> xc(inputs[i].re.size());
                for (std::size_t j = 0; j < xc.size(); ++j) {
                    xc[j] = {{inputs[i].re[j]}, {inputs[i].im[j]}};
                }
                g_tally = {};
                const std::vector<cnum> y = textbook_fft(xc, mode);
                got = g_tally;
                const auto add = static_cast<std::int64_t>(got.add);
                const auto mul = static_cast<std::int64_t>(got.mul);
                if (add != expect[0] || mul != expect[1] || add + mul != expect[2]) {
                    failures.push_back(
                        what + ": " + std::to_string(add) + " add, " + std::to_string(mul) +
                        " mul, expected " + std::to_string(expect[0]) + ", " +
                        std::to_string(expect[1]) + ", in all " + std::to_string(expect[2]));
                }
                ref::vec yv{std::vector<double>(y.size()), std::vector<double>(y.size())};
                for (std::size_t k = 0; k < y.size(); ++k) {
                    yv.re[k] = y[k].re.v;
                    yv.im[k] = y[k].im.v;
                }
                const double err = ref::rel_error(yv, refs[i]);
                if (!(err <= bound)) {
                    failures.push_back(what + ": relative error " + std::to_string(err) +
                                       " over the bound 8*u*" + std::to_string(L));
                }
            }
            if (mode == textbook::eighth_roots && (n == 4 || n == 8)) {
                const unsigned r = static_cast<unsigned>(n);
                for (bool inv : {false, true}) {
                    const op_count c = codelet_counts(r, kNone, inv);
                    if (c != op_count{got.add, got.mul, 0}) {
                        failures.push_back(
                            "the r = " + std::to_string(r) +
                            " codelet differs from the textbook FFT: " + std::to_string(c.add) +
                            " add, " + std::to_string(c.mul) + " mul, " + std::to_string(c.fma) +
                            " fma");
                    }
                }
            }
        }
    }
    EXPECT_EQ(lengths, 11u);
    std::string all;
    for (const std::string &f : failures) {
        all += "\n  " + f;
    }
    EXPECT_TRUE(failures.empty()) << failures.size() << " failures:" << all;
}

} // namespace
