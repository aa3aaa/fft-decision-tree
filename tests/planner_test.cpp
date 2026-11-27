// The C++ planner against the format's executable specification (tools/fmt_model.py and
// tools/lowerings/lower_stockham.py), and its own invariants.
#include "fcp/fcp.h"
#include "fcp/plan.hpp"
#include "fcp/planner.hpp"
#include "plan_runner.hpp"
#include "prereg_lengths.hpp"
#include "reference.hpp"
#include "rng.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <numeric>
#include <sstream>
#include <string>
#include <vector>

#ifndef FCP_PLANNER_CORPUS_DIR_DEFAULT
#define FCP_PLANNER_CORPUS_DIR_DEFAULT "planner-corpus"
#endif

namespace {

using namespace fcp;
using fcp::planner::stockham_options;

// The lengths a case uses on its own are never test lengths (docs/prereg.md section 2): each such
// case passes its lengths through this first. The aggregate cases (the corpus, every 7-smooth n,
// every root of n <= 512) do not.
void require_non_test(std::initializer_list<std::uint64_t> ns)
{
    for (std::uint64_t n : ns) {
        fcp::prereg::require_non_test(n);
    }
}

std::string corpus_dir()
{
    const char *d = std::getenv("FCP_PLANNER_CORPUS_DIR");
    return d != nullptr ? d : FCP_PLANNER_CORPUS_DIR_DEFAULT;
}

std::vector<std::uint8_t> read_file(const std::string &path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        throw std::runtime_error("cannot open " + path);
    }
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

struct corpus_case {
    std::string name;
    std::uint64_t n;
    std::vector<unsigned> radices;
    stockham_options opt;
};

std::vector<corpus_case> read_index()
{
    std::ifstream f(corpus_dir() + "/index.tsv");
    if (!f) {
        throw std::runtime_error("no planner corpus in " + corpus_dir() +
                                 " (ctest runs tools/planner_corpus.py first)");
    }
    std::vector<corpus_case> out;
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        corpus_case c;
        std::string radices;
        std::string tw;
        std::string odd;
        int inverse = 0;
        int in_place = 0;
        int generic = 0;
        if (!(in >> c.name >> c.n >> radices >> inverse >> in_place >> tw >> odd >> generic)) {
            throw std::runtime_error("bad index line: " + line);
        }
        if (radices != "-") {
            std::istringstream rs(radices);
            std::string r;
            while (std::getline(rs, r, ',')) {
                c.radices.push_back(static_cast<unsigned>(std::stoul(r)));
            }
        }
        c.opt.inverse = inverse != 0;
        c.opt.in_place = in_place != 0;
        c.opt.tw = tw == "out" ? planner::twiddles::dif : planner::twiddles::dit;
        c.opt.odd = odd == "copy" ? planner::odd_last::copy : planner::odd_last::in_place;
        c.opt.generic_pass = generic != 0;
        out.push_back(std::move(c));
    }
    return out;
}

// The byte ranges of a blob that hold COMPLEX table data, from its parsed form.
std::vector<std::pair<std::size_t, std::size_t>> complex_ranges(const format::plan &p)
{
    std::size_t at = format::kHeaderSize + format::kBufferEntrySize * p.buffers.size() +
                     format::kTableEntrySize * p.tables.size() +
                     format::kOpRecordSize * p.ops.size();
    std::vector<std::pair<std::size_t, std::size_t>> out;
    for (const format::table &t : p.tables) {
        std::size_t bytes = t.kind == format::kTabComplex ? 16 * t.re.size() : 4 * t.entries.size();
        bytes = (bytes + 7) & ~std::size_t{7};
        if (t.kind == format::kTabComplex) {
            out.emplace_back(at, at + bytes);
        }
        at += bytes;
    }
    return out;
}

// The C++ lowering writes the model's bytes for every corpus case: the same layout, ops, slots
// and buffers byte for byte, and the same twiddles to 4e-15. The two compute twiddles
// differently: the model takes cmath.exp of the rounded angle 2*pi*m/n, whose error grows with
// the angle (ulp(2*pi) is 8.9e-16, so up to about 2e-15 in the value), while the planner reduces
// the angle to an octant first (Omega.AgreesWithTheReference bounds it at 4u).
TEST(PlannerCorpus, StockhamMatchesTheModel)
{
    const std::vector<corpus_case> cases = read_index();
    ASSERT_GT(cases.size(), 4000u);
    std::size_t complex_values = 0;
    for (const corpus_case &c : cases) {
        SCOPED_TRACE(c.name);
        const std::vector<std::uint8_t> want = read_file(corpus_dir() + "/" + c.name + ".blob");
        const format::plan mine = planner::stockham(c.n, c.radices, c.opt);
        const std::vector<std::uint8_t> got = format::serialize(mine);
        ASSERT_EQ(got.size(), want.size());
        const format::plan theirs = format::parse(want);
        ASSERT_EQ(theirs.tables.size(), mine.tables.size());
        std::vector<bool> is_complex(got.size(), false);
        for (auto [lo, hi] : complex_ranges(mine)) {
            for (std::size_t k = lo; k < hi; ++k) {
                is_complex[k] = true;
            }
        }
        for (std::size_t k = 0; k < got.size(); ++k) {
            if (!is_complex[k]) {
                ASSERT_EQ(got[k], want[k]) << "byte " << k;
            }
        }
        for (std::size_t t = 0; t < mine.tables.size(); ++t) {
            const format::table &a = mine.tables[t];
            const format::table &b = theirs.tables[t];
            ASSERT_EQ(a.re.size(), b.re.size());
            for (std::size_t i = 0; i < a.re.size(); ++i) {
                ASSERT_LE(std::abs(a.re[i] - b.re[i]), 4e-15) << "table " << t << " entry " << i;
                ASSERT_LE(std::abs(a.im[i] - b.im[i]), 4e-15) << "table " << t << " entry " << i;
            }
            complex_values += a.re.size();
        }
    }
    EXPECT_GT(complex_values, 0u);
}

// parse inverts serialize on the model's bytes, so the C++ layout code reads what the
// specification writes, and every corpus plan loads in the core with the header's numbers.
TEST(PlannerCorpus, ParseSerializeRoundTripAndLoad)
{
    for (const corpus_case &c : read_index()) {
        SCOPED_TRACE(c.name);
        const std::vector<std::uint8_t> blob = read_file(corpus_dir() + "/" + c.name + ".blob");
        const format::plan p = format::parse(blob);
        ASSERT_EQ(format::serialize(p), blob);
        test::loaded_plan lp(blob);
        ASSERT_EQ(lp.status(), FCP_OK) << fcp_status_name(lp.status());
        EXPECT_EQ(fcp_plan_n(lp.get()), c.n);
        EXPECT_EQ(fcp_plan_flags(lp.get()), p.flags);
        EXPECT_GE(fcp_plan_work_elems(lp.get()), p.work_elems);
        EXPECT_NO_THROW(planner::check_innermost_stride(p));
    }
}

// docs/lowerings/stockham-ct.md section 7, recomputed from the plan the C++ lowering writes.
TEST(Stockham, ResourcesMatchTheClosedForms)
{
    for (std::uint64_t n = 2; n <= 4096; ++n) {
        if (!planner::is_smooth7(n)) {
            continue;
        }
        for (const auto &radices :
             {planner::greedy_desc(n), planner::greedy_asc(n), planner::primes_asc(n)}) {
            for (auto tw : {planner::twiddles::dit, planner::twiddles::dif}) {
                SCOPED_TRACE("n " + std::to_string(n) + " k " + std::to_string(radices.size()));
                stockham_options opt;
                opt.tw = tw;
                const format::plan p = planner::stockham(n, radices, opt);
                const std::size_t k = radices.size();
                EXPECT_EQ(p.ops.size(), k);
                EXPECT_EQ(p.work_elems, k >= 2 ? n : 0u);
                EXPECT_EQ(p.buffers.size(), k >= 2 ? 3u : 2u);
                EXPECT_EQ(p.tables.size(), k >= 2 ? 1u : 0u);
                // Twiddle entries: DIT sum_{p=2..k} L_p, DIF sum_{p=1..k-1} n / L_{p-1}.
                std::uint64_t want = 0;
                std::uint64_t L = 1;
                for (std::size_t q = 0; q < k; ++q) {
                    const std::uint64_t before = L;
                    L *= radices[q];
                    if (tw == planner::twiddles::dit && q >= 1) {
                        want += L;
                    }
                    if (tw == planner::twiddles::dif && q + 1 < k) {
                        want += n / before;
                    }
                }
                const std::uint64_t got = p.tables.empty() ? 0 : p.tables[0].re.size();
                EXPECT_EQ(got, want);
                EXPECT_LT(got, 2 * n);
                EXPECT_EQ(format::serialize(p).size(),
                          64 + 16 * p.buffers.size() + 24 * p.tables.size() + 128 * k + 16 * got);
            }
        }
    }
}

TEST(Stockham, InPlaceOddKChoosesInPlaceLastPassOrCopy)
{
    require_non_test({16});
    stockham_options opt;
    opt.in_place = true;
    const std::vector<unsigned> radices{4, 2, 2}; // k = 3
    const format::plan a = planner::stockham(16, radices, opt);
    ASSERT_EQ(a.ops.size(), 3u);
    EXPECT_EQ(a.ops[2].src.target, format::kOutId);
    EXPECT_EQ(a.ops[2].dst.target, format::kOutId);
    opt.odd = planner::odd_last::copy;
    const format::plan b = planner::stockham(16, radices, opt);
    ASSERT_EQ(b.ops.size(), 4u);
    EXPECT_EQ(b.ops[3].opcode, format::kOpCopy);
    EXPECT_EQ(b.work_elems, 16u);
    for (const format::plan &p : {a, b}) {
        for (const format::op &o : p.ops) {
            EXPECT_NE(o.src.target, format::kInId) << "IN_PLACE plans name only buffer 1";
        }
    }
}

TEST(Stockham, RejectsWhatTheLoweringCannotExpress)
{
    require_non_test({0, (1u << 28) + 1, 12, 1, 256});
    const stockham_options opt;
    const std::vector<unsigned> none;
    EXPECT_THROW(planner::stockham(0, none, opt), std::invalid_argument);
    EXPECT_THROW(planner::stockham((1u << 28) + 1, none, opt), std::invalid_argument);
    EXPECT_THROW(planner::stockham(12, std::vector<unsigned>{4, 4}, opt), std::invalid_argument);
    EXPECT_THROW(planner::stockham(12, std::vector<unsigned>{4}, opt), std::invalid_argument);
    EXPECT_THROW(planner::stockham(12, std::vector<unsigned>{12, 1}, opt), std::invalid_argument);
    EXPECT_THROW(planner::stockham(1, std::vector<unsigned>{2}, opt), std::invalid_argument);
    EXPECT_THROW(planner::stockham(256, std::vector<unsigned>{256}, opt), std::invalid_argument);
}

TEST(Stockham, GenericRadixOnlyOnTheTwiddleFreePass)
{
    require_non_test({36, 65});
    const stockham_options dit;
    stockham_options dif;
    dif.tw = planner::twiddles::dif;
    // 9 is not a fixed radix: first pass under DIT, last under DIF, and nowhere else.
    EXPECT_NO_THROW(planner::stockham(36, std::vector<unsigned>{9, 4}, dit));
    EXPECT_THROW(planner::stockham(36, std::vector<unsigned>{4, 9}, dit), std::invalid_argument);
    EXPECT_NO_THROW(planner::stockham(36, std::vector<unsigned>{4, 9}, dif));
    EXPECT_THROW(planner::stockham(36, std::vector<unsigned>{9, 4}, dif), std::invalid_argument);
    EXPECT_THROW(planner::stockham(65, std::vector<unsigned>{65}, dit), std::invalid_argument);
}

TEST(Planner, RejectsLengthsThatAreNotSevenSmooth)
{
    require_non_test({0, 11, 44, 4097, 1u << 29, 39});
    for (std::uint64_t n : {0u, 11u, 44u, 4097u, 1u << 29}) {
        EXPECT_THROW(planner::plan(n, false, false), std::invalid_argument) << n;
    }
    EXPECT_THROW(planner::greedy_desc(39), std::invalid_argument);
    EXPECT_THROW(planner::primes_asc(0), std::invalid_argument);
}

TEST(Planner, IsDeterministic)
{
    require_non_test({1, 2, 64, 1024, 3000, 4000});
    for (std::uint64_t n : {1u, 2u, 64u, 1024u, 3000u, 4000u}) {
        EXPECT_EQ(planner::plan_blob(n, false, false), planner::plan_blob(n, false, false));
        EXPECT_EQ(planner::plan_blob(n, true, true), planner::plan_blob(n, true, true));
    }
}

TEST(Planner, InnermostStrideCheckRejectsAnOpWithoutAUnitStream)
{
    require_non_test({64});
    format::plan p = planner::plan(64, false, false);
    ASSERT_NO_THROW(planner::check_innermost_stride(p));
    for (format::op &o : p.ops) {
        if (o.ndims > 0) {
            o.src.strides[0] = 2;
            o.dst.strides[0] = 3;
            break;
        }
    }
    EXPECT_THROW(planner::check_innermost_stride(p), std::logic_error);
}

TEST(Planner, AccuracyDepthIsCeilLog2)
{
    require_non_test({1, 2, 3, 1024, 1025, 2049, 4097});
    EXPECT_EQ(planner::accuracy_depth(1), 0u);
    EXPECT_EQ(planner::accuracy_depth(2), 1u);
    EXPECT_EQ(planner::accuracy_depth(3), 2u);
    EXPECT_EQ(planner::accuracy_depth(1024), 10u);
    EXPECT_EQ(planner::accuracy_depth(1025), 11u);
    EXPECT_EQ(planner::accuracy_depth(2049), 12u);
    EXPECT_EQ(planner::accuracy_depth(4097), 13u);
}

// ---- Twiddles --------------------------------------------------------------------------------

TEST(Omega, ExactAtMultiplesOfAnEighthTurn)
{
    const double h = std::sqrt(0.5);
    const double want[8][2] = {{1, 0},  {h, h},   {0, 1},  {-h, h},
                               {-1, 0}, {-h, -h}, {0, -1}, {h, -h}};
    require_non_test({16, 24, 40, 1024, 3000});
    for (std::uint64_t n : {16u, 24u, 40u, 1024u, 3000u}) {
        for (unsigned o = 0; o < 8; ++o) {
            const std::uint64_t m = o * n / 8;
            const auto inv = planner::omega(n, m, true);
            const auto fwd = planner::omega(n, m, false);
            EXPECT_EQ(inv.real(), want[o][0]) << n << " " << m;
            EXPECT_EQ(inv.imag(), want[o][1]) << n << " " << m;
            EXPECT_EQ(fwd.real(), want[o][0]);
            EXPECT_EQ(fwd.imag(), want[o][1] == 0 ? 0.0 : -want[o][1]);
            EXPECT_FALSE(std::signbit(inv.real()) && inv.real() == 0);
            EXPECT_FALSE(std::signbit(fwd.imag()) && fwd.imag() == 0);
        }
    }
}

// Within 4u = 2^-51 (2 ulp near 1) of the double-double reference, an independent computation,
// for every root of every n <= 512 and a sample of large n with m past n.
TEST(Omega, AgreesWithTheReference)
{
    double worst = 0;
    auto check = [&](std::uint64_t n, std::uint64_t m) {
        const auto w = planner::omega(n, m, true);
        const auto r = fcp::ref::cis(m % n, n);
        const double ec = std::abs(w.real() - fcp::ref::to_double(r.c)) / 0x1p-53;
        const double es = std::abs(w.imag() - fcp::ref::to_double(r.s)) / 0x1p-53;
        worst = std::max({worst, ec, es});
        return ec <= 4.0 && es <= 4.0;
    };
    for (std::uint64_t n = 1; n <= 512; ++n) {
        for (std::uint64_t m = 0; m < n; ++m) {
            ASSERT_TRUE(check(n, m)) << n << " " << m;
        }
    }
    fcp::ref::SplitMix64 rng(0x4643504F4D454741ULL); // 'FCPOMEGA'
    for (int i = 0; i < 20000; ++i) {
        const std::uint64_t n = 1 + rng.below(1u << 28);
        const std::uint64_t m = rng.below(3 * n);
        ASSERT_TRUE(check(n, m)) << n << " " << m;
    }
    RecordProperty("worst_in_u", std::to_string(worst));
}

} // namespace
