// The Rader lowering (fcp/planner/rader.hpp; docs/lowerings/rader.md) against its model,
// tools/lowerings/lower_rader.py, and against its own invariants: the IR validator, the index
// maps, the documented resources, planner-bug mutants and null controls, and the hard error bound
// 8*u*L on the four pre-registered inputs.
//
// docs/prereg.md section 2 (deviation 1): the model's corpus holds test lengths, so its case,
// PlannerCorpus.RaderMatchesTheModel, is one aggregate case. Every other aggregate takes only
// primes p that are not test lengths; the length N2 of such a p's two transforms may be one, as a
// node of any plan may, and then it is never a plan of its own. One of them is 8192, a test
// length: the stress length 4079 has M = 8192 in form (b), and nothing here plans or runs a
// transform of length 8192 by itself. Every single-length case passes each length its trees hold
// through require_non_test. No aggregate prints anything per length: each collects its failures
// and reports them once, at the end.
#include "fcp/fcp.h"
#include "fcp/plan.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/kernel_fft.hpp"
#include "fcp/planner/numtheory.hpp"
#include "fcp/planner/rader.hpp"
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
using planner::candidate;
using planner::rader_form;
using planner::rader_options;
using planner::tree;

constexpr std::uint64_t kRadixMax = 64; // the largest DFT one op can do

bool fixed_radix(std::uint64_t r)
{
    return r == 2 || r == 3 || r == 4 || r == 5 || r == 7 || r == 8 || r == 16;
}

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

// ---- Requests -----------------------------------------------------------------------------------

rader_options make_options(rader_form form, std::uint64_t m = 0, rader_form child = rader_form::a,
                           bool fuse = false, bool in_place = false, bool inverse = false)
{
    rader_options o;
    o.form = form;
    o.m = m;
    o.child = child;
    o.fuse = fuse;
    o.in_place = in_place;
    o.inverse = inverse;
    return o;
}

std::string name_of(std::uint64_t p, const rader_options &o)
{
    return std::to_string(p) + (o.form == rader_form::a ? " (a)" : " (b)") +
           (o.m != 0 ? " M=" + std::to_string(o.m) : "") +
           (o.child == rader_form::b ? " child (b)" : "") + (o.fuse ? " fuse" : "") +
           (o.in_place ? " IN_PLACE" : "") + (o.inverse ? " inverse" : " forward");
}

// The odd primes in [3, hi] that are not test lengths.
std::vector<std::uint64_t> non_test_odd_primes(std::uint64_t hi)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t p = 3; p <= hi; p += 2) {
        if (planner::is_prime(p) && !prereg::is_test_length(p)) {
            out.push_back(p);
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

std::uint64_t smallest_m(std::uint64_t p)
{
    std::uint64_t m = 2 * p - 3;
    while (!smooth7(m)) {
        ++m;
    }
    return m;
}

// The prime factors of n above 64, the passes only a nested block can do.
std::vector<std::uint64_t> big_factors(std::uint64_t n)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t f : planner::factor(n)) {
        if (f > kRadixMax) {
            out.push_back(f);
        }
    }
    return out;
}

unsigned ceil_log2(std::uint64_t n)
{
    unsigned k = 0;
    while ((std::uint64_t{1} << k) < n) {
        ++k;
    }
    return k;
}

// The K a block with transforms of length n must record, by decision D3 on kernel_fft's own tree
// (kernel_fft.hpp), worked out here: ceil(log2 n), plus, when n has a prime factor f above 64,
// three transforms of length the power of two >= 2f - 1 for the largest one. A K above this one
// would loosen the bound 8*u*L without a failure.
unsigned expected_kernel_depth(std::uint64_t n)
{
    unsigned extra = 0;
    for (std::uint64_t f : big_factors(n)) {
        extra = std::max(extra, 3 * ceil_log2(2 * f - 1));
    }
    return ceil_log2(n) + extra;
}

// What rader.md says the plan of (p, o) holds at each nesting level, outermost first, worked out
// here from the factorisations alone: the block's prime, its form and the length N2 of its
// transforms, whether its kernel is folded (option fuse, at N2 > 64 with a fixed pass 1, which is
// N2 7-smooth), and its K.
struct level {
    std::uint64_t q = 0;
    rader_form form = rader_form::a;
    std::uint64_t n2 = 0;
    bool fuse = false;
    unsigned kernel_depth = 0;
    friend bool operator==(const level &, const level &) = default;
};

std::vector<level> expected_levels(std::uint64_t p, const rader_options &o)
{
    std::vector<level> out;
    std::uint64_t q = p;
    rader_form form = o.form;
    std::uint64_t m = o.m;
    for (;;) {
        const std::uint64_t n2 = form == rader_form::a ? q - 1 : (m != 0 ? m : smallest_m(q));
        out.push_back(
            {q, form, n2, o.fuse && n2 > kRadixMax && smooth7(n2), expected_kernel_depth(n2)});
        const std::vector<std::uint64_t> big = big_factors(n2);
        if (big.empty()) {
            return out;
        }
        q = big.front(); // the tests that call this take p with one such factor per level
        form = o.child;
        m = 0;
    }
}

// The same list, read off a tree: the two transforms of a block are one tree, and a nested block
// is the child of their pass 1.
std::vector<level> levels_of(const tree &root)
{
    std::vector<level> out;
    const tree *t = &root;
    for (;;) {
        out.push_back({t->n, t->kind == candidate::rader_unpadded ? rader_form::a : rader_form::b,
                       t->m, t->fuse, t->kernel_depth.value()});
        if (t->children.size() != 2 || t->children[0] != t->children[1]) {
            throw std::logic_error("a Rader node's transforms are not two equal trees");
        }
        const tree &inner = t->children[0];
        if (inner.kind != candidate::cooley_tukey || inner.children.empty()) {
            return out;
        }
        t = &inner.children[0];
    }
}

// The distinct algorithms for one p, each as its options with the direction and placement left at
// their defaults: form (a) with each child form (one when nothing is nested), form (b) at the
// smallest M and at the power of two (one when they are equal), each also fused where some level
// folds its kernel.
std::vector<rader_options> shapes_of(std::uint64_t p)
{
    std::vector<rader_options> base{make_options(rader_form::a)};
    if (!big_factors(p - 1).empty()) {
        base.push_back(make_options(rader_form::a, 0, rader_form::b));
    }
    base.push_back(make_options(rader_form::b));
    const std::uint64_t pow2 = planner::next_pow2(2 * p - 3);
    if (pow2 != smallest_m(p)) {
        base.push_back(make_options(rader_form::b, pow2));
    }
    std::vector<rader_options> out;
    for (rader_options o : base) {
        out.push_back(o);
        o.fuse = true;
        const std::vector<level> levels = expected_levels(p, o);
        if (std::any_of(levels.begin(), levels.end(), [](const level &l) { return l.fuse; })) {
            out.push_back(o);
        }
    }
    return out;
}

// ---- Single-length cases: every node length is a non-test length --------------------------------

void require_non_test_tree(const tree &t)
{
    prereg::require_non_test(t.n);
    for (const tree &c : t.children) {
        require_non_test_tree(c);
    }
}

// ---- Loading and running ------------------------------------------------------------------------

std::string what_of(const std::function<void()> &f)
{
    try {
        f();
    } catch (const std::exception &e) {
        return e.what();
    }
    return "";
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
std::string load_error(const test::loaded_plan &lp, std::uint64_t n, bool inverse, bool in_place)
{
    if (lp.status() != FCP_OK) {
        return fcp_status_name(lp.status());
    }
    const std::uint32_t want =
        (inverse ? FCP_PLAN_INVERSE : 0u) | (in_place ? FCP_PLAN_IN_PLACE : 0u);
    if (fcp_plan_n(lp.get()) != n || fcp_plan_flags(lp.get()) != want) {
        return "loaded with n " + std::to_string(fcp_plan_n(lp.get())) + " flags " +
               std::to_string(fcp_plan_flags(lp.get()));
    }
    return "";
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

// One line of index.tsv (tools/corpus/rader.py documents the columns).
struct corpus_case {
    std::string name;
    std::string group;
    std::uint64_t p = 0;
    rader_options opt; // m = 0 where the model chose the smallest M itself
    std::uint64_t n2 = 0;
    std::vector<std::pair<std::size_t, std::uint64_t>> kernels; // (table id, length), by id
};

std::string corpus_dir()
{
    return FCP_CORPUS_RADER_DIR;
}

std::vector<corpus_case> read_index()
{
    std::ifstream f(corpus_dir() + "/index.tsv");
    if (!f) {
        throw std::runtime_error("no Rader corpus in " + corpus_dir() +
                                 " (ctest runs tools/planner_corpus.py --family rader first)");
    }
    auto form_of = [](const std::string &s, const std::string &line) {
        if (s != "a" && s != "b") {
            throw std::runtime_error("bad Rader form: " + line);
        }
        return s == "a" ? rader_form::a : rader_form::b;
    };
    std::vector<corpus_case> out;
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        corpus_case c;
        std::string form;
        std::string child;
        std::string kernels;
        int fuse = -1;
        int inverse = -1;
        int in_place = -1;
        if (!(in >> c.name >> c.group >> c.p >> form >> c.opt.m >> c.n2 >> fuse >> child >>
              inverse >> in_place >> kernels) ||
            fuse < 0 || fuse > 1 || inverse < 0 || inverse > 1 || in_place < 0 || in_place > 1) {
            throw std::runtime_error("bad Rader index line: " + line);
        }
        c.opt.form = form_of(form, line);
        c.opt.child = form_of(child, line);
        c.opt.fuse = fuse != 0;
        c.opt.inverse = inverse != 0;
        c.opt.in_place = in_place != 0;
        std::istringstream list(kernels);
        std::string item;
        while (std::getline(list, item, ',')) {
            std::istringstream pair(item);
            std::size_t id = 0;
            std::uint64_t len = 0;
            char colon = 0;
            if (!(pair >> id >> colon >> len) || colon != ':') {
                throw std::runtime_error("bad Rader kernel list: " + line);
            }
            c.kernels.emplace_back(id, len);
        }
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

// "" when the C++ bytes are the model's: every byte outside COMPLEX table data equal; every kernel
// table (the index names them) within 1e-13 of the model's in norm, because the model computes
// it with its own recursive FFT and the planner with kernel_fft, so single entries can differ by
// the rounding of a whole transform; and every other COMPLEX value, a root or a twiddle, within
// 4e-15, as tests/planner_test.cpp holds the Stockham twiddles.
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
    std::vector<bool> is_complex(got.size(), false);
    for (auto [lo, hi] : complex_ranges(mine)) {
        for (std::size_t k = lo; k < hi; ++k) {
            is_complex[k] = true;
        }
    }
    for (std::size_t k = 0; k < got.size(); ++k) {
        if (!is_complex[k] && got[k] != want[k]) {
            return "byte " + std::to_string(k) + " differs";
        }
    }
    std::vector<bool> is_kernel(mine.tables.size(), false);
    for (const auto &[id, len] : c.kernels) {
        if (id >= mine.tables.size() || theirs.tables[id].kind != format::kTabComplex ||
            theirs.tables[id].re.size() != len || is_kernel[id]) {
            return "the index's kernel tables are not the plan's";
        }
        is_kernel[id] = true;
    }
    for (std::size_t t = 0; t < mine.tables.size(); ++t) {
        const format::table &a = mine.tables[t];
        const format::table &b = theirs.tables[t];
        if (a.re.size() != b.re.size() || a.im.size() != b.im.size()) {
            return "table " + std::to_string(t) + " length differs";
        }
        if (is_kernel[t]) {
            const double d = norm_difference(a, b);
            if (!(d <= kKernelTolerance)) {
                return "kernel table " + std::to_string(t) + " is " + std::to_string(d * 1e13) +
                       "e-13 from the model's in norm";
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

std::string scientific(double v)
{
    std::ostringstream out;
    out.precision(3);
    out << std::scientific << v;
    return out.str();
}

// The model's bytes for every corpus case, the serialise/parse round trip on both blobs, fcp_load
// on both, and the IR validator against the case's tree. One aggregate case: the corpus holds
// test lengths.
TEST(PlannerCorpus, RaderMatchesTheModel)
{
    const std::vector<corpus_case> cases = read_index();

    // The corpus is what tools/corpus/rader.py documents (GROUP_COUNTS), so an empty or short one
    // fails here: the 393 plans of the model's self-test in their nine groups, and the 96 of the
    // options group, which combine what the self-test's groups do not.
    const std::map<std::string, std::size_t> want_groups = {
        {"small", 216}, {"large", 8}, {"fused", 62},   {"pow2", 54},    {"in_place", 32},
        {"p859", 4},    {"p2663", 2}, {"chains_a", 8}, {"chains_b", 7}, {"options", 96}};
    std::map<std::string, std::size_t> groups;
    std::map<std::tuple<rader_form, bool>, std::set<std::uint64_t>> small; // form, inverse: p
    std::set<std::uint64_t> pow2;
    std::set<std::uint64_t> primes;
    std::set<std::size_t> depths; // nesting levels
    std::set<std::tuple<std::uint64_t, rader_form, std::uint64_t, rader_form, bool, bool, bool>>
        options;
    for (const corpus_case &c : cases) {
        ++groups[c.group];
        primes.insert(c.p);
        depths.insert(c.kernels.size());
        if (c.group == "small") {
            small[{c.opt.form, c.opt.inverse}].insert(c.p);
        } else if (c.group == "pow2") {
            pow2.insert(c.p);
        } else if (c.group == "options") {
            options.emplace(c.p, c.opt.form, c.n2, c.opt.child, c.opt.fuse, c.opt.in_place,
                            c.opt.inverse);
        }
    }
    std::set<std::uint64_t> odd_primes;
    for (std::uint64_t p = 3; p <= 257; ++p) {
        if (planner::is_prime(p)) {
            odd_primes.insert(p);
        }
    }
    EXPECT_EQ(groups, want_groups);
    EXPECT_EQ(cases.size(), 489u);
    EXPECT_EQ(odd_primes.size(), 54u);
    EXPECT_EQ(small.size(), 4u); // both forms in both directions
    for (const auto &[key, ps] : small) {
        EXPECT_EQ(ps, odd_primes);
    }
    EXPECT_EQ(pow2, odd_primes);
    std::set<std::uint64_t> want_primes = odd_primes;
    want_primes.insert({509, 521, 839, 859, 1019, 1031, 1607, 2039, 2663, 2879, 4079});
    EXPECT_EQ(primes, want_primes);
    EXPECT_EQ(depths, (std::set<std::size_t>{1, 2, 3, 4, 5, 6}));
    // 4 nested p x 2 child forms, 127 (a), and 89 (b) at 3 M, each fused or not, in place or not,
    // in both directions, and no two the same.
    EXPECT_EQ(options.size(), 96u);

    failure_list failures;
    corpus_stats stats;
    for (const corpus_case &c : cases) {
        format::plan mine;
        tree t;
        try {
            mine = planner::rader(c.p, c.opt);
            t = planner::rader_tree(c.p, c.opt);
        } catch (const std::exception &e) {
            failures.add(c.name + ": " + e.what());
            continue;
        }
        std::vector<std::uint8_t> got;
        std::vector<std::uint8_t> want;
        try {
            got = format::serialize(mine);
            want = read_file(corpus_dir() + "/" + c.name + ".blob");
        } catch (const std::exception &e) {
            failures.add(c.name + ": " + e.what());
            continue;
        }
        const std::string bytes = byte_difference(c, mine, got, want, stats);
        if (!bytes.empty()) {
            failures.add(c.name + ": " + bytes);
            continue;
        }
        for (const std::vector<std::uint8_t> *blob : {&got, &want}) {
            const char *whose = blob == &got ? "the C++ blob" : "the model's blob";
            const std::string trip = what_of([&] {
                if (format::serialize(format::parse(*blob)) != *blob) {
                    throw std::runtime_error("serialize(parse(blob)) differs");
                }
            });
            if (!trip.empty()) {
                failures.add(c.name + ": " + whose + ": " + trip);
            }
            const std::string load =
                load_error(test::loaded_plan(*blob), c.p, c.opt.inverse, c.opt.in_place);
            if (!load.empty()) {
                failures.add(c.name + ": " + whose + " does not load: " + load);
            }
        }
        const std::string v = what_of([&] {
            planner::validate(t, mine, c.opt.inverse, c.opt.in_place);
            // The tree holds the levels the plan has: a block's kernel is made after its first
            // transform, so the innermost block's has the lowest id.
            const std::vector<level> levels = levels_of(t);
            std::vector<std::uint64_t> lens;
            for (const auto &[id, len] : c.kernels) {
                lens.insert(lens.begin(), len);
            }
            std::vector<std::uint64_t> n2s;
            for (const level &l : levels) {
                n2s.push_back(l.n2);
            }
            if (levels != expected_levels(c.p, c.opt) || n2s != lens || n2s.front() != c.n2) {
                throw std::runtime_error("the tree's nesting levels are not the plan's");
            }
        });
        if (!v.empty()) {
            failures.add(c.name + ": " + v);
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    EXPECT_GT(stats.root_values, 0u);
    EXPECT_GE(stats.kernel_tables, cases.size()); // at least one per plan
    RecordProperty("worst_kernel_difference", scientific(stats.worst_kernel));
}

// ---- The tree -----------------------------------------------------------------------------------

// The text of the trees this PR's choices are named by, with the recorded K of kernel_fft: 7-smooth
// and small factors give ceil(log2 N2), and N2 = 166 = 2*83 gives 8 + 3*8 (kernel_fft does the
// prime 83 by its own Bluestein transform of length 256).
TEST(Rader, TreesNameTheChoices)
{
    struct row {
        std::uint64_t p;
        rader_options opt;
        const char *text;
        unsigned depth;
    };
    const std::vector<row> rows = {
        {43, make_options(rader_form::a), "rader 43 a M=42 K=6 (direct 42) (direct 42)", 6 + 3 * 6},
        {257, make_options(rader_form::a),
         "rader 257 a M=256 K=8 (stockham 256 dit [16 16]) (stockham 256 dit [16 16])", 9 + 3 * 8},
        {89, make_options(rader_form::b),
         "rader 89 b M=175 K=8 (stockham 175 dit [7 5 5]) (stockham 175 dit [7 5 5])", 7 + 3 * 8},
        {89, make_options(rader_form::b, 189, rader_form::a, true),
         "rader 89 b M=189 K=8 fuse (stockham 189 dit [7 3 3 3]) (stockham 189 dit [7 3 3 3])",
         7 + 3 * 8},
        // fuse has no effect where pass 1 is not a fixed radix: 88 = 11 * 8, and 166 = 83 * 2
        // with 82 = 41 * 2 inside it.
        {89, make_options(rader_form::a, 0, rader_form::a, true),
         "rader 89 a M=88 K=7 (stockham 88 dit [11 8]) (stockham 88 dit [11 8])", 7 + 3 * 7},
        {167, make_options(rader_form::a, 0, rader_form::a, true),
         "rader 167 a M=166 K=32 "
         "(stockham 166 dit [83 2] (rader 83 a M=82 K=7 (stockham 82 dit [41 2]) "
         "(stockham 82 dit [41 2]))) "
         "(stockham 166 dit [83 2] (rader 83 a M=82 K=7 (stockham 82 dit [41 2]) "
         "(stockham 82 dit [41 2])))",
         // 8, then twice (8 + the nested block's 3 * 7), and K
         8 + 2 * (8 + 3 * 7) + 32},
        // The same with a padded child, M = 168 = 8*7*3: the nested block adds 3 * 8.
        {167, make_options(rader_form::a, 0, rader_form::b),
         "rader 167 a M=166 K=32 "
         "(stockham 166 dit [83 2] (rader 83 b M=168 K=8 (stockham 168 dit [8 7 3]) "
         "(stockham 168 dit [8 7 3]))) "
         "(stockham 166 dit [83 2] (rader 83 b M=168 K=8 (stockham 168 dit [8 7 3]) "
         "(stockham 168 dit [8 7 3])))",
         8 + 2 * (8 + 3 * 8) + 32},
    };
    for (const row &r : rows) {
        SCOPED_TRACE(r.text);
        prereg::require_non_test(r.p);
        const tree t = planner::rader_tree(r.p, r.opt);
        require_non_test_tree(t);
        EXPECT_EQ(planner::to_text(t), r.text);
        EXPECT_EQ(planner::from_text(r.text), t);
        EXPECT_EQ(planner::accuracy_depth(t), r.depth);
        EXPECT_NO_THROW(planner::validate_tree(t));
        // Direction and placement are not the tree's.
        rader_options other = r.opt;
        other.inverse = true;
        other.in_place = true;
        EXPECT_EQ(planner::rader_tree(r.p, other), t);
    }
}

// ---- The IR validator ---------------------------------------------------------------------------

// validate(tree, plan) on every distinct algorithm (shapes_of) of every non-test odd prime
// p <= 1024, with and without IN_PLACE in both directions, and, for p <= 128, on every M form (b)
// may use. Each plan also loads with fcp_load and the requested header, and each tree has the
// levels rader.md gives it.
TEST(Rader, EveryPlanValidates)
{
    failure_list failures;
    // form (b) or not, child (b), fused at some level, in place, inverse
    std::set<std::tuple<bool, bool, bool, bool, bool>> seen;
    std::set<std::size_t> depths;
    auto check = [&](std::uint64_t p, rader_options o) {
        std::size_t passed = 0;
        for (bool in_place : {false, true}) {
            for (bool inverse : {false, true}) {
                o.in_place = in_place;
                o.inverse = inverse;
                const std::string why = what_of([&] {
                    const format::plan plan = planner::rader(p, o);
                    const tree t = planner::rader_tree(p, o);
                    planner::validate(t, plan, inverse, in_place);
                    if (levels_of(t) != expected_levels(p, o)) {
                        throw std::runtime_error("the tree's nesting levels are wrong");
                    }
                    const std::string load = load_error(test::loaded_plan(format::serialize(plan)),
                                                        p, inverse, in_place);
                    if (!load.empty()) {
                        throw std::runtime_error("does not load: " + load);
                    }
                    depths.insert(levels_of(t).size());
                });
                if (!why.empty()) {
                    failures.add(name_of(p, o) + ": " + why);
                    continue;
                }
                ++passed;
                seen.emplace(o.form == rader_form::b, o.child == rader_form::b, o.fuse, in_place,
                             inverse);
            }
        }
        return passed;
    };
    std::size_t plans = 0;
    for (std::uint64_t p : non_test_odd_primes(1024)) {
        for (const rader_options &o : shapes_of(p)) {
            plans += check(p, o);
        }
    }
    std::size_t every_m = 0;
    for (std::uint64_t p : non_test_odd_primes(128)) {
        const std::uint64_t lo = 2 * p - 3;
        for (std::uint64_t m : planner::smooth7_in(lo, planner::next_pow2(lo))) {
            every_m += check(p, make_options(rader_form::b, m));
            if (m > kRadixMax) { // form (b)'s pass 1 is always a fixed radix above 64
                every_m += check(p, make_options(rader_form::b, m, rader_form::a, true));
            }
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    // From lengths.tsv and the factorisations, by a script: 784 algorithms of the 137 non-test odd
    // primes <= 1024, and 239 (M, fuse) of the 15 non-test odd primes <= 128, times 4.
    EXPECT_EQ(plans, 4u * 784);
    EXPECT_EQ(every_m, 4u * 239);
    EXPECT_EQ(seen.size(), 24u); // (a) with child (a) or (b), and (b): fused, placement, direction
    EXPECT_EQ(depths, (std::set<std::size_t>{1, 2, 3, 4})); // 719: 359, 179, 89
}

// ---- The index maps -----------------------------------------------------------------------------

// G (the gather) and P (the scatter) are bijections and have the inverses rader.md's derivation
// needs (docs/plan.md section 3, property tests), over every non-test odd prime p <= 4096: G onto
// [1, p), with the discrete logarithm as its inverse; P of [0, p). For p <= 256 also the identity
// that makes the block a DFT (section 2): the output at t sums x[G[m]] omega^(G[m] G[t]), and
// G[m] P[1 + t] = G[(m + t) mod (p - 1)], so it is a correlation; and g is the smallest generator,
// by the orders of the smaller elements. For p <= 512 the top-level tables of the plans are the two
// maps, whatever the form.
TEST(Rader, IndexMapsAreBijections)
{
    failure_list failures;
    std::size_t maps = 0;
    std::size_t identities = 0;
    std::size_t plans = 0;
    for (std::uint64_t p : non_test_odd_primes(4096)) {
        std::vector<std::uint32_t> in;
        std::vector<std::uint32_t> out;
        const std::uint64_t g = planner::primitive_root(p);
        const std::string why = what_of([&] {
            in = planner::rader_input_map(p);
            out = planner::rader_output_map(p);
        });
        const std::uint64_t L = p - 1;
        if (!why.empty() || in.size() != L || out.size() != p) {
            failures.add(std::to_string(p) + ": " + (why.empty() ? std::string("length") : why));
            continue;
        }
        std::vector<std::uint64_t> log(p, p);   // log[v] = m with G[m] = v
        std::vector<std::uint64_t> where(p, p); // where[k] = i with P[i] = k
        bool ok = in[0] == 1 && out[0] == 0;
        for (std::uint64_t m = 0; m < L && ok; ++m) {
            ok = in[m] >= 1 && in[m] < p && log[in[m]] == p && out[1 + m] == in[m] &&
                 (m == 0 || in[m] == g * in[m - 1] % p);
            if (ok) {
                log[in[m]] = m;
            }
        }
        for (std::uint64_t i = 0; i < p && ok; ++i) {
            ok = out[i] < p && where[out[i]] == p;
            if (ok) {
                where[out[i]] = i;
            }
        }
        // Injective on sets of the right sizes, so bijective; the inverses, composed both ways.
        ok = ok && log[0] == p && where[0] == 0;
        for (std::uint64_t v = 1; v < p && ok; ++v) {
            ok = log[v] < L && in[log[v]] == v && where[v] == 1 + log[v] && out[where[v]] == v;
        }
        if (!ok) {
            failures.add(std::to_string(p) + ": not the documented bijections");
            continue;
        }
        ++maps;
        if (p <= 256) {
            for (std::uint64_t m = 0; m < L && ok; ++m) {
                for (std::uint64_t t = 0; t < L && ok; ++t) {
                    ok = std::uint64_t{in[m]} * out[1 + t] % p == in[(m + t) % L];
                }
            }
            for (std::uint64_t h = 1; h < g && ok; ++h) { // no smaller element has order p - 1
                std::uint64_t v = h;
                std::uint64_t order = 1;
                while (v != 1) {
                    v = v * h % p;
                    ++order;
                }
                ok = order < L;
            }
            if (!ok) {
                failures.add(std::to_string(p) + ": the maps do not give a correlation");
                continue;
            }
            ++identities;
        }
        if (p > 512) {
            continue;
        }
        for (rader_form form : {rader_form::a, rader_form::b}) {
            const std::string bad = what_of([&] {
                const format::plan plan = planner::rader(p, make_options(form));
                const format::table &gather = plan.tables.at(0);
                const format::table &scatter = plan.tables.at(plan.ops.back().dst.index);
                if (gather.entries != in || gather.flags != 0 || gather.bound != p ||
                    scatter.entries != out || scatter.flags != format::kTabPerm ||
                    scatter.bound != p) {
                    throw std::runtime_error("its tables are not the maps");
                }
            });
            if (!bad.empty()) {
                failures.add(name_of(p, make_options(form)) + ": " + bad);
                continue;
            }
            ++plans;
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    // From lengths.tsv, by a script: the non-test odd primes <= 4096, <= 256 and <= 512.
    EXPECT_EQ(maps, 517u);
    EXPECT_EQ(identities, 32u);
    EXPECT_EQ(plans, 2u * 68);
    EXPECT_THROW(planner::rader_input_map(2), std::invalid_argument);
    EXPECT_THROW(planner::rader_output_map(35), std::invalid_argument);        // 5 * 7
    EXPECT_THROW(planner::rader_input_map(4294967311), std::invalid_argument); // a prime > 2^32
}

// ---- Resources ----------------------------------------------------------------------------------

// What a plan uses, by rader.md sections 4 and 8, worked out from its tree.
struct footprint {
    std::uint64_t ops = 0;
    std::uint64_t work = 0;       // W(P)
    std::uint64_t work_elems = 0; // the work area
    std::uint64_t scratch = 0;    // SCRATCH buffers
    std::uint64_t tables = 0;
    std::uint64_t table_bytes = 0; // the table data of the blob
    friend bool operator==(const footprint &, const footprint &) = default;
};

void add_block(footprint &f, const tree &block, std::uint64_t B, bool copies_x0);

// Ops and work of one transform on B vectors. A codelet pass costs N*B, a generic one of radix r
// N*r*B, with a twiddle CMUL of N*B more at l > 1.
void add_transform(footprint &f, const tree &t, std::uint64_t B, bool virtual_input)
{
    if (t.kind == candidate::codelet || t.kind == candidate::direct) {
        f.ops += 1;
        f.work += t.kind == candidate::codelet ? t.n * B : t.n * t.n * B;
        return;
    }
    for (std::size_t i = 0; i < t.radices.size(); ++i) {
        const std::uint64_t r = t.radices[i];
        if (i == 0 && !t.children.empty()) {
            add_block(f, t.children[0], B * (t.n / r), virtual_input);
        } else if (fixed_radix(r)) {
            f.ops += 1;
            f.work += t.n * B;
        } else {
            f.ops += i == 0 ? 1 : 2;
            f.work += t.n * r * B + (i == 0 ? 0 : t.n * B);
        }
    }
}

// Ops and work of one block of B vectors: the x0 copy, form (b)'s gather and zeros, the two
// transforms, the kernel CMUL unless it is folded, and the ADDB.
void add_block(footprint &f, const tree &block, std::uint64_t B, bool copies_x0)
{
    const bool padded = block.kind == candidate::rader_padded;
    if (copies_x0) {
        f.ops += 1;
        f.work += B;
    }
    if (padded) {
        f.ops += 2;
        f.work += block.m * B;
    }
    add_transform(f, block.children.at(0), B, !padded);
    if (!block.fuse) {
        f.ops += 1;
        f.work += block.m * B;
    }
    add_transform(f, block.children.at(1), B, false);
    f.ops += 1;
    f.work += block.n * B;
}

std::uint64_t index_bytes(std::uint64_t len)
{
    return (4 * len + 7) / 8 * 8;
}

footprint predicted(const tree &root, bool in_place)
{
    footprint f;
    add_block(f, root, 1, in_place);
    std::set<std::pair<std::uint64_t, std::uint64_t>> twiddles; // (l, r)
    std::set<std::uint64_t> roots;
    const tree *t = &root;
    std::uint64_t B = 1;
    f.scratch = 1; // V
    for (std::uint64_t depth = 0;; ++depth) {
        const bool padded = t->kind == candidate::rader_padded;
        const tree &inner = t->children.at(0);
        const std::uint64_t passes = inner.radices.empty() ? 1 : inner.radices.size();
        // V's region: A, then (A_0, D), and the copied x0 cells. Then the buffers of the level: R
        // in form (b), and Ta and Tb as the passes need them (the CMUL's output is R, else Ta).
        const bool cells = depth > 0 || in_place;
        const std::uint64_t buffers =
            padded ? (passes == 1 ? 1 : 2) : (passes == 1 || (t->fuse && passes == 2) ? 1 : 2);
        f.work_elems += (t->m + 1 + (cells ? 1 : 0)) * B + buffers * t->m * B;
        f.scratch += buffers;
        // Tables: K and P once per level (its blocks are alike), and one gather per place the
        // level's blocks read: through every enclosing level's own gather, or from its CMUL.
        f.tables += 2 + (depth + 1);
        f.table_bytes +=
            16 * t->m + index_bytes(t->n * B) + (depth + 1) * index_bytes((t->n - 1) * B);
        std::uint64_t l = 1;
        for (std::size_t i = 0; i < inner.radices.size(); ++i) {
            const std::uint64_t r = inner.radices[i];
            if (i > 0) {
                twiddles.emplace(l, r);
            }
            if (!fixed_radix(r) && r <= kRadixMax) {
                roots.insert(r);
            }
            l *= r;
        }
        if (inner.kind == candidate::direct) {
            roots.insert(inner.n);
        }
        if (inner.children.empty()) {
            break;
        }
        B *= inner.n / inner.radices[0];
        t = &inner.children[0];
    }
    f.tables += twiddles.size() + roots.size();
    for (const auto &[l, r] : twiddles) {
        f.table_bytes += 16 * l * r;
    }
    for (std::uint64_t r : roots) {
        f.table_bytes += 16 * r;
    }
    return f;
}

footprint measured(const format::plan &p, const test::loaded_plan &lp)
{
    footprint f;
    f.ops = p.ops.size();
    f.work = fcp_plan_work(lp.get());
    f.work_elems = p.work_elems;
    f.scratch = p.buffers.size() - 2;
    f.tables = p.tables.size();
    for (const format::table &t : p.tables) {
        f.table_bytes +=
            t.kind == format::kTabComplex ? 16 * t.re.size() : index_bytes(t.entries.size());
    }
    return f;
}

std::string to_string(const footprint &f)
{
    std::string out;
    for (std::uint64_t v : {f.ops, f.work, f.work_elems, f.scratch, f.tables, f.table_bytes}) {
        out += (out.empty() ? "" : " / ") + std::to_string(v);
    }
    return out;
}

// rader.md section 8: ops, W(P), work_elems, SCRATCH buffers, tables and table bytes of each plan,
// from the formulas. One aggregate over every algorithm (shapes_of) of the non-test odd primes
// p <= 1024 and of the stress primes, with and without IN_PLACE; and section 8's table of sizes, as
// it is printed there, at the p that are not test lengths, with its 4079 (b) line.
TEST(Rader, ResourcesMatchTheClosedForms)
{
    failure_list failures;
    std::size_t plans = 0;
    std::size_t nested = 0;
    std::vector<std::uint64_t> primes = non_test_odd_primes(1024);
    for (std::uint64_t p : {1019u, 1031u, 2039u, 4079u}) { // 509 is in the range
        prereg::require_non_test(p);
        if (p > 1024) {
            primes.push_back(p);
        }
    }
    auto sizes = [&](std::uint64_t p, const rader_options &o, footprint &got, footprint &formula) {
        return what_of([&] {
            const format::plan plan = planner::rader(p, o);
            const test::loaded_plan lp(format::serialize(plan));
            const std::string load = load_error(lp, p, o.inverse, o.in_place);
            if (!load.empty()) {
                throw std::runtime_error("does not load: " + load);
            }
            got = measured(plan, lp);
            formula = predicted(planner::rader_tree(p, o), o.in_place);
        });
    };
    for (std::uint64_t p : primes) {
        for (rader_options o : shapes_of(p)) {
            for (bool in_place : {false, true}) {
                o.in_place = in_place;
                footprint got;
                footprint formula;
                const std::string why = sizes(p, o, got, formula);
                if (!why.empty() || got != formula) {
                    failures.add(
                        name_of(p, o) + ": " +
                        (why.empty() ? to_string(got) + ", not " + to_string(formula) : why));
                    continue;
                }
                ++plans;
                nested += big_factors(expected_levels(p, o).front().n2).empty() ? 0 : 1;
            }
        }
    }
    struct row {
        std::uint64_t p;
        rader_options opt;
        footprint want;
    };
    const rader_options a = make_options(rader_form::a);
    const rader_options a_b = make_options(rader_form::a, 0, rader_form::b);
    const rader_options b = make_options(rader_form::b);
    for (const row &r :
         {row{5, a, {4, 17, 9, 2, 3, 104}}, row{167, a, {17, 28879, 995, 5, 10, 11904}},
          row{257, a, {6, 1537, 769, 3, 4, 10248}}, row{257, b, {10, 4353, 1537, 3, 5, 22536}},
          row{521, a, {8, 16641, 1561, 3, 6, 22680}}, row{521, b, {14, 13121, 3151, 3, 7, 49528}},
          row{859, a, {12, 48049, 2575, 3, 8, 43864}},
          row{1031, a, {23, 87811, 6171, 5, 12, 66080}},
          row{1031, a_b, {31, 50251, 9411, 5, 12, 70688}},
          row{1031, b, {14, 26231, 6301, 3, 7, 90008}},
          row{2039, a, {115, 218455, 24411, 9, 24, 233088}},
          row{2039, b, {10, 34807, 12289, 3, 5, 151480}},
          row{4079, a, {235, 890135, 61059, 11, 32, 574848}},
          row{2879, a, {347, 2699351, 51587, 13, 40, 489456}},
          // The line under the table: M = 8192 = 16*16*16*2. Its table bytes are
          // K, tw(16, 16), tw(256, 16), tw(4096, 2), G and P.
          row{4079, b, {12, 85999, 24577, 3, 6, 364408}}}) {
        prereg::require_non_test(r.p);
        footprint got;
        footprint formula;
        const std::string why = sizes(r.p, r.opt, got, formula);
        if (!why.empty() || got != r.want) {
            failures.add("section 8's table, " + name_of(r.p, r.opt) + ": " +
                         (why.empty() ? to_string(got) + ", not " + to_string(r.want) : why));
        }
        ++plans;
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    // 784 algorithms of the non-test odd primes <= 1024 (1019 among them) and 19 of 1031, 2039 and
    // 4079, times 2 placements, and 15 rows.
    EXPECT_EQ(plans, 2u * (784 + 19) + 15);
    EXPECT_GT(nested, 0u);
}

// ---- Planner-bug mutants and null controls ------------------------------------------------------

std::uint64_t other_generator(std::uint64_t p)
{
    for (std::uint64_t g = planner::primitive_root(p) + 1; g < p; ++g) {
        std::uint64_t v = g;
        std::uint64_t order = 1;
        while (v != 1) {
            v = v * g % p;
            ++order;
        }
        if (order == p - 1) {
            return g;
        }
    }
    throw std::logic_error("no second generator");
}

// h'_u = omega_p^(g^u) for u < live, periodic in u with period p - 1, and 0 from live on.
std::vector<std::complex<double>> kernel_input(std::uint64_t p, std::uint64_t n2, std::uint64_t g,
                                               std::uint64_t live, bool inverse)
{
    std::vector<std::complex<double>> h(n2);
    std::uint64_t e = 1;
    for (std::uint64_t u = 0; u < n2; ++u) {
        if (u < live) {
            h[u] = planner::omega(p, e, inverse);
        }
        e = e * g % p;
    }
    return h;
}

void set_kernel(format::table &t, const std::vector<std::complex<double>> &h, bool inverse)
{
    const std::vector<std::complex<double>> k = planner::kernel_fft(h, !inverse);
    ASSERT_EQ(t.re.size(), k.size());
    for (std::size_t i = 0; i < k.size(); ++i) {
        t.re[i] = k[i].real() / static_cast<double>(k.size());
        t.im[i] = k[i].imag() / static_cast<double>(k.size());
    }
}

// The table of the kernel of length n2: the AUX of a CMUL. (The other CMULs of a plan multiply by
// twiddles, and none of the plans below has one.)
format::table &kernel_table(format::plan &p, std::uint64_t n2)
{
    for (const format::op &o : p.ops) {
        if (o.opcode == format::kOpCmul && p.tables.at(o.aux.target).re.size() == n2) {
            return p.tables[o.aux.target];
        }
    }
    throw std::logic_error("no kernel CMUL of this length");
}

format::table &gather_table(format::plan &p) // the top-level G, the first table of every plan
{
    return p.tables.at(0);
}

format::table &scatter_table(format::plan &p) // the top-level P
{
    return p.tables.at(p.ops.back().dst.index);
}

std::vector<std::uint32_t> powers(std::uint64_t g, std::uint64_t p)
{
    std::vector<std::uint32_t> out;
    std::uint64_t v = 1;
    for (std::uint64_t m = 0; m + 1 < p; ++m) {
        out.push_back(static_cast<std::uint32_t>(v));
        v = v * g % p;
    }
    return out;
}

void drop_op(format::plan &p, std::uint8_t opcode) // the first op with this opcode
{
    const auto at = std::find_if(p.ops.begin(), p.ops.end(),
                                 [&](const format::op &o) { return o.opcode == opcode; });
    ASSERT_NE(at, p.ops.end());
    p.ops.erase(at);
}

// Planted planner bugs at five non-test primes' plans whose every length is a non-test length:
// 43 (a), N2 = 42 in one op, out of place and IN_PLACE; 89 (b), M = 175 = 7*5*5 and 189; 257 (a),
// N2 = 256 = 16*16; 167 (a), N2 = 166 = 2*83 with a nested block for 83. The first four kinds are
// lower_rader.py's _negative_controls (there at 13, 97 and 257; 13 and 97 are test lengths).
//
// Each mutant is refused by fcp_load with the rule named, or, where the mistake is a value or a
// permutation the verifier cannot judge, loads and computes a result far outside the bound (the
// model asks for an error above 1e-3). Each null control changes a plan without making it wrong:
// it loads and its error is within the bound, so the bound is not what rejects the mutants.
TEST(Rader, NegativeControls)
{
    struct base {
        std::uint64_t p;
        rader_options opt;
        tree t;
        format::plan plan;
    };
    const rader_options form_a = make_options(rader_form::a);
    const rader_options form_b = make_options(rader_form::b);
    auto make = [](std::uint64_t p, const rader_options &o) {
        prereg::require_non_test(p);
        base out{p, o, planner::rader_tree(p, o), {}};
        require_non_test_tree(out.t);
        out.plan = planner::rader(p, o);
        return out;
    };
    const base a43 = make(43, form_a);
    const base a43_ip = make(43, make_options(rader_form::a, 0, rader_form::a, false, true));
    const base b89 = make(89, form_b);
    const base b89_189 = make(89, make_options(rader_form::b, 189));
    const base a257 = make(257, form_a);
    const base a167 = make(167, form_a);
    std::map<std::uint64_t, reference_set> refs;
    for (std::uint64_t p : {43u, 89u, 167u, 257u}) {
        prereg::require_non_test(p);
        refs.emplace(p, reference_set(p));
    }
    auto bound = [](const base &b) { return ref::error_bound(planner::accuracy_depth(b.t)); };
    auto error_of = [&](const base &b, const test::loaded_plan &lp) {
        return max_error(lp, refs.at(b.p), b.opt.inverse);
    };

    struct mutant {
        fcp_status rule; // FCP_OK: it loads, and is wrong
        const char *name;
        const base *from;
        std::function<void(format::plan &)> edit;
    };
    const std::vector<mutant> mutants = {
        {FCP_E_D2_SCATTER, "P not PERM, 43 (a)", &a43,
         [](format::plan &p) { scatter_table(p).flags = 0; }},
        {FCP_E_D2_SCATTER, "P not PERM, 89 (b)", &b89,
         [](format::plan &p) { scatter_table(p).flags = 0; }},
        {FCP_E_D2_SCATTER, "the nested block's P not PERM, 167 (a)", &a167,
         [](format::plan &p) {
             const auto at = std::find_if(p.ops.begin(), p.ops.end(), [](const format::op &o) {
                 return o.opcode == format::kOpAddb;
             });
             ASSERT_NE(at->dst.index, p.ops.back().dst.index);
             p.tables.at(at->dst.index).flags = 0;
         }},
        {FCP_E_I1_UNINIT, "the CMUL dropped, 43 (a): T2 reads a scratch nothing wrote", &a43,
         [](format::plan &p) { drop_op(p, format::kOpCmul); }},
        // In form (b) the CMUL's output is R, which still holds the gathered input.
        {FCP_OK, "the CMUL dropped, 89 (b): T2 reads the gathered input", &b89,
         [](format::plan &p) { drop_op(p, format::kOpCmul); }},
        {FCP_E_I1_UNINIT, "D written over A_0, 43 (a): V's last element is never written", &a43,
         [](format::plan &p) { p.ops.at(p.ops.size() - 2).dst.off = 0; }},
        {FCP_E_I1_UNINIT, "D written over A_0, 257 (a)", &a257,
         [](format::plan &p) { p.ops.at(p.ops.size() - 2).dst.off = 0; }},
        // In form (b) V is longer than p, so the ADDB still reads only what was written.
        {FCP_OK, "D written over A_0, 89 (b)", &b89,
         [](format::plan &p) { p.ops.at(p.ops.size() - 2).dst.off = 0; }},
        {FCP_OK, "the kernel of the other direction, 43 (a)", &a43,
         [](format::plan &p) {
             set_kernel(kernel_table(p, 42), kernel_input(43, 42, 3, 42, true), true);
         }},
        {FCP_OK, "the kernel of the other direction, 89 (b)", &b89,
         [](format::plan &p) {
             set_kernel(kernel_table(p, 175), kernel_input(89, 175, 3, 175, true), true);
         }},
        {FCP_OK, "the nested block's kernel of the other direction, 167 (a)", &a167,
         [](format::plan &p) {
             set_kernel(kernel_table(p, 82), kernel_input(83, 82, 2, 82, true), true);
         }},
        {FCP_OK, "a zero-padded kernel where the periodic one is needed, 89 (b)", &b89,
         [](format::plan &p) {
             set_kernel(kernel_table(p, 175), kernel_input(89, 175, 3, 88, false), false);
         }},
        {FCP_OK, "the kernel without its 1/N2, 257 (a)", &a257,
         [](format::plan &p) {
             format::table &t = kernel_table(p, 256);
             for (std::size_t i = 0; i < t.re.size(); ++i) {
                 t.re[i] *= 256;
                 t.im[i] *= 256;
             }
         }},
        {FCP_OK, "two entries of P swapped, 43 (a)", &a43,
         [](format::plan &p) {
             std::swap(scatter_table(p).entries[1], scatter_table(p).entries[2]);
         }},
        {FCP_OK, "G from another generator than P and the kernel, 43 (a)", &a43,
         [](format::plan &p) { gather_table(p).entries = powers(other_generator(43), 43); }},
        {FCP_OK, "x[1] broadcast instead of x[0], 43 (a)", &a43,
         [](format::plan &p) { p.ops.back().aux.off = 1; }},
        {FCP_E_A1_ALIAS, "T2 in one op reading V, where it writes, 43 (a)", &a43,
         [](format::plan &p) {
             const format::slot v = p.ops.back().src; // V from 0
             drop_op(p, format::kOpCmul);
             p.ops.at(p.ops.size() - 2).src.target = v.target;
             p.ops.at(p.ops.size() - 2).src.off = v.off;
         }},
        {FCP_E_I1_UNINIT, "the ZERO of the padding dropped, 89 (b)", &b89,
         [](format::plan &p) { drop_op(p, format::kOpZero); }},
        {FCP_E_O3_BOUNDS, "V one element short, 43 (a)", &a43,
         [](format::plan &p) { --p.buffers.at(p.ops.back().src.target).len; }},
        {FCP_E_O4_INDEX_TARGET, "G with bound p + 1 over IN of p, 43 (a)", &a43,
         [](format::plan &p) { ++gather_table(p).bound; }},
        // IN_PLACE: the input is buffer 1, which the ADDB writes, so x[0] needs its copy in V.
        {FCP_E_A2_AUX_ALIAS, "IN_PLACE with x[0] broadcast from OUT, 43 (a)", &a43_ip,
         [](format::plan &p) {
             p.ops.back().aux.target = format::kOutId;
             p.ops.back().aux.off = 0;
         }},
        {FCP_E_D3_DST_TARGET, "IN_PLACE with x[0] broadcast from buffer 0, 43 (a)", &a43_ip,
         [](format::plan &p) {
             p.ops.back().aux.target = format::kInId;
             p.ops.back().aux.off = 0;
         }},
        {FCP_E_I1_UNINIT, "IN_PLACE with the copy of x[0] dropped, 43 (a)", &a43_ip,
         [](format::plan &p) { drop_op(p, format::kOpCopy); }},
    };
    EXPECT_EQ(mutants.size(), 23u);
    EXPECT_EQ(planner::primitive_root(43), 3u); // the generators written out above
    EXPECT_EQ(planner::primitive_root(89), 3u);
    EXPECT_EQ(planner::primitive_root(83), 2u);
    for (const mutant &m : mutants) {
        SCOPED_TRACE(m.name);
        format::plan p = m.from->plan;
        m.edit(p);
        ASSERT_NE(p, m.from->plan);
        const test::loaded_plan lp(format::serialize(p));
        EXPECT_EQ(lp.status(), m.rule)
            << fcp_status_name(lp.status()) << ", not " << fcp_status_name(m.rule);
        if (lp.status() == FCP_OK) {
            const double err = error_of(*m.from, lp);
            EXPECT_GT(err, bound(*m.from)) << "loads, and is within the bound";
            EXPECT_GT(err, 1e-3);
        }
    }

    struct null_control {
        const char *name;
        const base *from;
        std::function<void(format::plan &)> edit; // empty: the plan as it is
    };
    auto regenerate = [](std::uint64_t p, std::uint64_t n2) {
        return [p, n2](format::plan &plan) {
            const std::uint64_t g = other_generator(p);
            const std::vector<std::uint32_t> map = powers(g, p);
            gather_table(plan).entries = map;
            std::copy(map.begin(), map.end(), scatter_table(plan).entries.begin() + 1);
            set_kernel(kernel_table(plan, n2), kernel_input(p, n2, g, n2, false), false);
        };
    };
    // The kernel from the reference's own arithmetic: h' from ref::cis, its spectrum from the
    // double-double naive DFT, which shares no code with kernel_fft or omega.
    auto reference_kernel = [](std::uint64_t p, std::uint64_t n2) {
        return [p, n2](format::plan &plan) {
            ref::vec h{std::vector<double>(n2), std::vector<double>(n2)};
            std::uint64_t e = 1;
            for (std::uint64_t u = 0; u < n2; ++u) {
                const ref::cis_dd w = ref::cis(e, p);
                h.re[u] = w.c.hi;
                h.im[u] = -w.s.hi;
                e = e * planner::primitive_root(p) % p;
            }
            const ref::vec_dd k = ref::dft_naive(h, 1);
            format::table &t = kernel_table(plan, n2);
            for (std::uint64_t i = 0; i < n2; ++i) {
                t.re[i] = k.re[i].hi / static_cast<double>(n2);
                t.im[i] = k.im[i].hi / static_cast<double>(n2);
            }
        };
    };
    const std::vector<null_control> nulls = {
        {"43 (a)", &a43, {}},
        {"43 (a) IN_PLACE", &a43_ip, {}},
        {"89 (b), M = 175", &b89, {}},
        {"89 (b), M = 189", &b89_189, {}},
        {"257 (a)", &a257, {}},
        {"167 (a)", &a167, {}},
        {"another generator in G, P and the kernel, 43 (a)", &a43, regenerate(43, 42)},
        {"another generator in G, P and the kernel, 89 (b)", &b89, regenerate(89, 175)},
        {"the kernel from the reference, 43 (a)", &a43, reference_kernel(43, 42)},
        {"the kernel from the reference, 89 (b)", &b89, reference_kernel(89, 175)},
        {"the kernel from the reference, 257 (a)", &a257, reference_kernel(257, 256)},
        // D_t for t < L reads h' at m + t <= 2L - 2 = 174 only, so the kernel beyond is free.
        {"a kernel periodic to 2L - 2 and 0 after it, 89 (b), M = 189", &b89_189,
         [](format::plan &p) {
             set_kernel(kernel_table(p, 189), kernel_input(89, 189, 3, 175, false), false);
         }},
        {"the gather and the ZERO of form (b) in the other order, 89 (b)", &b89,
         [](format::plan &p) {
             ASSERT_EQ(p.ops.at(0).opcode, format::kOpCopy);
             ASSERT_EQ(p.ops.at(1).opcode, format::kOpZero);
             std::swap(p.ops[0], p.ops[1]);
         }},
    };
    for (const null_control &c : nulls) {
        SCOPED_TRACE(c.name);
        format::plan p = c.from->plan;
        if (c.edit) {
            c.edit(p);
            ASSERT_NE(p, c.from->plan); // the edit changed something
        }
        const test::loaded_plan lp(format::serialize(p));
        ASSERT_EQ(lp.status(), FCP_OK) << fcp_status_name(lp.status());
        EXPECT_LE(error_of(*c.from, lp), bound(*c.from));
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

// The documented limits of rader.hpp: unlowerable for what format v1 or its composition scope
// cannot hold, std::invalid_argument for a malformed request. Every length here is a non-test one.
TEST(Rader, LimitsThrow)
{
    for (std::uint64_t n :
         {11927u, 24000u, 34549u, 34548u, 2879u, 5760u, 268435459u, 134217757u, 2u,   1u,
          0u,     35u,    1023u,  43u,    89u,   42u,   168u,       176u,       270u, 175u}) {
        prereg::require_non_test(n);
    }
    const rader_options a = make_options(rader_form::a);
    const rader_options b = make_options(rader_form::b);
    const rader_options child_b = make_options(rader_form::a, 0, rader_form::b);
    const int scope = static_cast<int>(planner::v1_limit::scope);
    const int buffers = static_cast<int>(planner::v1_limit::buffers);
    const int work_elems = static_cast<int>(planner::v1_limit::work_elems);

    // The first p of each limit, from the factorisations alone (nothing is planned here): a level
    // whose q - 1 has two prime factors above 64, and, where none has, more than six levels.
    std::uint64_t first_scope = 0;
    std::uint64_t first_buffers = 0;
    for (std::uint64_t p = 3; p <= 34549; p += 2) {
        if (!planner::is_prime(p)) {
            continue;
        }
        bool two = false;
        std::size_t levels = 1;
        for (std::vector<std::uint64_t> big = big_factors(p - 1); !big.empty();
             big = big_factors(big.front() - 1)) {
            two = two || big.size() > 1;
            ++levels;
        }
        if (two && first_scope == 0) {
            first_scope = p;
        }
        if (!two && levels > 6 && first_buffers == 0) {
            first_buffers = p;
        }
    }
    EXPECT_EQ(first_scope, 11927u);
    EXPECT_EQ(first_buffers, 34549u);

    // 11926 = 2*67*89: two prime factors above 64 in one transform, with either child form.
    for (const rader_options &o : {a, child_b}) {
        EXPECT_EQ(limit_of([&] { planner::rader(11927, o); }), scope);
        EXPECT_EQ(limit_of([&] { planner::rader_tree(11927, o); }), scope);
    }
    // Form (b) has no such limit: M = 24000.
    EXPECT_NO_THROW(planner::validate_tree(planner::rader_tree(11927, b)));

    // 34548 = 12*2879, and 2879 starts a chain of six levels (rader.md section 11): seven levels
    // of form (a) need 15 SCRATCH buffers. Fusion would save the innermost level's Tb, but not
    // here: its 88 = 11*8 has a generic pass 1. The tree exists; only the plan does not fit. With
    // children of form (b) there are two levels, and the plan loads.
    EXPECT_EQ(limit_of([&] { planner::rader(34549, a); }), buffers);
    EXPECT_EQ(limit_of([&] {
                  planner::rader(34549, make_options(rader_form::a, 0, rader_form::a, true));
              }),
              buffers);
    const tree seven = planner::rader_tree(34549, a);
    require_non_test_tree(seven);
    EXPECT_NO_THROW(planner::validate_tree(seven));
    EXPECT_EQ(levels_of(seven).size(), 7u);
    EXPECT_EQ(levels_of(seven), expected_levels(34549, a));
    const tree padded = planner::rader_tree(34549, child_b);
    require_non_test_tree(padded);
    EXPECT_EQ(levels_of(padded), expected_levels(34549, child_b));
    const format::plan fits = planner::rader(34549, child_b);
    EXPECT_NO_THROW(planner::validate(padded, fits, false, false));
    EXPECT_EQ(load_error(test::loaded_plan(format::serialize(fits)), 34549, false, false), "");

    // N2 at or above 2^28, the work area's limit: 2^28 + 3 in form (a), N2 = 2^28 + 2, and
    // 2^27 + 29 in form (b), M >= 2^28 + 55. Refused before anything is computed.
    EXPECT_EQ(limit_of([&] { planner::rader(268435459, a); }), work_elems);
    EXPECT_EQ(limit_of([&] { planner::rader_tree(268435459, a); }), work_elems);
    EXPECT_EQ(limit_of([&] { planner::rader(134217757, b); }), work_elems);
    EXPECT_EQ(limit_of([&] { planner::rader_tree(134217757, b); }), work_elems);

    // Malformed requests: p = 2 (the codelet), no prime (5*7, 3*11*31), a prime above 2^32.
    auto refuses = [](std::uint64_t p, const rader_options &o) {
        EXPECT_THROW(planner::rader(p, o), std::invalid_argument);
        EXPECT_THROW(planner::rader_tree(p, o), std::invalid_argument);
    };
    for (std::uint64_t p : {std::uint64_t{0}, std::uint64_t{1}, std::uint64_t{2}, std::uint64_t{35},
                            std::uint64_t{1023}, std::uint64_t{4294967311}}) {
        refuses(p, a);
        refuses(p, b);
    }
    // M for 89 (b), in [175, 256] and 7-smooth: 168 = 8*3*7 is too small, 176 = 16*11 is not
    // smooth, 270 = 2*27*5 is above the next power of two; and form (a) takes no M.
    EXPECT_NO_THROW(planner::rader(89, make_options(rader_form::b, 175)));
    refuses(89, make_options(rader_form::b, 168));
    refuses(89, make_options(rader_form::b, 176));
    refuses(89, make_options(rader_form::b, 270));
    refuses(43, make_options(rader_form::a, 42));
    // A form out of range.
    refuses(43, make_options(static_cast<rader_form>(2)));
    refuses(43, make_options(rader_form::a, 0, static_cast<rader_form>(2)));
}

// ---- Accuracy -----------------------------------------------------------------------------------

struct accuracy_run {
    failure_list failures;
    std::size_t plans = 0;
    double worst = 0;                        // the largest error as a fraction of its bound
    std::map<std::string, double> by_family; // the same per p and forms, "4079_a_child_b" say
    std::map<std::string, std::set<unsigned>> depths; // the L of each family's plans
};

// Every algorithm (shapes_of) of p, in both placements and both directions, against the reference
// within 8*u*L, L the tree's accuracy depth (decision D3). The tree comes from the code under test,
// so its levels, K included, must first be the ones worked out here. Each plan is loaded with
// fcp_load and its header checked first.
void check_accuracy(std::uint64_t p, accuracy_run &run)
{
    const reference_set r(p);
    for (rader_options o : shapes_of(p)) {
        const std::string name = std::to_string(p) + (o.form == rader_form::a ? "_a" : "_b") +
                                 (o.child == rader_form::b ? "_child_b" : "");
        double &family = run.by_family[name];
        for (bool in_place : {false, true}) {
            for (bool inverse : {false, true}) {
                o.in_place = in_place;
                o.inverse = inverse;
                double err = 0;
                double limit = 0;
                const std::string why = what_of([&] {
                    const format::plan plan = planner::rader(p, o);
                    const tree t = planner::rader_tree(p, o);
                    if (levels_of(t) != expected_levels(p, o)) {
                        throw std::runtime_error("the tree's nesting levels are wrong");
                    }
                    const unsigned L = planner::accuracy_depth(t);
                    run.depths[name].insert(L);
                    limit = ref::error_bound(L);
                    const test::loaded_plan lp(format::serialize(plan));
                    const std::string load = load_error(lp, p, inverse, in_place);
                    if (!load.empty()) {
                        throw std::runtime_error("does not load: " + load);
                    }
                    err = max_error(lp, r, inverse);
                });
                if (!why.empty() || !(err <= limit)) {
                    run.failures.add(name_of(p, o) + ": error " + scientific(err) + " above " +
                                     scientific(limit) + " " + why);
                    continue;
                }
                ++run.plans;
                family = std::max(family, err / limit);
                run.worst = std::max(run.worst, err / limit);
            }
        }
    }
}

// The hard bound ||yhat - y||_2 / ||y||_2 <= 8*u*L (docs/plan.md section 3), against the
// double-double naive DFT on the four pre-registered inputs (docs/prereg.md section 4): every
// non-test odd prime p <= 512 in form (a) with each child form and in form (b) at the smallest M
// and the power of two, fused and not. The range stays at p <= 512 so the case is cheap under the
// sanitizers (M2 critique G1); the exit sweep covers the rest.
TEST(Rader, NonTestPrimesWithinTheBound)
{
    accuracy_run run;
    std::size_t primes = 0;
    for (std::uint64_t p : non_test_odd_primes(512)) {
        check_accuracy(p, run);
        ++primes;
    }
    EXPECT_EQ(run.failures.count(), 0u) << run.failures.text();
    EXPECT_EQ(primes, 68u); // from lengths.tsv, by a script, as the 368 algorithms of them
    EXPECT_EQ(run.plans, 4u * 368);
    RecordProperty("worst_fraction_of_bound", std::to_string(run.worst));
}

// The same for the stress primes of docs/plan.md section 3: 509, 1019, 2039 and 4079, each
// 4q + 1 or 2q + 1 over the one before (127 at the end), and 1031 with a nested 103. In form (a)
// they nest up to five levels; 4079 in form (b) has M = 8192. One aggregate: the Ms are test
// lengths, as nodes. The bound grows with every nested level (decision D3 counts a nested
// convolution twice per level), so at 4079 (a) it is far looser than in form (b).
TEST(Rader, StressPrimesWithinTheBound)
{
    accuracy_run run;
    for (std::uint64_t p : {509u, 1019u, 1031u, 2039u, 4079u}) {
        prereg::require_non_test(p);
        check_accuracy(p, run);
    }
    EXPECT_EQ(run.failures.count(), 0u) << run.failures.text();
    EXPECT_EQ(run.plans, 4u * 31); // 6, 6, 7, 6 and 6 algorithms
    // The L of each bound, from decision D3 and the factorisations, by a script. Form (b) has one L
    // at both Ms of 1031 (2100 and 4096).
    const std::map<std::string, std::set<unsigned>> want_depths = {
        {"509_a", {102}},   {"509_a_child_b", {108}},  {"509_b", {39}},
        {"1019_a", {256}},  {"1019_a_child_b", {130}}, {"1019_b", {43}},
        {"1031_a", {110}},  {"1031_a_child_b", {116}}, {"1031_b", {47}},
        {"2039_a", {569}},  {"2039_a_child_b", {143}}, {"2039_b", {47}},
        {"4079_a", {1200}}, {"4079_a_child_b", {156}}, {"4079_b", {51}}};
    EXPECT_EQ(run.depths, want_depths);
    RecordProperty("worst_fraction_of_bound", std::to_string(run.worst));
    for (const auto &[family, fraction] : run.by_family) {
        RecordProperty("worst_fraction_of_bound_" + family, scientific(fraction));
    }
}

} // namespace
