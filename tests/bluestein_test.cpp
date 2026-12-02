// The Bluestein lowering (fcp/planner/bluestein.hpp; docs/lowerings/bluestein.md) against its
// model, tools/lowerings/lower_bluestein.py, and against its own invariants: the IR validator, the
// reversal table, the documented sizes and limits, planner-bug mutants and null controls, and the
// hard error bound 8*u*L on the four pre-registered inputs.
//
// docs/prereg.md section 2 (deviation 1): a test length is the n of a plan only in two aggregate
// cases, PlannerCorpus.BluesteinMatchesTheModel (the model's self-test has every n <= 300) and
// Bluestein.SizesMatchTheClosedForms (bluestein.md's table has 17, 300 and 1000). Every other case
// takes only n that are not test lengths. The convolution length M of such an n is often one,
// above all when it is a power of two: M is then the inner length of that n's plan, as a node of
// any plan may be, and nothing here plans or runs a transform of length M by itself. No aggregate
// prints anything per length: each collects its failures and reports them once, at the end.
#include "fcp/fcp.h"
#include "fcp/plan.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/bluestein.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/kernel_fft.hpp"
#include "fcp/planner/numtheory.hpp"
#include "fcp/planner/tree.hpp"
#include "fcp/planner/validate.hpp"
#include "plan_runner.hpp"
#include "prereg_lengths.hpp"
#include "reference.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using namespace fcp;
using planner::bluestein_inner;
using planner::bluestein_options;
using planner::tree;

constexpr std::uint64_t kRadixMax = 64; // the largest DFT one op can do

// ---- Failures of an aggregate case, reported once ---------------------------------------------

class failure_list {
  public:
    void add(const std::string &what)
    {
        if (shown_.size() < 20) {
            shown_.push_back(what);
        }
        ++count_;
    }
    std::size_t count() const
    {
        return count_;
    }
    std::string text() const
    {
        std::string out = std::to_string(count_) + " failures";
        out +=
            count_ > shown_.size() ? ", the first " + std::to_string(shown_.size()) + ":\n" : ":\n";
        for (const std::string &s : shown_) {
            out += "  " + s + "\n";
        }
        return out;
    }

  private:
    std::vector<std::string> shown_;
    std::size_t count_ = 0;
};

std::string what_of(const std::function<void()> &f)
{
    try {
        f();
    } catch (const std::exception &e) {
        return e.what();
    }
    return "";
}

// ---- Requests -----------------------------------------------------------------------------------

bluestein_options make_options(std::uint64_t m = 0,
                               bluestein_inner inner = bluestein_inner::automatic,
                               bool in_place = false, bool inverse = false)
{
    bluestein_options o;
    o.m = m;
    o.inner = inner;
    o.in_place = in_place;
    o.inverse = inverse;
    return o;
}

std::string name_of(std::uint64_t n, const bluestein_options &o)
{
    return std::to_string(n) + (o.m != 0 ? " M=" + std::to_string(o.m) : "") +
           (o.inner == bluestein_inner::generic    ? " generic"
            : o.inner == bluestein_inner::stockham ? " stockham"
                                                   : "") +
           (o.in_place ? " IN_PLACE" : "") + (o.inverse ? " inverse" : " forward");
}

// The n in [lo, hi] that are not test lengths.
std::vector<std::uint64_t> non_test_lengths(std::uint64_t lo, std::uint64_t hi)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t n = lo; n <= hi; ++n) {
        if (!prereg::is_test_length(n)) {
            out.push_back(n);
        }
    }
    return out;
}

bool smooth7(std::uint64_t n)
{
    for (std::uint64_t r : {2u, 3u, 5u, 7u}) {
        while (n % r == 0) {
            n /= r;
        }
    }
    return n == 1;
}

unsigned ceil_log2(std::uint64_t n)
{
    unsigned k = 0;
    while ((std::uint64_t{1} << k) < n) {
        ++k;
    }
    return k;
}

std::uint64_t power_of_two_m(std::uint64_t n)
{
    return std::uint64_t{1} << ceil_log2(2 * n - 1);
}

// The M of a request: the one it names, else the smallest 7-smooth length >= 2n - 1.
std::uint64_t length_of(std::uint64_t n, const bluestein_options &o)
{
    std::uint64_t m = o.m != 0 ? o.m : 2 * n - 1;
    while (o.m == 0 && !smooth7(m)) {
        ++m;
    }
    return m;
}

// The distinct algorithms for one n that the accuracy cases run, as options with the direction and
// placement left at their defaults: M smallest and the power of two (one when they are equal), each
// also with Stockham passes forced where M <= 64 would be a GENERIC op.
std::vector<bluestein_options> shapes_of(std::uint64_t n)
{
    std::vector<bluestein_options> out{make_options()};
    if (power_of_two_m(n) != length_of(n, make_options())) {
        out.push_back(make_options(power_of_two_m(n)));
    }
    for (std::size_t i = out.size(); i-- > 0;) {
        const std::uint64_t m = length_of(n, out[i]);
        if (m > 1 && m <= kRadixMax) {
            out.push_back(make_options(out[i].m, bluestein_inner::stockham));
        }
    }
    return out;
}

// ---- What bluestein.md says a request is, worked out here ---------------------------------------

// The passes of a 7-smooth M (section 4): as many 16s as its power of two allows, one 8, 4 or 2 for
// the rest of it, and its 7s, 5s and 3s, the largest radix first.
std::vector<unsigned> pass_radices(std::uint64_t m)
{
    std::vector<unsigned> out;
    for (unsigned r : {16u, 8u, 7u, 5u, 4u, 3u, 2u}) {
        while (m % r == 0) {
            out.push_back(r);
            m /= r;
        }
    }
    if (m != 1) {
        throw std::logic_error("not 7-smooth");
    }
    return out;
}

bool is_generic(std::uint64_t m, bluestein_inner inner)
{
    return m > 1 && m <= kRadixMax && inner != bluestein_inner::stockham;
}

// The K the node must record, by kernel_fft.hpp's rule: the planner's FFT does every prime factor
// up to 64 as a leaf, with nothing extra, and M has none above 7. A K above this one would loosen
// the bound 8*u*L without a failure.
unsigned expected_kernel_depth(std::uint64_t m)
{
    return ceil_log2(m);
}

// L by decision D3 (tree.hpp): the node, its two transforms, whose passes add nothing to
// ceil(log2 M), and the kernel's.
unsigned expected_depth(std::uint64_t n, std::uint64_t m)
{
    return ceil_log2(n) + ceil_log2(m) + expected_kernel_depth(m) + ceil_log2(m);
}

tree expected_tree(std::uint64_t n, const bluestein_options &o)
{
    const std::uint64_t m = length_of(n, o);
    const std::vector<unsigned> radices = pass_radices(m);
    const tree inner =
        m == 1 || is_generic(m, o.inner)
            ? planner::direct_node(m)
            : (radices.size() == 1 ? planner::codelet_node(m)
                                   : planner::stockham_node(radices, planner::split_order::dit));
    return planner::bluestein_node(n, m, inner, inner, expected_kernel_depth(m));
}

// The plan and its tree for a request. Throws unless the tree is the expected one, K included, and
// its accuracy depth, the L of the bound, is D3's.
struct lowered {
    format::plan plan;
    tree t;
    unsigned depth = 0;
};

lowered lower(std::uint64_t n, const bluestein_options &o)
{
    lowered out{planner::bluestein(n, o), planner::bluestein_tree(n, o), 0};
    out.depth = planner::accuracy_depth(out.t);
    if (out.t != expected_tree(n, o) || out.depth != expected_depth(n, length_of(n, o))) {
        throw std::runtime_error("the tree is " + planner::to_text(out.t) +
                                 ", L = " + std::to_string(out.depth));
    }
    return out;
}

// ---- Loading and running ------------------------------------------------------------------------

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

// The four pre-registered inputs of one n and their forward reference. The inverse runs on
// conj(x), whose unscaled inverse DFT is conj(DFT(x)) exactly, so one reference serves both.
struct reference_set {
    std::vector<ref::vec> inputs;
    std::vector<ref::vec_dd> outputs;
    explicit reference_set(std::uint64_t n)
        : inputs(ref::accuracy_inputs(n)), outputs(ref::dft_naive_many(inputs, -1))
    {
    }
};

// The largest error of a loaded plan over the four inputs, against the reference. Memory the
// plan should not read (OUT, the work area) starts as a NaN, so a read of it shows up.
double max_error(const test::loaded_plan &lp, const reference_set &r, bool inverse)
{
    double worst = 0;
    for (std::size_t i = 0; i < r.inputs.size(); ++i) {
        const ref::vec y = lp.run(inverse ? conj(r.inputs[i]) : r.inputs[i], test::nan_fill(0x47));
        const double err = ref::rel_error(y, inverse ? conj(r.outputs[i]) : r.outputs[i]);
        if (std::isnan(err)) {
            return err; // NaN: above every bound, and no later input can lower it
        }
        worst = std::max(worst, err);
    }
    return worst;
}

// "" when the plan loads with the requested header, else why not.
std::string load_error(const test::loaded_plan &lp, std::uint64_t n, const bluestein_options &o)
{
    if (lp.status() != FCP_OK) {
        return fcp_status_name(lp.status());
    }
    const std::uint32_t want =
        (o.inverse ? FCP_PLAN_INVERSE : 0u) | (o.in_place ? FCP_PLAN_IN_PLACE : 0u);
    if (fcp_plan_n(lp.get()) != n || fcp_plan_flags(lp.get()) != want) {
        return "loaded with n " + std::to_string(fcp_plan_n(lp.get())) + " flags " +
               std::to_string(fcp_plan_flags(lp.get()));
    }
    return "";
}

void require_loads(const test::loaded_plan &lp, std::uint64_t n, const bluestein_options &o)
{
    const std::string why = load_error(lp, n, o);
    if (!why.empty()) {
        throw std::runtime_error("does not load: " + why);
    }
}

std::string scientific(double v)
{
    std::ostringstream out;
    out.precision(3);
    out << std::scientific << v;
    return out.str();
}

// ---- The corpus ---------------------------------------------------------------------------------

std::vector<std::uint8_t> read_file(const std::string &path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        throw std::runtime_error("cannot open " + path);
    }
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

// One line of index.tsv (tools/corpus/bluestein.py documents the columns).
struct corpus_case {
    std::string name;
    std::string group;
    std::uint64_t n = 0;
    bluestein_options opt;  // m = 0 where the model chose the smallest M itself
    std::uint64_t m = 0;    // M
    std::size_t kernel = 0; // the kernel table's id, and its length
    std::uint64_t kernel_len = 0;
};

std::string corpus_dir()
{
    return FCP_CORPUS_BLUESTEIN_DIR;
}

std::vector<corpus_case> read_index()
{
    std::ifstream f(corpus_dir() + "/index.tsv");
    if (!f) {
        throw std::runtime_error("no Bluestein corpus in " + corpus_dir() +
                                 " (ctest runs tools/planner_corpus.py --family bluestein first)");
    }
    const std::map<std::string, bluestein_inner> inners = {{"auto", bluestein_inner::automatic},
                                                           {"generic", bluestein_inner::generic},
                                                           {"stockham", bluestein_inner::stockham}};
    std::vector<corpus_case> out;
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        corpus_case c;
        std::string inner;
        char colon = 0;
        int inverse = -1;
        int in_place = -1;
        if (!(in >> c.name >> c.group >> c.n >> c.opt.m >> c.m >> inner >> inverse >> in_place >>
              c.kernel >> colon >> c.kernel_len) ||
            colon != ':' || inners.count(inner) == 0 || inverse < 0 || inverse > 1 ||
            in_place < 0 || in_place > 1) {
            throw std::runtime_error("bad Bluestein index line: " + line);
        }
        c.opt.inner = inners.at(inner);
        c.opt.inverse = inverse != 0;
        c.opt.in_place = in_place != 0;
        out.push_back(std::move(c));
    }
    return out;
}

// The byte ranges of a blob that hold COMPLEX table data, from its parsed form
// (tests/planner_test.cpp's rule).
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

// ||a - b||_2 / ||b||_2 over two COMPLEX tables of one length.
double norm_difference(const format::table &a, const format::table &b)
{
    double num = 0;
    double den = 0;
    for (std::size_t i = 0; i < a.re.size(); ++i) {
        const double dr = a.re[i] - b.re[i];
        const double di = a.im[i] - b.im[i];
        num += dr * dr + di * di;
        den += b.re[i] * b.re[i] + b.im[i] * b.im[i];
    }
    return std::sqrt(num / den);
}

constexpr double kKernelTolerance = 1e-13; // of a kernel table, relative, in norm
constexpr double kRootTolerance = 4e-15;   // of every other COMPLEX value, absolute

struct corpus_stats {
    std::size_t root_values = 0;
    std::size_t kernel_tables = 0;
    double worst_kernel = 0;
};

// "" when the C++ bytes are the model's: every byte outside COMPLEX table data equal; the kernel
// table (the index names it) within 1e-13 of the model's in norm, because the model computes it
// with its own recursive FFT and the planner with kernel_fft, so single entries can differ by the
// rounding of a whole transform; and every other COMPLEX value, of the chirp, the roots and the
// twiddles, within 4e-15, as tests/planner_test.cpp holds the Stockham twiddles.
std::string byte_difference(const corpus_case &c, const format::plan &mine,
                            const std::vector<std::uint8_t> &got,
                            const std::vector<std::uint8_t> &want, corpus_stats &stats)
{
    if (got.size() != want.size()) {
        return "blob of " + std::to_string(got.size()) + " bytes, the model's has " +
               std::to_string(want.size());
    }
    format::plan theirs;
    try {
        theirs = format::parse(want);
    } catch (const std::exception &e) {
        return std::string("the model's blob does not parse: ") + e.what();
    }
    if (theirs.tables.size() != mine.tables.size()) {
        return "table count differs";
    }
    std::size_t at = 0; // the bytes between the COMPLEX ranges
    std::vector<std::pair<std::size_t, std::size_t>> ranges = complex_ranges(mine);
    ranges.emplace_back(got.size(), got.size());
    for (auto [lo, hi] : ranges) {
        for (; at < lo; ++at) {
            if (got[at] != want[at]) {
                return "byte " + std::to_string(at) + " differs";
            }
        }
        at = hi;
    }
    if (c.kernel >= mine.tables.size() || theirs.tables[c.kernel].kind != format::kTabComplex ||
        theirs.tables[c.kernel].re.size() != c.kernel_len || c.kernel_len != c.m) {
        return "the index's kernel table is not the plan's";
    }
    for (std::size_t t = 0; t < mine.tables.size(); ++t) {
        const format::table &a = mine.tables[t];
        const format::table &b = theirs.tables[t];
        if (a.re.size() != b.re.size() || a.im.size() != b.im.size()) {
            return "table " + std::to_string(t) + " length differs";
        }
        if (t == c.kernel) {
            const double d = norm_difference(a, b);
            if (!(d <= kKernelTolerance)) {
                return "the kernel table is " + scientific(d) + " from the model's in norm";
            }
            stats.worst_kernel = std::max(stats.worst_kernel, d);
            ++stats.kernel_tables;
            continue;
        }
        for (std::size_t i = 0; i < a.re.size(); ++i) {
            if (!(std::abs(a.re[i] - b.re[i]) <= kRootTolerance) ||
                !(std::abs(a.im[i] - b.im[i]) <= kRootTolerance)) {
                return "table " + std::to_string(t) + " entry " + std::to_string(i) +
                       " is more than 4e-15 from the model's";
            }
        }
        stats.root_values += a.re.size();
    }
    return "";
}

// The model's bytes for every corpus case, the serialise/parse round trip on both blobs, fcp_load
// on both, and the IR validator against the case's tree, which must be the expected one. One
// aggregate case: the corpus holds test lengths.
TEST(PlannerCorpus, BluesteinMatchesTheModel)
{
    const std::vector<corpus_case> cases = read_index();

    // The corpus is what tools/corpus/bluestein.py documents (GROUP_COUNTS), so an empty or short
    // one fails here: the 1466 plans of the model's self-test in its five groups, and the 136 of
    // the options group, which combine what the self-test's groups do not.
    const std::map<std::string, std::size_t> want_groups = {{"small", 1196},   {"large", 16},
                                                            {"n1", 4},         {"in_place", 126},
                                                            {"stockham", 124}, {"options", 136}};
    std::map<std::string, std::size_t> groups;
    std::map<std::tuple<std::string, bool, bool>, std::set<std::uint64_t>> lengths; // inverse, m!=0
    std::set<std::tuple<std::uint64_t, std::uint64_t, bluestein_inner, bool, bool>> options;
    std::map<std::uint64_t, std::set<std::uint64_t>> option_ms;
    failure_list failures;
    for (const corpus_case &c : cases) {
        ++groups[c.group];
        if (c.group == "options") {
            options.emplace(c.n, c.m, c.opt.inner, c.opt.in_place, c.opt.inverse);
            option_ms[c.n].insert(c.m);
        } else {
            lengths[{c.group, c.opt.inverse, c.opt.m != 0}].insert(c.n);
            if (c.opt.m != 0 && c.opt.m != power_of_two_m(c.n)) {
                failures.add(c.name + ": M is neither the default nor the power of two");
            }
        }
        if (c.opt.in_place != (c.group == "in_place") && c.group != "options") {
            failures.add(c.name + ": the placement is not its group's");
        }
        if ((c.opt.inner == bluestein_inner::stockham) != (c.group == "stockham") &&
            c.group != "options") {
            failures.add(c.name + ": the inner transform is not its group's");
        }
        if (c.m != length_of(c.n, c.opt)) {
            failures.add(c.name + ": M = " + std::to_string(c.m));
        }
    }
    auto range = [](std::uint64_t lo, std::uint64_t hi) {
        std::set<std::uint64_t> out;
        for (std::uint64_t n = lo; n <= hi; ++n) {
            out.insert(n);
        }
        return out;
    };
    std::map<std::tuple<std::string, bool, bool>, std::set<std::uint64_t>> want_lengths;
    for (bool inverse : {false, true}) {
        for (bool pow2 : {false, true}) {
            want_lengths[{"small", inverse, pow2}] = range(2, 300);
            want_lengths[{"large", inverse, pow2}] = {509, 1000, 1031, 2039};
            want_lengths[{"n1", inverse, pow2}] = {1};
            want_lengths[{"stockham", inverse, pow2}] = range(2, 32);
        }
        want_lengths[{"in_place", inverse, false}] = range(2, 64);
    }
    EXPECT_EQ(groups, want_groups);
    EXPECT_EQ(cases.size(), 1602u);
    EXPECT_EQ(lengths, want_lengths);
    // 1 with 1 M, 2 with 2 and 27 with 5, each with 3 inner transforms; 33 with 3 M and 2 of them;
    // 129 with 4 M; each in both placements and both directions, and no two the same.
    EXPECT_EQ(options.size(), 4u * (3 * (1 + 2 + 5) + 2 * 3 + 4));
    EXPECT_EQ(option_ms,
              (std::map<std::uint64_t, std::set<std::uint64_t>>{{1, {1}},
                                                                {2, {3, 4}},
                                                                {27, {54, 56, 60, 63, 64}},
                                                                {33, {70, 81, 128}},
                                                                {129, {270, 343, 486, 512}}}));

    corpus_stats stats;
    for (const corpus_case &c : cases) {
        lowered mine;
        std::vector<std::uint8_t> got;
        std::vector<std::uint8_t> want;
        const std::string why = what_of([&] {
            mine = lower(c.n, c.opt);
            got = format::serialize(mine.plan);
            want = read_file(corpus_dir() + "/" + c.name + ".blob");
        });
        if (!why.empty()) {
            failures.add(c.name + ": " + why);
            continue;
        }
        const std::string bytes = byte_difference(c, mine.plan, got, want, stats);
        if (!bytes.empty()) {
            failures.add(c.name + ": " + bytes);
            continue;
        }
        for (const std::vector<std::uint8_t> *blob : {&got, &want}) {
            const char *whose = blob == &got ? "the C++ blob" : "the model's blob";
            const std::string bad = what_of([&] {
                if (format::serialize(format::parse(*blob)) != *blob) {
                    throw std::runtime_error("serialize(parse(blob)) differs");
                }
                require_loads(test::loaded_plan(*blob), c.n, c.opt);
            });
            if (!bad.empty()) {
                failures.add(c.name + ": " + whose + ": " + bad);
            }
        }
        const std::string v =
            what_of([&] { planner::validate(mine.t, mine.plan, c.opt.inverse, c.opt.in_place); });
        if (!v.empty()) {
            failures.add(c.name + ": " + v);
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    EXPECT_GT(stats.root_values, 0u);
    EXPECT_EQ(stats.kernel_tables, cases.size()); // one per plan
    RecordProperty("worst_kernel_difference", scientific(stats.worst_kernel));
}

// ---- The tree -----------------------------------------------------------------------------------

// The tree of every kind of request, as text, with K and L written out: K = ceil(log2 M) and
// L = ceil(log2 n) + 3*ceil(log2 M) (decision D3).
TEST(Bluestein, TreesNameTheChoices)
{
    struct row {
        std::uint64_t n;
        bluestein_options opt;
        const char *text;
        unsigned depth;
    };
    const std::vector<row> rows = {
        // M <= 64 is one GENERIC op, where M has a codelet too, unless Stockham passes are asked
        // for: then it is the codelet, or passes.
        {3, make_options(), "bluestein 3 M=5 K=3 (direct 5) (direct 5)", 2 + 3 * 3},
        {3, make_options(0, bluestein_inner::stockham),
         "bluestein 3 M=5 K=3 (codelet 5) (codelet 5)", 2 + 3 * 3},
        {27, make_options(), "bluestein 27 M=54 K=6 (direct 54) (direct 54)", 5 + 3 * 6},
        {27, make_options(0, bluestein_inner::stockham),
         "bluestein 27 M=54 K=6 (stockham 54 dit [3 3 3 2]) (stockham 54 dit [3 3 3 2])",
         5 + 3 * 6},
        {27, make_options(64, bluestein_inner::generic),
         "bluestein 27 M=64 K=6 (direct 64) (direct 64)", 5 + 3 * 6},
        {33, make_options(),
         "bluestein 33 M=70 K=7 (stockham 70 dit [7 5 2]) (stockham 70 dit [7 5 2])", 6 + 3 * 7},
        {100, make_options(256),
         "bluestein 100 M=256 K=8 (stockham 256 dit [16 16]) (stockham 256 dit [16 16])",
         7 + 3 * 8},
        {1031, make_options(),
         "bluestein 1031 M=2100 K=12 (stockham 2100 dit [7 5 5 4 3]) "
         "(stockham 2100 dit [7 5 5 4 3])",
         11 + 3 * 12},
        {4097, make_options(),
         "bluestein 4097 M=8232 K=14 (stockham 8232 dit [8 7 7 7 3]) "
         "(stockham 8232 dit [8 7 7 7 3])",
         13 + 3 * 14},
        // n = 1: the two leaves stand for no op.
        {1, make_options(), "bluestein 1 M=1 K=0 (direct 1) (direct 1)", 0},
        {1, make_options(1, bluestein_inner::stockham), "bluestein 1 M=1 K=0 (direct 1) (direct 1)",
         0},
    };
    for (const row &r : rows) {
        SCOPED_TRACE(r.text);
        prereg::require_non_test(r.n);
        const tree t = planner::bluestein_tree(r.n, r.opt);
        for (const tree &c : t.children) {
            prereg::require_non_test(c.n);
        }
        EXPECT_EQ(planner::to_text(t), r.text);
        EXPECT_EQ(planner::from_text(r.text), t);
        EXPECT_EQ(t, expected_tree(r.n, r.opt));
        EXPECT_EQ(planner::accuracy_depth(t), r.depth);
        EXPECT_EQ(expected_depth(r.n, t.m), r.depth);
        EXPECT_EQ(planner::kernel_fft_depth(t.m), expected_kernel_depth(t.m));
        EXPECT_NO_THROW(planner::validate_tree(t));
        // Direction and placement are not the tree's.
        bluestein_options other = r.opt;
        other.inverse = true;
        other.in_place = true;
        EXPECT_EQ(planner::bluestein_tree(r.n, other), t);
    }
}

// ---- The IR validator ---------------------------------------------------------------------------

// validate(tree, plan) for every non-test n <= 512, with and without IN_PLACE in both directions:
// up to 64, on every M the options allow with every inner transform it has, and above, on every
// algorithm of shapes_of. Each plan also loads with fcp_load and the requested header, and each
// tree is the expected one.
TEST(Bluestein, EveryPlanValidates)
{
    failure_list failures;
    std::size_t plans = 0;
    std::set<std::tuple<bluestein_inner, bool, bool>> seen;
    auto check = [&](std::uint64_t n, bluestein_options o) {
        for (bool in_place : {false, true}) {
            for (bool inverse : {false, true}) {
                o.in_place = in_place;
                o.inverse = inverse;
                const std::string why = what_of([&] {
                    const lowered l = lower(n, o);
                    planner::validate(l.t, l.plan, inverse, in_place);
                    require_loads(test::loaded_plan(format::serialize(l.plan)), n, o);
                });
                if (!why.empty()) {
                    failures.add(name_of(n, o) + ": " + why);
                    continue;
                }
                ++plans;
                seen.emplace(o.inner, in_place, inverse);
            }
        }
    };
    for (std::uint64_t n : non_test_lengths(1, 64)) {
        const std::uint64_t lo = 2 * n - 1;
        for (std::uint64_t m : planner::smooth7_in(lo, power_of_two_m(n))) {
            check(n, make_options(m));
            check(n, make_options(m, bluestein_inner::stockham));
            if (m <= kRadixMax) {
                check(n, make_options(m, bluestein_inner::generic));
            }
        }
    }
    const std::size_t small = plans;
    for (std::uint64_t n : non_test_lengths(65, 512)) {
        for (const bluestein_options &o : shapes_of(n)) {
            check(n, o);
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    // From lengths.tsv, by a script: 671 pairs (M, inner) of the 38 non-test n <= 64, and 782
    // algorithms of the 397 in [65, 512], times 4.
    EXPECT_EQ(small, 4u * 671);
    EXPECT_EQ(plans - small, 4u * 782);
    EXPECT_EQ(seen.size(), 12u);
}

// ---- The tables ---------------------------------------------------------------------------------

// The gather that turns two transforms of one direction into a convolution (bluestein.md section
// 2): the last op of a plan reads its SRC, all of the buffer the second transform wrote, at
// rev[k] = (-k) mod M for output k. Read back from the plans of every non-test n <= 512: rev has n
// entries below its bound M, is not PERM (it is no permutation of [0, n)), and k + rev[k] is 0
// mod M, which determines rev[k] in [0, M).
TEST(Bluestein, ReversalIsTheNegationMap)
{
    failure_list failures;
    std::size_t maps = 0;
    for (std::uint64_t n : non_test_lengths(1, 512)) {
        for (bluestein_options o : shapes_of(n)) {
            for (bool other : {false, true}) {
                o.in_place = other;
                o.inverse = other;
                const std::uint64_t M = length_of(n, o);
                const std::string why = what_of([&] {
                    const format::plan p = planner::bluestein(n, o);
                    const format::op &last = p.ops.at(p.ops.size() - 1);
                    const format::op &before = p.ops.at(p.ops.size() - 2);
                    if (last.opcode != format::kOpCmul || last.counts[0] != n ||
                        last.dst.target != format::kOutId ||
                        last.src.kind != format::kSlotIndexed ||
                        last.src.target != before.dst.target || last.src.off != 0 ||
                        last.src.strides[0] != (n > 1 ? 1u : 0u) ||
                        p.buffers.at(last.src.target).len != M) {
                        throw std::runtime_error("the last op is not the gather");
                    }
                    const format::table &rev = p.tables.at(last.src.index);
                    if (rev.kind != format::kTabIndexU32 || rev.flags != 0 || rev.bound != M ||
                        rev.entries.size() != n) {
                        throw std::runtime_error("rev is not n entries with bound M");
                    }
                    for (std::uint64_t k = 0; k < n; ++k) {
                        if (rev.entries[k] >= M || (k + rev.entries[k]) % M != 0) {
                            throw std::runtime_error("rev[" + std::to_string(k) +
                                                     "] = " + std::to_string(rev.entries[k]));
                        }
                    }
                });
                if (!why.empty()) {
                    failures.add(name_of(n, o) + ": " + why);
                    continue;
                }
                ++maps;
            }
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    EXPECT_EQ(maps, 2u * 890); // the algorithms of the 435 non-test n <= 512
}

// The chirp c_j = omega_2n^(j^2 mod 2n) at a length where j^2 passes 2^32, which the corpus does
// not reach: n = 100003, so j^2 < 2^34. Each entry is held to the reference's own cos and sin of
// the exact angle (ref::cis), in both directions.
TEST(Bluestein, TheChirpIsReducedExactly)
{
    constexpr std::uint64_t n = 100003;
    prereg::require_non_test(n);
    prereg::require_non_test(200704); // its M
    for (bool inverse : {false, true}) {
        const format::plan p =
            planner::bluestein(n, make_options(0, bluestein_inner::automatic, false, inverse));
        ASSERT_EQ(p.buffers.back().len, 200704u);
        const format::table &chirp = p.tables.at(p.ops.front().aux.target);
        ASSERT_EQ(chirp.re.size(), n);
        double worst = 0;
        std::uint64_t e = 0; // j^2 mod 2n, stepped by 2j + 1, so that no product is formed
        for (std::uint64_t j = 0; j < n; ++j) {
            const ref::cis_dd w = ref::cis(e, 2 * n);
            worst = std::max(worst, std::abs(chirp.re[j] - w.c.hi));
            worst = std::max(worst, std::abs(chirp.im[j] - (inverse ? w.s.hi : -w.s.hi)));
            e = (e + 2 * j + 1) % (2 * n);
        }
        EXPECT_LE(worst, kRootTolerance);
    }
}

// ---- Sizes --------------------------------------------------------------------------------------

// What a plan uses, by bluestein.md section 6.
struct footprint {
    std::uint64_t ops = 0;
    std::uint64_t buffers = 0;
    std::uint64_t work_elems = 0;
    std::uint64_t tables = 0;
    std::uint64_t table_bytes = 0; // the table data of the blob
    std::uint64_t work = 0;        // W(P)
    friend bool operator==(const footprint &, const footprint &) = default;
};

footprint predicted(std::uint64_t n, std::uint64_t M, bool generic)
{
    const std::vector<unsigned> radices = pass_radices(M);
    const std::uint64_t k = M == 1 ? 0 : (generic ? 1 : radices.size()); // ops of one transform
    footprint f;
    f.ops = M == 1 ? 3 : 2 * k + 4;
    f.buffers = M == 1 ? 3 : 4;
    f.work_elems = M == 1 ? 1 : 2 * M;
    f.tables = M == 1 ? 3 : (generic ? 4 : k + 2);
    f.table_bytes = 16 * n + 16 * M + (4 * n + 7) / 8 * 8;
    if (generic) {
        f.table_bytes += 16 * M;
    } else {
        std::uint64_t lr = 1; // r_0 ... r_p, the twiddles of pass p >= 1
        for (std::size_t p = 0; p < radices.size(); ++p) {
            lr *= radices[p];
            f.table_bytes += p == 0 ? 0 : 16 * lr;
        }
    }
    f.work = generic ? 2 * (M * M + M) + n : 2 * (k + 1) * M + n;
    return f;
}

std::uint64_t blob_bytes(const footprint &f)
{
    return format::kHeaderSize + format::kBufferEntrySize * f.buffers +
           format::kTableEntrySize * f.tables + format::kOpRecordSize * f.ops + f.table_bytes;
}

footprint measured(const format::plan &p, const test::loaded_plan &lp)
{
    footprint f;
    f.ops = p.ops.size();
    f.buffers = p.buffers.size();
    f.work_elems = p.work_elems;
    f.tables = p.tables.size();
    for (const format::table &t : p.tables) {
        f.table_bytes +=
            t.kind == format::kTabComplex ? 16 * t.re.size() : (4 * t.entries.size() + 7) / 8 * 8;
    }
    f.work = fcp_plan_work(lp.get());
    return f;
}

std::string to_string(const footprint &f)
{
    std::string out;
    for (std::uint64_t v : {f.ops, f.buffers, f.work_elems, f.tables, f.table_bytes, f.work}) {
        out += (out.empty() ? "" : " / ") + std::to_string(v);
    }
    return out;
}

// bluestein.md section 6: ops, buffers, work_elems, tables, table bytes and W(P) of each plan, from
// the formulas, and the blob's size, on which the blob_bytes limit rests (Bluestein.LimitsThrow).
// One aggregate over every algorithm (shapes_of) of every non-test n <= 512 and of the stress
// lengths, with and without IN_PLACE; and over section 6's table, as it is printed there. The
// table's 17, 300 and 1000 are test lengths, which is why this is one case that prints nothing per
// length.
TEST(Bluestein, SizesMatchTheClosedForms)
{
    failure_list failures;
    auto sizes = [&](std::uint64_t n, const bluestein_options &o, footprint &got) {
        return what_of([&] {
            const std::vector<std::uint8_t> blob = format::serialize(planner::bluestein(n, o));
            const test::loaded_plan lp(blob);
            require_loads(lp, n, o);
            got = measured(format::parse(blob), lp);
            if (blob.size() != blob_bytes(got)) {
                throw std::runtime_error("a blob of " + std::to_string(blob.size()) + " bytes");
            }
        });
    };
    std::size_t plans = 0;
    std::vector<std::uint64_t> ns = non_test_lengths(1, 512);
    for (std::uint64_t n : {1031u, 2039u, 4095u, 4097u}) { // 509 is in the range
        prereg::require_non_test(n);
        ns.push_back(n);
    }
    for (std::uint64_t n : ns) {
        for (bluestein_options o : shapes_of(n)) {
            for (bool in_place : {false, true}) {
                o.in_place = in_place;
                const std::uint64_t M = length_of(n, o);
                const footprint formula = predicted(n, M, is_generic(M, o.inner));
                footprint got;
                const std::string why = sizes(n, o, got);
                if (!why.empty() || got != formula) {
                    failures.add(
                        name_of(n, o) + ": " +
                        (why.empty() ? to_string(got) + ", not " + to_string(formula) : why));
                    continue;
                }
                ++plans;
            }
        }
    }
    // Section 6's table. M: 0 for "smooth", else the power of two of "pow2"; "both" is two rows.
    struct row {
        std::uint64_t n;
        std::uint64_t m_option;
        std::uint64_t m;
        std::vector<unsigned> radices; // empty: the generic DFT
        std::uint64_t ops, work_elems, tables, table_bytes, work;
    };
    const std::vector<row> table = {
        {2, 0, 3, {}, 6, 6, 4, 136, 26},
        {17, 0, 35, {}, 6, 70, 4, 1464, 2537},
        {17, 64, 64, {}, 6, 128, 4, 2392, 8337},
        {33, 0, 70, {7, 5, 2}, 10, 140, 5, 3464, 593},
        {33, 128, 128, {16, 8}, 8, 256, 4, 4760, 801},
        {100, 0, 200, {8, 5, 5}, 10, 400, 5, 9040, 1700},
        {100, 256, 256, {16, 16}, 8, 512, 4, 10192, 1636},
        {300, 0, 600, {8, 5, 5, 3}, 12, 1200, 6, 29040, 6300},
        {300, 1024, 1024, {16, 16, 4}, 10, 2048, 5, 42864, 8492},
        {1000, 0, 2000, {16, 5, 5, 5}, 12, 4000, 6, 91680, 21000},
        {1000, 2048, 2048, {16, 16, 8}, 10, 4096, 5, 89632, 17384},
        {1031, 0, 2100, {7, 5, 5, 4, 3}, 14, 4200, 7, 102384, 26231},
        {1031, 4096, 4096, {16, 16, 16}, 10, 8192, 5, 155792, 33799},
        {2039, 0, 4096, {16, 16, 16}, 10, 8192, 5, 175952, 34807},
        {2039, 4096, 4096, {16, 16, 16}, 10, 8192, 5, 175952, 34807},
    };
    for (const row &r : table) {
        const bluestein_options o = make_options(r.m_option);
        const footprint want{r.ops, 4, r.work_elems, r.tables, r.table_bytes, r.work};
        footprint got;
        tree t;
        const std::string why = sizes(r.n, o, got);
        const std::string bad = what_of([&] { t = planner::bluestein_tree(r.n, o); });
        const bool shape = bad.empty() && t.m == r.m && t.children.at(0).radices == r.radices &&
                           (t.children[0].kind == planner::candidate::direct) == r.radices.empty();
        if (!why.empty() || !shape || got != want ||
            got != predicted(r.n, r.m, r.radices.empty())) {
            failures.add("section 6's table, " + name_of(r.n, o) + ": " +
                         (why.empty() ? to_string(got) + ", not " + to_string(want) : why));
            continue;
        }
        ++plans;
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    // 890 algorithms of the non-test n <= 512 and 6 of 1031, 2039, 4095 and 4097, in 2 placements.
    EXPECT_EQ(plans, 2u * (890 + 6) + 15);
}

// ---- Planner-bug mutants and null controls ------------------------------------------------------

using cvec = std::vector<std::complex<double>>;

// b_j = conj(c_j) for j < n, from the closed form.
cvec conj_chirp(std::uint64_t n, bool inverse)
{
    cvec out;
    for (std::uint64_t j = 0; j < n; ++j) {
        out.push_back(std::conj(planner::omega(2 * n, j * j % (2 * n), inverse)));
    }
    return out;
}

// The cyclic kernel of length M: b on the lags 0 .. n - 1 and 1 - n .. -1, and `gap` in between,
// where no output the plan keeps reads it.
cvec cyclic_kernel(const cvec &b, std::uint64_t M, double gap = 0)
{
    cvec h(M, gap);
    for (std::size_t m = 0; m < b.size(); ++m) {
        h[m] = b[m];
        h[(M - m) % M] = b[m];
    }
    return h;
}

// The kernel table of a plan whose only CMUL over M elements is the one by the kernel (M > n).
format::table &kernel_table(format::plan &p)
{
    for (const format::op &o : p.ops) {
        if (o.opcode == format::kOpCmul && o.counts[0] != p.n) {
            return p.tables.at(o.aux.target);
        }
    }
    throw std::logic_error("no kernel CMUL");
}

void set_kernel(format::plan &p, const cvec &h, bool fft_inverse, double scale)
{
    format::table &t = kernel_table(p);
    const cvec k = planner::kernel_fft(h, fft_inverse);
    ASSERT_EQ(t.re.size(), k.size());
    for (std::size_t i = 0; i < k.size(); ++i) {
        t.re[i] = k[i].real() * scale;
        t.im[i] = k[i].imag() * scale;
    }
}

format::table &reversal_table(format::plan &p)
{
    return p.tables.at(p.ops.back().src.index);
}

void conjugate(format::table &t)
{
    for (double &v : t.im) {
        v = -v;
    }
}

void drop_op(format::plan &p, std::size_t at)
{
    p.ops.erase(p.ops.begin() + static_cast<std::ptrdiff_t>(at));
}

// Planted planner bugs in the plans of three non-test lengths, all with a non-test M: 12, M = 24,
// as one GENERIC op and as the passes 8*3; 40, M = 80 = 16*5 (bluestein.md's example), out of place
// and IN_PLACE, and M = 96 = 16*3*2; 100, M = 200 = 8*5*5. The first two kinds are section 5's
// negative controls, lower_bluestein.py's _controls (there at 5, 17 and 100; 17 is a test length,
// and so is the M of 5).
//
// Each mutant is refused by fcp_load with the rule named, or, where the mistake is a value or an
// index the verifier cannot judge, loads and computes a result far outside the bound (the model
// asks for an error above 0.1). Each null control changes a plan without making it wrong: it loads
// and its error is within the bound, so the bound is not what rejects the mutants.
TEST(Bluestein, NegativeControls)
{
    struct base {
        std::uint64_t n;
        bluestein_options opt;
        lowered l;
    };
    auto make = [](std::uint64_t n, const bluestein_options &o) {
        prereg::require_non_test(n);
        prereg::require_non_test(length_of(n, o));
        return base{n, o, lower(n, o)};
    };
    const base g12 = make(12, make_options());
    const base s12 = make(12, make_options(0, bluestein_inner::stockham));
    const base s40 = make(40, make_options());
    const base s40_ip = make(40, make_options(0, bluestein_inner::automatic, true));
    const base s40_96 = make(40, make_options(96));
    const base s100 = make(100, make_options());
    EXPECT_EQ(g12.l.t.m, 24u);
    EXPECT_EQ(s40.l.t.m, 80u);
    EXPECT_EQ(s100.l.t.m, 200u);
    std::map<std::uint64_t, reference_set> refs;
    for (std::uint64_t n : {12u, 40u, 100u}) {
        refs.emplace(n, reference_set(n));
    }
    auto bound = [](const base &b) {
        return ref::error_bound(expected_depth(b.n, length_of(b.n, b.opt)));
    };

    struct mutant {
        fcp_status rule; // FCP_OK: it loads, and is wrong
        const char *name;
        const base *from;
        std::function<void(format::plan &)> edit;
    };
    // Section 5: op 1, the ZERO, dropped, and the gather replaced by an AFFINE read.
    const auto no_zero = [](format::plan &p) {
        ASSERT_EQ(p.ops.at(1).opcode, format::kOpZero);
        drop_op(p, 1);
    };
    const auto affine_read = [](format::plan &p) {
        p.ops.back().src.kind = format::kSlotAffine;
        p.ops.back().src.index = 0;
    };
    const auto wrong_kernel = [](const cvec &h, double scale) {
        return [h, scale](format::plan &p) { set_kernel(p, h, false, scale); };
    };
    cvec headless = cyclic_kernel(conj_chirp(40, false), 80);
    std::fill(headless.begin() + 41, headless.end(), 0.0);
    const std::vector<mutant> mutants = {
        {FCP_E_I1_UNINIT, "the ZERO of the padding dropped, 12", &g12, no_zero},
        {FCP_E_I1_UNINIT, "the ZERO of the padding dropped, 40", &s40, no_zero},
        {FCP_E_I1_UNINIT, "the ZERO of the padding dropped, 100", &s100, no_zero},
        {FCP_OK, "an AFFINE final read, 12", &g12, affine_read},
        {FCP_OK, "an AFFINE final read, 12 by passes", &s12, affine_read},
        {FCP_OK, "an AFFINE final read, 40", &s40, affine_read},
        {FCP_OK, "an AFFINE final read, 100", &s100, affine_read},
        {FCP_E_I1_UNINIT, "the ZERO one element short, 40", &s40,
         [](format::plan &p) { --p.ops.at(1).counts[0]; }},
        // The reversal table.
        {FCP_OK, "rev[k] = M - 1 - k, 40", &s40,
         [](format::plan &p) {
             for (std::uint32_t k = 0; k < 40; ++k) {
                 reversal_table(p).entries[k] = 79 - k;
             }
         }},
        {FCP_E_T3_INDEX_BOUND, "rev[0] = M, the mod left out, 40", &s40,
         [](format::plan &p) { reversal_table(p).entries[0] = 80; }},
        {FCP_E_O4_INDEX_TARGET, "rev with bound M + 1 over A of M, 40", &s40,
         [](format::plan &p) { ++reversal_table(p).bound; }},
        // A permutation must have bound = len, and rev has M > n.
        {FCP_E_T1_TABLE, "rev as a PERM table, 40", &s40,
         [](format::plan &p) { reversal_table(p).flags = format::kTabPerm; }},
        {FCP_OK, "the last op reads the other buffer, 40", &s40,
         [](format::plan &p) { p.ops.back().src.target ^= 1; }},
        // The kernel and the chirp.
        {FCP_OK, "the kernel of c, not of conj(c), 12", &g12,
         wrong_kernel(cyclic_kernel(conj_chirp(12, true), 24), 1.0 / 24)},
        {FCP_OK, "the kernel without its negative lags, 40", &s40,
         wrong_kernel(headless, 1.0 / 80)},
        {FCP_OK, "the kernel without its 1/M, 100", &s100,
         wrong_kernel(cyclic_kernel(conj_chirp(100, false), 200), 1.0)},
        {FCP_OK, "the kernel CMUL dropped, 40", &s40, [](format::plan &p) { drop_op(p, 4); }},
        {FCP_OK, "the chirp of j^2 mod n, not mod 2n, 40", &s40,
         [](format::plan &p) {
             format::table &c = p.tables.at(p.ops.front().aux.target);
             for (std::uint64_t j = 0; j < 40; ++j) {
                 const std::complex<double> w = planner::omega(80, j * j % 40, false);
                 c.re[j] = w.real();
                 c.im[j] = w.imag();
             }
         }},
        // The transforms and the buffers.
        {FCP_OK, "the twiddles of the other direction, 40", &s40,
         [](format::plan &p) { conjugate(p.tables.at(p.ops.at(3).aux.target)); }},
        {FCP_E_A1_ALIAS, "pass 0 writing the buffer it reads, 40", &s40,
         [](format::plan &p) { p.ops.at(2).dst.target = p.ops.at(2).src.target; }},
        {FCP_E_O3_BOUNDS, "A one element short, 40", &s40,
         [](format::plan &p) { --p.buffers.at(p.ops.front().dst.target).len; }},
        {FCP_E_D3_DST_TARGET, "IN_PLACE with x read from buffer 0, 40", &s40_ip,
         [](format::plan &p) { p.ops.front().src.target = format::kInId; }},
    };
    EXPECT_EQ(mutants.size(), 22u);
    for (const mutant &m : mutants) {
        SCOPED_TRACE(m.name);
        format::plan p = m.from->l.plan;
        m.edit(p);
        ASSERT_NE(p, m.from->l.plan);
        const test::loaded_plan lp(format::serialize(p));
        EXPECT_EQ(lp.status(), m.rule)
            << fcp_status_name(lp.status()) << ", not " << fcp_status_name(m.rule);
        if (lp.status() == FCP_OK) {
            const double err = max_error(lp, refs.at(m.from->n), m.from->opt.inverse);
            EXPECT_GT(err, bound(*m.from)) << "loads, and is within the bound";
            EXPECT_GT(err, 0.1);
        }
    }

    struct null_control {
        const char *name;
        const base *from;
        std::function<void(format::plan &)> edit; // empty: the plan as it is
    };
    // The kernel from the reference's own arithmetic: h from ref::cis, its spectrum from the
    // double-double naive DFT, which shares no code with kernel_fft or omega.
    const auto reference_kernel = [](std::uint64_t n, std::uint64_t M) {
        return [n, M](format::plan &p) {
            ref::vec h{std::vector<double>(M), std::vector<double>(M)};
            for (std::uint64_t m = 0; m < n; ++m) {
                const ref::cis_dd w = ref::cis(m * m % (2 * n), 2 * n); // conj(c), c forward
                for (std::uint64_t at : {m, (M - m) % M}) {
                    h.re[at] = w.c.hi;
                    h.im[at] = w.s.hi;
                }
            }
            const ref::vec_dd k = ref::dft_naive(h, -1);
            format::table &t = kernel_table(p);
            for (std::uint64_t i = 0; i < M; ++i) {
                t.re[i] = k.re[i].hi / static_cast<double>(M);
                t.im[i] = k.im[i].hi / static_cast<double>(M);
            }
        };
    };
    const std::vector<null_control> nulls = {
        {"12", &g12, {}},
        {"12 by passes", &s12, {}},
        {"40", &s40, {}},
        {"40 IN_PLACE", &s40_ip, {}},
        {"40, M = 96", &s40_96, {}},
        {"100", &s100, {}},
        {"the kernel from the reference, 12", &g12, reference_kernel(12, 24)},
        {"the kernel from the reference, 40", &s40, reference_kernel(40, 80)},
        {"the kernel from the reference, 100", &s100, reference_kernel(100, 200)},
        // M - 2n + 1 = 17 lags that no output reads, set to 1 before the transform.
        {"a kernel with ones in its gap, 40, M = 96", &s40_96,
         [](format::plan &p) {
             set_kernel(p, cyclic_kernel(conj_chirp(40, false), 96, 1.0), false, 1.0 / 96);
         }},
        // The kernel is even, so reversing the direction of both transforms, as their shared roots
        // do, reverses the spectrum and its product alike, and Z comes out the same (section 7).
        {"the roots of the other direction in both transforms, 12", &g12,
         [](format::plan &p) { conjugate(p.tables.at(p.ops.at(2).aux.target)); }},
        {"the ZERO before the chirp CMUL, 40", &s40,
         [](format::plan &p) { std::swap(p.ops.at(0), p.ops.at(1)); }},
    };
    for (const null_control &c : nulls) {
        SCOPED_TRACE(c.name);
        format::plan p = c.from->l.plan;
        if (c.edit) {
            c.edit(p);
            ASSERT_NE(p, c.from->l.plan); // the edit changed something
        }
        const test::loaded_plan lp(format::serialize(p));
        ASSERT_EQ(lp.status(), FCP_OK) << fcp_status_name(lp.status());
        EXPECT_LE(max_error(lp, refs.at(c.from->n), c.from->opt.inverse), bound(*c.from));
    }
}

// ---- Refusals -----------------------------------------------------------------------------------

// The limit an unlowerable names, or -1 and a failure when f throws anything else or nothing.
int limit_of(const std::function<void()> &f)
{
    try {
        f();
    } catch (const planner::unlowerable &e) {
        return static_cast<int>(e.limit());
    } catch (const std::exception &e) {
        ADD_FAILURE() << "not unlowerable: " << e.what();
        return -1;
    }
    ADD_FAILURE() << "nothing thrown";
    return -1;
}

// The smallest n in [lo, hi] whose plan at M passes format v1's 2^31 bytes, or hi + 1. For one M
// the blob grows with n.
std::uint64_t first_too_large(std::uint64_t lo, std::uint64_t hi, std::uint64_t M)
{
    std::uint64_t end = hi + 1;
    while (lo < end) {
        const std::uint64_t n = lo + (end - lo) / 2;
        if (blob_bytes(predicted(n, M, false)) > FCP_MAX_BLOB_BYTES) {
            end = n;
        } else {
            lo = n + 1;
        }
    }
    return end;
}

// The documented limits of bluestein.hpp: std::invalid_argument for a malformed request,
// unlowerable for what format v1 cannot hold. Both entry points refuse before they compute a table,
// so no plan here is larger than the small accepted ones.
TEST(Bluestein, LimitsThrow)
{
    const std::uint64_t two26 = std::uint64_t{1} << 26;
    for (std::uint64_t n :
         {std::uint64_t{1}, std::uint64_t{27}, std::uint64_t{33}, two26 / 4, two26 / 4 + 1,
          two26 / 2, two26, two26 + 1, std::uint64_t{18323996}, std::uint64_t{18323997},
          std::uint64_t{20000000}, std::uint64_t{20000001}, std::uint64_t{23059204},
          std::uint64_t{23059205}, std::uint64_t{4294967295}}) {
        prereg::require_non_test(n);
    }
    auto refuses = [](std::uint64_t n, const bluestein_options &o) {
        EXPECT_THROW(planner::bluestein(n, o), std::invalid_argument);
        EXPECT_THROW(planner::bluestein_tree(n, o), std::invalid_argument);
    };
    auto unlowerable = [](std::uint64_t n, const bluestein_options &o, planner::v1_limit want) {
        EXPECT_EQ(limit_of([&] { planner::bluestein(n, o); }), static_cast<int>(want));
        EXPECT_EQ(limit_of([&] { planner::bluestein_tree(n, o); }), static_cast<int>(want));
    };

    // Malformed requests: n = 0 and an n past 32 bits.
    refuses(0, make_options());
    refuses(std::uint64_t{1} << 32, make_options());
    refuses(~std::uint64_t{0}, make_options());
    // M for 33, in [65, 128] and 7-smooth: 64 is too small (2n - 2), 66 = 2*3*11 is not smooth,
    // 140 = 4*5*7 is above the next power of two. For n = 1 only M = 1.
    EXPECT_NO_THROW(planner::bluestein(33, make_options(70)));
    EXPECT_NO_THROW(planner::bluestein(33, make_options(128)));
    for (std::uint64_t m : {1u, 64u, 66u, 140u, 256u}) {
        refuses(33, make_options(m));
    }
    EXPECT_NO_THROW(planner::bluestein(1, make_options(1)));
    refuses(1, make_options(2));
    // One GENERIC op has a radix up to 64: 27 may ask for it at 64 by name, 33 at no M.
    EXPECT_NO_THROW(planner::bluestein(27, make_options(64, bluestein_inner::generic)));
    refuses(33, make_options(0, bluestein_inner::generic));
    refuses(33, make_options(128, bluestein_inner::generic));
    // An inner transform out of range.
    refuses(27, make_options(0, static_cast<bluestein_inner>(3)));

    // The first lengths whose blob passes 2^31 bytes, from the closed forms that
    // SizesMatchTheClosedForms holds the plans to (nothing is planned here). At each M: the n whose
    // default it is, (previous smooth length + 1)/2 < n <= (M + 1)/2, and the n that allow it,
    // 2n - 1 > half the next power of two.
    const std::vector<std::uint64_t> ms =
        planner::smooth7_in(kRadixMax + 1, std::uint64_t{1} << 27);
    std::uint64_t first_at_default = ~std::uint64_t{0};
    std::uint64_t first_at_any = ~std::uint64_t{0};
    std::uint64_t last_accepted = 0;
    for (std::size_t i = 1; i < ms.size(); ++i) {
        const std::uint64_t M = ms[i];
        const std::uint64_t hi = (M + 1) / 2;
        const std::uint64_t default_lo = (ms[i - 1] + 1) / 2 + 1;
        const std::uint64_t any_lo = planner::next_pow2(M) / 4 + 1;
        if (const std::uint64_t n = first_too_large(default_lo, hi, M); n <= hi) {
            first_at_default = std::min(first_at_default, n);
        }
        const std::uint64_t n = first_too_large(any_lo, hi, M);
        if (n <= hi) {
            first_at_any = std::min(first_at_any, n);
        }
        if (n > any_lo) {
            last_accepted = std::max(last_accepted, n - 1);
        }
    }
    EXPECT_EQ(first_at_default, 20000001u);
    EXPECT_EQ(first_at_any, two26 / 4 + 1);
    EXPECT_EQ(last_accepted, 23059204u);

    // The planner's own answer at those lengths: a tree, or the limit.
    const planner::v1_limit blob = planner::v1_limit::blob_bytes;
    const planner::v1_limit work = planner::v1_limit::work_elems;
    EXPECT_EQ(planner::bluestein_tree(20000000, make_options()).m, 40000000u);
    unlowerable(20000001, make_options(), blob);
    unlowerable(20000001, make_options(40007520), blob); // its default
    EXPECT_NO_THROW(planner::bluestein_tree(20000001, make_options(40140800)));
    for (std::uint64_t m : planner::smooth7_in(two26 / 2 - 1, two26 / 2)) { // 2^25 alone
        EXPECT_NO_THROW(planner::bluestein_tree(two26 / 4, make_options(m)));
    }
    unlowerable(two26 / 4 + 1, make_options(two26), blob);
    EXPECT_NO_THROW(planner::bluestein_tree(23059204, make_options()));
    unlowerable(23059205, make_options(), blob);
    unlowerable(two26 / 2, make_options(), blob);
    // The cap itself: at M = 40500000 the blob of 18323996 has exactly 2^31 bytes, and one more
    // point adds 24 (16 of chirp, and 4 of gather padded to 8). Only the tree is asked for: a
    // planner with a looser cap would go on to compute 2^31 bytes of tables.
    EXPECT_EQ(blob_bytes(predicted(18323996, 40500000, false)), std::uint64_t{1} << 31);
    EXPECT_EQ(blob_bytes(predicted(18323997, 40500000, false)), (std::uint64_t{1} << 31) + 24);
    EXPECT_NO_THROW(planner::bluestein_tree(18323996, make_options(40500000)));
    EXPECT_EQ(limit_of([] { planner::bluestein_tree(18323997, make_options(40500000)); }),
              static_cast<int>(blob));
    // 2^26 has M = 2^27, whose two buffers are exactly the work area's 2^28 elements.
    unlowerable(two26, make_options(), blob);
    unlowerable(two26 + 1, make_options(), work);
    unlowerable(4294967295, make_options(), work);
    // A malformed request is refused as one at any n.
    refuses(two26 + 1, make_options(7));
}

// ---- Accuracy -----------------------------------------------------------------------------------

struct accuracy_run {
    failure_list failures;
    std::size_t plans = 0;
    double worst = 0; // the largest error as a fraction of its bound
};

// Every algorithm (shapes_of) of n, in both placements and both directions, against the reference
// within 8*u*L. L is worked out here by decision D3 (expected_depth); lower() has checked that the
// tree records the same K and gives the same L. Each plan is loaded with fcp_load and its header
// checked first.
void check_accuracy(std::uint64_t n, accuracy_run &run)
{
    const reference_set r(n);
    for (bluestein_options o : shapes_of(n)) {
        const double limit = ref::error_bound(expected_depth(n, length_of(n, o)));
        for (bool in_place : {false, true}) {
            for (bool inverse : {false, true}) {
                o.in_place = in_place;
                o.inverse = inverse;
                double err = 0;
                const std::string why = what_of([&] {
                    const test::loaded_plan lp(format::serialize(lower(n, o).plan));
                    require_loads(lp, n, o);
                    err = max_error(lp, r, inverse);
                });
                if (!why.empty() || !(err <= limit)) {
                    run.failures.add(name_of(n, o) + ": error " + scientific(err) + " above " +
                                     scientific(limit) + " " + why);
                    continue;
                }
                ++run.plans;
                if (limit > 0) { // L = 0 only for n = 1, whose error must be 0
                    run.worst = std::max(run.worst, err / limit);
                }
            }
        }
    }
}

// The hard bound ||yhat - y||_2 / ||y||_2 <= 8*u*L (docs/plan.md section 3), against the
// double-double naive DFT on the four pre-registered inputs (docs/prereg.md section 4): every
// non-test n <= 512, n = 1 included, at the smallest M and the power of two, with the GENERIC op
// and with Stockham passes where M <= 64. The range stays at n <= 512 so the case is cheap under
// the sanitizers (M2 critique G1); the exit sweep covers the rest.
TEST(Bluestein, NonTestNWithinTheBound)
{
    accuracy_run run;
    const std::vector<std::uint64_t> ns = non_test_lengths(1, 512);
    for (std::uint64_t n : ns) {
        check_accuracy(n, run);
    }
    EXPECT_EQ(run.failures.count(), 0u) << run.failures.text();
    EXPECT_EQ(ns.size(), 435u); // from lengths.tsv, by a script, as their 890 algorithms
    EXPECT_EQ(run.plans, 4u * 890);
    RecordProperty("worst_fraction_of_bound", scientific(run.worst));
}

// The same for 509, 1031, 2039, 4095 and 4097, in cases small enough that none does much more
// double-double work than Rader's 4079 alone. Of their Ms, 4096 and 8192 are test lengths: inner
// lengths only.
void check_stress(const std::vector<std::uint64_t> &ns, const std::vector<std::uint64_t> &ms,
                  unsigned depth, std::size_t algorithms)
{
    accuracy_run run;
    std::set<std::uint64_t> lengths;
    for (std::uint64_t n : ns) {
        prereg::require_non_test(n);
        for (const bluestein_options &o : shapes_of(n)) {
            lengths.insert(length_of(n, o));
            EXPECT_EQ(expected_depth(n, length_of(n, o)), depth);
        }
        check_accuracy(n, run);
    }
    EXPECT_EQ(run.failures.count(), 0u) << run.failures.text();
    EXPECT_EQ(lengths, (std::set<std::uint64_t>(ms.begin(), ms.end())));
    EXPECT_EQ(run.plans, 4 * algorithms);
    testing::Test::RecordProperty("worst_fraction_of_bound", scientific(run.worst));
}

TEST(Bluestein, Stress509WithinTheBound)
{
    check_stress({509}, {1024}, 9 + 3 * 10, 1); // 2n - 1 = 1017, and both choices are 1024
}

TEST(Bluestein, Stress1031And2039WithinTheBound)
{
    check_stress({1031, 2039}, {2100, 4096}, 11 + 3 * 12, 3); // 2039: both choices are 4096
}

TEST(Bluestein, Stress4095WithinTheBound)
{
    check_stress({4095}, {8192}, 12 + 3 * 13, 1); // 2n - 1 = 8189, and both choices are 8192
}

TEST(Bluestein, Stress4097WithinTheBound)
{
    check_stress({4097}, {8232, 16384}, 13 + 3 * 14, 2);
}

} // namespace
