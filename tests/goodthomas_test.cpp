// The Good-Thomas lowerings (fcp/planner/goodthomas.hpp; docs/lowerings/good-thomas.md) against
// their model, tools/lowerings/lower_goodthomas.py, and against their own invariants: the IR
// validator, the index maps, the documented resources, the model's planner-bug mutants and null
// controls, and the hard error bound 8*u*L on the four pre-registered inputs.
//
// docs/prereg.md section 2 (deviation 1): the model's corpus holds test lengths, so its case,
// PlannerCorpus.GoodThomasMatchesTheModel, is one aggregate case. Every other aggregate takes
// only lengths n that are not test lengths (a factor of such an n may be one, as a node of any
// plan may). Every single-length case passes each length its trees hold through
// require_non_test. No aggregate prints anything per length: each collects its failures and
// reports them once, at the end.
#include "fcp/fcp.h"
#include "fcp/plan.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/goodthomas.hpp"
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
#include <numeric>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using namespace fcp;
using planner::gt_variant;
using planner::tree;

constexpr std::uint64_t kFactorMax = 64;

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

// ---- The modes and splits the model's self-test uses --------------------------------------------

struct mode {
    gt_variant variant;
    bool in_place;
    const char *name;
};

// Every (variant, IN_PLACE) the format accepts (lower_goodthomas.py's MODES).
constexpr mode kModes[] = {
    {gt_variant::scratch, false, "scratch"},
    {gt_variant::scratch, true, "scratch/IN_PLACE"},
    {gt_variant::direct, false, "direct"},
    {gt_variant::rotated, false, "rotated"},
    {gt_variant::rotated, true, "rotated/IN_PLACE"},
};

// Every ordered (n1, n2) with n1 * n2 = n, gcd 1 and both factors in [2, 64].
std::vector<std::pair<std::uint64_t, std::uint64_t>> coprime_splits(std::uint64_t n)
{
    std::vector<std::pair<std::uint64_t, std::uint64_t>> out;
    for (std::uint64_t n1 = 2; n1 <= kFactorMax; ++n1) {
        if (n % n1 != 0) {
            continue;
        }
        const std::uint64_t n2 = n / n1;
        if (n2 >= 2 && n2 <= kFactorMax && std::gcd(n1, n2) == 1) {
            out.emplace_back(n1, n2);
        }
    }
    return out;
}

// The n in [2, max_n] with a coprime split that are not test lengths.
std::vector<std::uint64_t> non_test_split_lengths(std::uint64_t max_n)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t n = 2; n <= max_n; ++n) {
        if (!coprime_splits(n).empty() && !prereg::is_test_length(n)) {
            out.push_back(n);
        }
    }
    return out;
}

struct ct_shape {
    std::uint64_t n1;
    std::uint64_t p;
    std::uint64_t q;
    std::uint64_t n() const
    {
        return n1 * p * q;
    }
};

// Every lower_gt_ct shape (n1, p, q in [2, 64], p*q > 64, gcd(n1, p*q) = 1) with a length
// n <= max_n that is not a test length, by n.
std::map<std::uint64_t, std::vector<ct_shape>> non_test_ct_shapes(std::uint64_t max_n)
{
    std::map<std::uint64_t, std::vector<ct_shape>> out;
    for (std::uint64_t n1 = 2; n1 <= kFactorMax; ++n1) {
        for (std::uint64_t p = 2; p <= kFactorMax; ++p) {
            for (std::uint64_t q = 2; q <= kFactorMax; ++q) {
                const ct_shape s{n1, p, q};
                if (p * q <= kFactorMax || std::gcd(n1, p * q) != 1 || s.n() > max_n ||
                    prereg::is_test_length(s.n())) {
                    continue;
                }
                out[s.n()].push_back(s);
            }
        }
    }
    return out;
}

std::string split_name(std::uint64_t n1, std::uint64_t n2, const char *what, bool inverse)
{
    return std::to_string(n1) + "x" + std::to_string(n2) + " " + what +
           (inverse ? " inverse" : " forward");
}

std::string ct_name(const ct_shape &s, bool inverse, bool in_place)
{
    return std::to_string(s.n1) + "x(" + std::to_string(s.p) + "x" + std::to_string(s.q) + ")" +
           (inverse ? " inverse" : " forward") + (in_place ? " IN_PLACE" : "");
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

// One line of index.tsv (tools/corpus/goodthomas.py documents the columns).
struct corpus_case {
    std::string name;
    std::string group;
    std::string form; // gt or gtct
    std::uint64_t n = 0;
    std::uint64_t n1 = 0;
    std::uint64_t n2 = 0;
    std::uint64_t p = 0;
    std::uint64_t q = 0;
    gt_variant variant = gt_variant::scratch;
    bool inverse = false;
    bool in_place = false;
};

std::string corpus_dir()
{
    return FCP_CORPUS_GOODTHOMAS_DIR;
}

std::vector<corpus_case> read_index()
{
    std::ifstream f(corpus_dir() + "/index.tsv");
    if (!f) {
        throw std::runtime_error("no Good-Thomas corpus in " + corpus_dir() +
                                 " (ctest runs tools/planner_corpus.py --family goodthomas first)");
    }
    std::vector<corpus_case> out;
    std::string line;
    while (std::getline(f, line)) {
        std::istringstream in(line);
        corpus_case c;
        std::string variant;
        int inverse = -1;
        int in_place = -1;
        if (!(in >> c.name >> c.group >> c.form >> c.n >> c.n1 >> c.n2 >> c.p >> c.q >> variant >>
              inverse >> in_place) ||
            (c.form != "gt" && c.form != "gtct") || inverse < 0 || inverse > 1 || in_place < 0 ||
            in_place > 1) {
            throw std::runtime_error("bad Good-Thomas index line: " + line);
        }
        if (variant == "scratch") {
            c.variant = gt_variant::scratch;
        } else if (variant == "direct") {
            c.variant = gt_variant::direct;
        } else if (variant == "rotated") {
            c.variant = gt_variant::rotated;
        } else {
            throw std::runtime_error("bad Good-Thomas variant: " + line);
        }
        c.inverse = inverse != 0;
        c.in_place = in_place != 0;
        out.push_back(std::move(c));
    }
    return out;
}

format::plan lower(const corpus_case &c)
{
    return c.form == "gt" ? planner::good_thomas(c.n1, c.n2, c.variant, c.inverse, c.in_place)
                          : planner::good_thomas_ct(c.n1, c.p, c.q, c.inverse, c.in_place);
}

tree tree_of(const corpus_case &c)
{
    return c.form == "gt" ? planner::good_thomas_tree(c.n1, c.n2, c.variant)
                          : planner::good_thomas_ct_tree(c.n1, c.p, c.q);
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

// "" when the C++ bytes are the model's: every byte outside COMPLEX table data equal, and every
// COMPLEX value within 4e-15 of the model's, as tests/planner_test.cpp holds the Stockham
// twiddles. The two compute the roots differently: the model takes cmath.exp of the rounded
// angle 2*pi*m/n, the planner reduces the angle to an octant first (omega, planner.hpp).
std::string byte_difference(const format::plan &mine, const std::vector<std::uint8_t> &got,
                            const std::vector<std::uint8_t> &want, std::size_t &complex_values)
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
    for (std::size_t t = 0; t < mine.tables.size(); ++t) {
        const format::table &a = mine.tables[t];
        const format::table &b = theirs.tables[t];
        if (a.re.size() != b.re.size() || a.im.size() != b.im.size()) {
            return "table " + std::to_string(t) + " length differs";
        }
        for (std::size_t i = 0; i < a.re.size(); ++i) {
            if (!(std::abs(a.re[i] - b.re[i]) <= 4e-15) ||
                !(std::abs(a.im[i] - b.im[i]) <= 4e-15)) {
                return "table " + std::to_string(t) + " entry " + std::to_string(i) +
                       " is more than 4e-15 from the model's";
            }
        }
        complex_values += a.re.size();
    }
    return "";
}

// The model's bytes for every corpus case, the serialise/parse round trip on both blobs, fcp_load
// on both, and the IR validator against the case's tree. One aggregate case: the corpus holds
// test lengths.
TEST(PlannerCorpus, GoodThomasMatchesTheModel)
{
    const std::vector<corpus_case> cases = read_index();

    // The corpus is what tools/corpus/goodthomas.py documents (GROUP_COUNTS), so an empty or short
    // one fails here: the numeric sample (110 n, every coprime split of each in the five modes
    // and both directions, 2860 cases) and six lower_gt_ct shapes, each with and without IN_PLACE
    // in both directions (24 cases).
    std::map<std::string, std::size_t> groups;
    std::map<std::uint64_t, std::size_t> per_n;
    std::map<std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>, std::size_t> shapes;
    for (const corpus_case &c : cases) {
        ++groups[c.group];
        if (c.group == "sample" && c.form == "gt") {
            ++per_n[c.n];
        }
        if (c.group == "ct" && c.form == "gtct") {
            ++shapes[{c.n1, c.p, c.q}];
        }
    }
    EXPECT_EQ(groups.size(), 2u);
    EXPECT_EQ(groups["sample"], 2860u);
    EXPECT_EQ(groups["ct"], 24u);
    EXPECT_EQ(per_n.size(), 110u);
    std::size_t incomplete = 0;
    for (const auto &[n, count] : per_n) {
        if (count != 10 * coprime_splits(n).size()) {
            ++incomplete; // every split, five modes, two directions
        }
    }
    EXPECT_EQ(incomplete, 0u);
    // Each lower_gt_ct path: q fixed (TW_IN) or generic (the twiddle CMUL), and p fixed or generic
    // (the first pass's roots table, made before the twiddles), p = q generic included (two roots
    // tables of one radix).
    std::size_t generic_q = 0;
    std::size_t generic_p = 0;
    std::size_t generic_pq = 0;
    std::size_t short_shapes = 0;
    for (const auto &[shape, count] : shapes) {
        const auto &[n1, p, q] = shape;
        generic_q += fixed_radix(q) ? 0 : 1;
        generic_p += fixed_radix(p) ? 0 : 1;
        generic_pq += !fixed_radix(p) && p == q ? 1 : 0;
        short_shapes += count != 4 ? 1 : 0; // IN_PLACE or not, two directions
    }
    EXPECT_EQ(shapes.size(), 6u);
    EXPECT_EQ(short_shapes, 0u);
    EXPECT_EQ(generic_q, 3u);  // 5x72, 7x100 and 3x121 with the twiddle CMUL, the rest TW_IN
    EXPECT_EQ(generic_p, 2u);  // 4x77 and 3x121
    EXPECT_EQ(generic_pq, 1u); // 3x121

    failure_list failures;
    std::size_t complex_values = 0;
    for (const corpus_case &c : cases) {
        format::plan mine;
        try {
            mine = lower(c);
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
        const std::string bytes = byte_difference(mine, got, want, complex_values);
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
                load_error(test::loaded_plan(*blob), c.n, c.inverse, c.in_place);
            if (!load.empty()) {
                failures.add(c.name + ": " + whose + " does not load: " + load);
            }
        }
        const std::string v =
            what_of([&] { planner::validate(tree_of(c), mine, c.inverse, c.in_place); });
        if (!v.empty()) {
            failures.add(c.name + ": " + v);
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    EXPECT_GT(complex_values, 0u);
}

// ---- The IR validator ---------------------------------------------------------------------------

// validate(tree, plan) (decision D15's exemption included) on every plan of every coprime split of
// every non-test n <= 1024 (the model's exhaustive range) in the five modes and both directions,
// and every lower_gt_ct shape of a non-test n <= 1024 with and without IN_PLACE in both
// directions. Each plan also loads with fcp_load and the requested header.
TEST(GoodThomas, EveryPlanValidates)
{
    failure_list failures;
    std::size_t flat = 0;
    std::size_t composed = 0;
    std::set<std::tuple<int, bool, bool>> flat_seen;            // variant, in_place, inverse
    std::set<std::tuple<bool, bool, bool, bool>> composed_seen; // generic p, generic q, ...
    for (std::uint64_t n : non_test_split_lengths(1024)) {
        for (const auto &[n1, n2] : coprime_splits(n)) {
            for (const mode &m : kModes) {
                for (bool inverse : {false, true}) {
                    const std::string name = split_name(n1, n2, m.name, inverse);
                    const std::string why = what_of([&] {
                        const format::plan p =
                            planner::good_thomas(n1, n2, m.variant, inverse, m.in_place);
                        planner::validate(planner::good_thomas_tree(n1, n2, m.variant), p, inverse,
                                          m.in_place);
                        const std::string load = load_error(test::loaded_plan(format::serialize(p)),
                                                            n, inverse, m.in_place);
                        if (!load.empty()) {
                            throw std::runtime_error("does not load: " + load);
                        }
                    });
                    if (!why.empty()) {
                        failures.add(name + ": " + why);
                        continue;
                    }
                    ++flat;
                    flat_seen.emplace(static_cast<int>(m.variant), m.in_place, inverse);
                }
            }
        }
    }
    for (const auto &[n, shapes] : non_test_ct_shapes(1024)) {
        for (const ct_shape &s : shapes) {
            for (bool in_place : {false, true}) {
                for (bool inverse : {false, true}) {
                    const std::string why = what_of([&] {
                        const format::plan p =
                            planner::good_thomas_ct(s.n1, s.p, s.q, inverse, in_place);
                        planner::validate(planner::good_thomas_ct_tree(s.n1, s.p, s.q), p, inverse,
                                          in_place);
                        const std::string load = load_error(test::loaded_plan(format::serialize(p)),
                                                            n, inverse, in_place);
                        if (!load.empty()) {
                            throw std::runtime_error("does not load: " + load);
                        }
                    });
                    if (!why.empty()) {
                        failures.add(ct_name(s, inverse, in_place) + ": " + why);
                        continue;
                    }
                    ++composed;
                    composed_seen.emplace(!fixed_radix(s.p), !fixed_radix(s.q), in_place, inverse);
                }
            }
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    // 1220 splits of the 463 non-test n <= 1024 with one (from lengths.tsv), times 10; 1578
    // lower_gt_ct shapes of non-test n <= 1024, times 4.
    EXPECT_EQ(flat, 12200u);
    EXPECT_EQ(composed, 6312u);
    EXPECT_EQ(flat_seen.size(), 10u);     // every mode in both directions
    EXPECT_EQ(composed_seen.size(), 16u); // p and q fixed or generic, both placements, directions
}

// ---- The index maps -----------------------------------------------------------------------------

// R and C are bijections of Z_n (docs/plan.md section 3, property tests), checked against
// formulas written here: R[n2 a + b] = (n2 a + n1 b) mod n, and C[n2 a + b] is the k with
// k = a mod n1 and k = b mod n2. For n <= 256 also the identities that make the plans DFTs
// (good-thomas.md sections 1 and 6.2): with j = R[n2 j1 + j2] and k = C[n2 k1 + k2],
// j k = n2 j1 k1 + n1 j2 k2 (mod n); with j = C[n2 j1 + j2] instead, j k = e1 j1 k1 + e2 j2 k2,
// e1 and e2 the idempotents (found here by search, not by an inverse). One aggregate over every
// coprime (n1, n2) with n1 <= 64, n2 >= 2 and a non-test n <= 4096, so n2 reaches the sizes
// lower_gt_ct uses.
TEST(GoodThomas, IndexMapsAreBijections)
{
    failure_list failures;
    std::size_t maps = 0;
    std::size_t identities = 0;
    for (std::uint64_t n1 = 2; n1 <= kFactorMax; ++n1) {
        for (std::uint64_t n2 = 2; n1 * n2 <= 4096; ++n2) {
            const std::uint64_t n = n1 * n2;
            if (std::gcd(n1, n2) != 1 || prereg::is_test_length(n)) {
                continue;
            }
            const std::string name = std::to_string(n1) + "x" + std::to_string(n2);
            std::vector<std::uint32_t> r;
            std::vector<std::uint32_t> c;
            const std::string why = what_of([&] {
                r = planner::ruritanian_map(n1, n2);
                c = planner::crt_map(n1, n2);
            });
            if (!why.empty() || r.size() != n || c.size() != n) {
                failures.add(name + ": " + (why.empty() ? std::string("wrong length") : why));
                continue;
            }
            std::vector<bool> r_seen(n, false);
            std::vector<bool> c_seen(n, false);
            bool ok = true;
            for (std::uint64_t a = 0; a < n1 && ok; ++a) {
                for (std::uint64_t b = 0; b < n2 && ok; ++b) {
                    const std::uint64_t at = n2 * a + b;
                    const std::uint64_t rv = r[at];
                    const std::uint64_t cv = c[at];
                    ok = rv < n && cv < n && !r_seen[rv] && !c_seen[cv] &&
                         rv == (n2 * a + n1 * b) % n && cv % n1 == a && cv % n2 == b;
                    if (ok) {
                        r_seen[rv] = true;
                        c_seen[cv] = true;
                    }
                }
            }
            if (!ok) {
                failures.add(name + ": not the documented bijections");
                continue;
            }
            ++maps;
            if (n > 256) {
                continue;
            }
            std::uint64_t e1 = 0;
            std::uint64_t e2 = 0;
            for (std::uint64_t t = 0; t < n1; ++t) {
                e1 = (n2 * t) % n1 == 1 ? n2 * t : e1;
            }
            for (std::uint64_t t = 0; t < n2; ++t) {
                e2 = (n1 * t) % n2 == 1 ? n1 * t : e2;
            }
            for (std::uint64_t j1 = 0; j1 < n1 && ok; ++j1) {
                for (std::uint64_t j2 = 0; j2 < n2 && ok; ++j2) {
                    for (std::uint64_t k1 = 0; k1 < n1 && ok; ++k1) {
                        for (std::uint64_t k2 = 0; k2 < n2 && ok; ++k2) {
                            const std::uint64_t k = c[n2 * k1 + k2];
                            ok = (r[n2 * j1 + j2] * k) % n == (n2 * j1 * k1 + n1 * j2 * k2) % n &&
                                 (c[n2 * j1 + j2] * k) % n == (e1 * j1 * k1 + e2 * j2 * k2) % n;
                        }
                    }
                }
            }
            if (!ok) {
                failures.add(name + ": the maps do not diagonalise the DFT");
                continue;
            }
            ++identities;
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    // The coprime pairs with a non-test n <= 4096 (from lengths.tsv), and those with n <= 256.
    EXPECT_EQ(maps, 8860u);
    EXPECT_EQ(identities, 395u);
}

// ---- Resources ----------------------------------------------------------------------------------

// The documented shape of each plan (good-thomas.md sections 4 to 8), recomputed from the plan:
// ops, buffers, work_elems, tables (R and C equal to the maps, C PERM, one roots table per
// GENERIC factor, the twiddles for lower_gt_ct) and W(P) from the core, n (c(n1) + c(n2)) with
// c(r) = 1 for a codelet and r for a GENERIC (or rotated) op; for lower_gt_ct,
// n (c(n1) + c(p) + c(q) + [q generic]). One aggregate over non-test n <= 1024.
TEST(GoodThomas, ResourcesMatchTheClosedForms)
{
    failure_list failures;
    std::size_t plans = 0;
    auto cost = [](std::uint64_t r, std::uint64_t rotation) {
        return fixed_radix(r) && rotation % r == 1 ? 1 : r;
    };
    for (std::uint64_t n : non_test_split_lengths(1024)) {
        for (const auto &[n1, n2] : coprime_splits(n)) {
            const std::vector<std::uint32_t> r = planner::ruritanian_map(n1, n2);
            const std::vector<std::uint32_t> c = planner::crt_map(n1, n2);
            for (const mode &m : kModes) {
                const bool rotated = m.variant == gt_variant::rotated;
                const std::uint64_t u1 = rotated ? planner::mod_inverse(n2, n1) : 1;
                const std::uint64_t u2 = rotated ? planner::mod_inverse(n1, n2) : 1;
                const std::uint64_t c1 = cost(n1, u1);
                const std::uint64_t c2 = cost(n2, u2);
                const std::size_t roots = (c1 != 1 ? 1u : 0u) + (c2 != 1 ? 1u : 0u);
                const bool scratch = m.variant == gt_variant::scratch;
                const format::plan p = planner::good_thomas(n1, n2, m.variant, false, m.in_place);
                const test::loaded_plan lp(format::serialize(p));
                std::string bad;
                if (p.ops.size() != 2 || p.buffers.size() != (scratch ? 3u : 2u) ||
                    p.work_elems != (scratch ? n : 0u)) {
                    bad = "ops, buffers or work_elems";
                } else if (p.tables.size() != (rotated ? 1u : 2u) + roots) {
                    bad = "table count";
                } else if (rotated
                               ? p.tables[0].entries != c || p.tables[0].flags != format::kTabPerm
                               : p.tables[0].entries != r || p.tables[0].flags != 0 ||
                                     p.tables[0].bound != n || p.tables[1].entries != c ||
                                     p.tables[1].flags != format::kTabPerm) {
                    bad = "index tables";
                } else if (lp.status() != FCP_OK || fcp_plan_work(lp.get()) != n * (c1 + c2)) {
                    bad = "W(P)";
                }
                if (!bad.empty()) {
                    failures.add(split_name(n1, n2, m.name, false) + ": " + bad);
                }
                ++plans;
            }
        }
    }
    for (const auto &[n, shapes] : non_test_ct_shapes(1024)) {
        for (const ct_shape &s : shapes) {
            const std::uint64_t n2 = s.p * s.q;
            const bool fused = fixed_radix(s.q);
            const std::size_t roots =
                (fixed_radix(s.n1) ? 0u : 1u) + (fixed_radix(s.p) ? 0u : 1u) + (fused ? 0u : 1u);
            const format::plan p = planner::good_thomas_ct(s.n1, s.p, s.q, false, false);
            const test::loaded_plan lp(format::serialize(p));
            std::string bad;
            if (p.ops.size() != (fused ? 3u : 4u) || p.buffers.size() != 3u || p.work_elems != n) {
                bad = "ops, buffers or work_elems";
            } else if (p.tables.size() != 3 + roots ||
                       p.tables[0].entries != planner::ruritanian_map(s.n1, n2) ||
                       p.tables[1].entries != planner::crt_map(s.n1, n2) ||
                       p.tables[1].flags != format::kTabPerm) {
                bad = "tables";
            } else if (lp.status() != FCP_OK ||
                       fcp_plan_work(lp.get()) !=
                           n * (cost(s.n1, 1) + cost(s.p, 1) + cost(s.q, 1) + (fused ? 0 : 1))) {
                bad = "W(P)";
            }
            if (!bad.empty()) {
                failures.add(ct_name(s, false, false) + ": " + bad);
            }
            ++plans;
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    EXPECT_EQ(plans, 1220u * 5 + 1578u);
}

// ---- The model's planner-bug mutants and null controls ------------------------------------------

// lower_goodthomas.py's _test_negative and _test_null (good-thomas.md section 10), at non-test
// lengths whose factors are non-test lengths too: the mutants at 35 = 5 x 7 (the model uses
// 15 = 3 x 5, a test length), the identity R at 44 = 4 x 11 (the model: 4 x 9) and the unrotated
// roots at 77 = 7 x 11 (the model: 9 x 7), each with a generic factor where the model's has one.
//
// Each of the 11 mutants is a planner bug: fcp_load must refuse it, with the rule the model's
// verifier names. Should one load, it must at least compute a result outside the bound. The 3
// null controls are wrong but memory-safe plans the verifier cannot tell from right ones (values
// and permutations are opaque to it): each must load, and its result must be outside the bound,
// or the accuracy check has no teeth. The unmutated plans they come from load and are within the
// bound, so the bound itself is not what rejects them.
TEST(GoodThomas, MutantsRejectedOrWrong)
{
    const tree sc_tree = planner::good_thomas_tree(5, 7, gt_variant::scratch);
    const tree di_tree = planner::good_thomas_tree(5, 7, gt_variant::direct);
    const tree id_tree = planner::good_thomas_tree(4, 11, gt_variant::scratch);
    const tree ro_tree = planner::good_thomas_tree(7, 11, gt_variant::rotated);
    for (const tree *t : {&sc_tree, &di_tree, &id_tree, &ro_tree}) {
        require_non_test_tree(*t);
    }
    const format::plan sc = planner::good_thomas(5, 7, gt_variant::scratch, false, false);
    const format::plan di = planner::good_thomas(5, 7, gt_variant::direct, false, false);
    const format::plan id = planner::good_thomas(4, 11, gt_variant::scratch, false, false);
    const format::plan ro = planner::good_thomas(7, 11, gt_variant::rotated, false, false);
    const reference_set ref35(35);
    const reference_set ref44(44);
    const reference_set ref77(77);
    auto bound = [](const tree &t) { return ref::error_bound(planner::accuracy_depth(t)); };

    // The controls: the plans the mutants come from.
    struct control {
        const char *name;
        const format::plan *plan;
        const tree *t;
        const reference_set *ref;
    };
    for (const control &c : {control{"scratch 5x7", &sc, &sc_tree, &ref35},
                             control{"direct 5x7", &di, &di_tree, &ref35},
                             control{"scratch 4x11", &id, &id_tree, &ref44},
                             control{"rotated 7x11", &ro, &ro_tree, &ref77}}) {
        SCOPED_TRACE(c.name);
        const test::loaded_plan lp(format::serialize(*c.plan));
        ASSERT_EQ(lp.status(), FCP_OK) << fcp_status_name(lp.status());
        EXPECT_LE(max_error(lp, *c.ref, false), bound(*c.t));
    }
    // lower_gt refuses direct with IN_PLACE; mutants 10 and 11 build it from direct.
    EXPECT_THROW(planner::good_thomas(5, 7, gt_variant::direct, false, true),
                 std::invalid_argument);

    struct mutant {
        fcp_status rule;
        const char *name;
        const format::plan *base;
        std::function<void(format::plan &)> edit;
    };
    const std::vector<mutant> mutants = {
        {FCP_E_D2_SCATTER, "scatter table C not flagged PERM", &sc,
         [](format::plan &p) { p.tables[1].flags = 0; }},
        {FCP_E_D1_DENSE, "op 1 DST strides [6] for [7]: not a dense tiling", &sc,
         [](format::plan &p) { p.ops[1].dst.strides[0] = 6; }},
        {FCP_E_D2_SCATTER, "op 1 DST covers 28 of the 35 entries of C (counts 4)", &sc,
         [](format::plan &p) { p.ops[1].counts[0] = 4; }},
        {FCP_E_D3_DST_TARGET, "op 1 scatters into IN", &sc,
         [](format::plan &p) { p.ops[1].dst.target = format::kInId; }},
        {FCP_E_O3_BOUNDS, "SCRATCH one element short", &sc,
         [](format::plan &p) {
             p.buffers[2].len = p.n - 1;
             p.work_elems = p.n - 1;
         }},
        {FCP_E_O4_INDEX_TARGET, "gather table R with bound n + 1 over IN of n", &sc,
         [](format::plan &p) { p.tables[0].bound = p.n + 1; }},
        {FCP_E_I1_UNINIT, "op 0 dropped: op 1 reads a SCRATCH never written", &sc,
         [](format::plan &p) { p.ops.erase(p.ops.begin()); }},
        {FCP_E_F1_OUT, "op 1 dropped: OUT never written", &sc,
         [](format::plan &p) { p.ops.pop_back(); }},
        {FCP_E_A1_ALIAS, "direct, op 1 reads through C and writes through another PERM", &di,
         [](format::plan &p) {
             format::table c2 = p.tables[1];
             std::reverse(c2.entries.begin(), c2.entries.end());
             p.tables.push_back(c2);
             p.ops[1].dst.index = static_cast<std::uint8_t>(p.tables.size() - 1);
         }},
        // direct under IN_PLACE, as lower_gt would write it without its refusal: op 0 reads
        // buffer 1 through R and writes it through C.
        {FCP_E_A1_ALIAS, "direct with IN_PLACE", &di,
         [](format::plan &p) {
             p.flags |= format::kFlagInPlace;
             p.ops[0].src.target = format::kOutId;
         }},
        // The same, naming the input as buffer 0, which IN_PLACE forbids (D3).
        {FCP_E_D3_DST_TARGET, "direct with IN_PLACE, op 0 reading buffer 0", &di,
         [](format::plan &p) { p.flags |= format::kFlagInPlace; }},
    };
    ASSERT_EQ(mutants.size(), 11u);
    for (const mutant &m : mutants) {
        SCOPED_TRACE(m.name);
        format::plan p = *m.base;
        m.edit(p);
        const test::loaded_plan lp(format::serialize(p));
        if (lp.status() == FCP_OK) {
            const bool in_place = (p.flags & format::kFlagInPlace) != 0;
            EXPECT_GT(max_error(lp, ref35, false), bound(sc_tree))
                << "loads, in place " << in_place << ", and is within the bound";
        }
        EXPECT_EQ(lp.status(), m.rule)
            << fcp_status_name(lp.status()) << ", not " << fcp_status_name(m.rule);
    }

    struct null_control {
        const char *name;
        const format::plan *base;
        const tree *t;
        const reference_set *ref;
        std::function<void(format::plan &)> edit;
    };
    const std::vector<null_control> nulls = {
        {"C with two entries swapped", &sc, &sc_tree, &ref35,
         [](format::plan &p) { std::swap(p.tables[1].entries[0], p.tables[1].entries[1]); }},
        {"R replaced by the identity (plain row-column, no Good-Thomas)", &id, &id_tree, &ref44,
         [](format::plan &p) {
             std::iota(p.tables[0].entries.begin(), p.tables[0].entries.end(), 0u);
         }},
        {"rotated with unrotated roots", &ro, &ro_tree, &ref77,
         [](format::plan &p) {
             for (format::table &t : p.tables) {
                 if (t.kind != format::kTabComplex) {
                     continue;
                 }
                 const std::uint64_t r = t.re.size();
                 for (std::uint64_t m = 0; m < r; ++m) {
                     const std::complex<double> w = planner::omega(r, m, false);
                     t.re[m] = w.real();
                     t.im[m] = w.imag();
                 }
             }
         }},
    };
    for (const null_control &c : nulls) {
        SCOPED_TRACE(c.name);
        format::plan p = *c.base;
        c.edit(p);
        ASSERT_NE(p, *c.base); // the edit changed something
        const test::loaded_plan lp(format::serialize(p));
        ASSERT_EQ(lp.status(), FCP_OK) << fcp_status_name(lp.status());
        EXPECT_GT(max_error(lp, *c.ref, false), bound(*c.t));
    }
}

// ---- Refusals -----------------------------------------------------------------------------------

TEST(GoodThomas, RefusesWhatItCannotLower)
{
    // Every length below, each factor included: n1, n2 (or p and q), their product, and n.
    for (std::uint64_t n :
         {24u, 4u, 6u, 35u, 1u, 5u, 7u, 130u, 65u, 2u, 192u, 3u, 16u, 64u, 200u, 25u, 100u, 390u}) {
        prereg::require_non_test(n);
    }
    // Factors sharing a factor (gcd(4, 6) = 2), below 2 or above 64.
    EXPECT_THROW(planner::good_thomas(4, 6, gt_variant::scratch, false, false),
                 std::invalid_argument);
    EXPECT_THROW(planner::good_thomas(1, 35, gt_variant::scratch, false, false),
                 std::invalid_argument);
    EXPECT_THROW(planner::good_thomas(65, 2, gt_variant::rotated, false, false),
                 std::invalid_argument);
    EXPECT_THROW(planner::good_thomas(2, 65, gt_variant::direct, true, false),
                 std::invalid_argument);
    EXPECT_THROW(planner::good_thomas_tree(4, 6, gt_variant::scratch), std::invalid_argument);
    EXPECT_THROW(planner::good_thomas_tree(65, 2, gt_variant::scratch), std::invalid_argument);
    EXPECT_THROW(planner::ruritanian_map(4, 6), std::invalid_argument);
    EXPECT_THROW(planner::crt_map(4, 6), std::invalid_argument);
    EXPECT_THROW(planner::crt_map(1, 5), std::invalid_argument);
    // direct has no IN_PLACE form (good-thomas.md section 6.1); its tree has no placement.
    EXPECT_THROW(planner::good_thomas(5, 7, gt_variant::direct, false, true),
                 std::invalid_argument);
    EXPECT_NO_THROW(require_non_test_tree(planner::good_thomas_tree(5, 7, gt_variant::direct)));
    // A variant out of range.
    EXPECT_THROW(planner::good_thomas(5, 7, static_cast<gt_variant>(3), false, false),
                 std::invalid_argument);
    EXPECT_THROW(planner::good_thomas_tree(5, 7, static_cast<gt_variant>(3)),
                 std::invalid_argument);
    // lower_gt_ct: p * q = 64 is lower_gt's; gcd(2, 100) = 2; p = 65; n1 = 1.
    EXPECT_THROW(planner::good_thomas_ct(3, 4, 16, false, false), std::invalid_argument);
    EXPECT_THROW(planner::good_thomas_ct(2, 4, 25, false, false), std::invalid_argument);
    EXPECT_THROW(planner::good_thomas_ct(3, 65, 2, false, true), std::invalid_argument);
    EXPECT_THROW(planner::good_thomas_ct(1, 4, 25, true, false), std::invalid_argument);
    EXPECT_THROW(planner::good_thomas_ct_tree(3, 4, 16), std::invalid_argument);
    EXPECT_THROW(planner::good_thomas_ct_tree(2, 4, 25), std::invalid_argument);
}

// ---- Accuracy -----------------------------------------------------------------------------------

// The hard bound ||yhat - y||_2 / ||y||_2 <= 8*u*L (docs/plan.md section 3) with L from the tree
// (decision D3: ceil(log2 n) for every Good-Thomas tree here), against the double-double naive
// DFT on the four pre-registered inputs (docs/prereg.md section 4). One aggregate over every
// coprime split of every non-test n <= 512 in the five modes and both directions, and every
// lower_gt_ct shape of a non-test n <= 512 with and without IN_PLACE in both directions. Each
// plan is loaded with fcp_load and its header checked against the request first. The range stays
// at n <= 512 so the case is cheap under the sanitizers (M2 critique G1); the exit sweep covers
// the rest.
TEST(GoodThomas, NonTestSplitsWithinTheBound)
{
    failure_list failures;
    std::size_t flat = 0;
    std::size_t composed = 0;
    double worst = 0;
    auto check = [&](const std::string &name, std::uint64_t n, const tree &t, const format::plan &p,
                     bool inverse, bool in_place, const reference_set &r) {
        unsigned depth = 0;
        const std::string why = what_of([&] { depth = planner::accuracy_depth(t); });
        unsigned ceil_log2 = 0;
        while ((std::uint64_t{1} << ceil_log2) < n) {
            ++ceil_log2;
        }
        if (!why.empty() || depth != ceil_log2) {
            failures.add(name + ": depth " + std::to_string(depth) + " " + why);
            return false;
        }
        const double b = ref::error_bound(depth);
        const test::loaded_plan lp(format::serialize(p));
        const std::string load = load_error(lp, n, inverse, in_place);
        if (!load.empty()) {
            failures.add(name + ": does not load: " + load);
            return false;
        }
        double err = 0;
        const std::string run = what_of([&] { err = max_error(lp, r, inverse); });
        if (!run.empty() || !(err <= b)) {
            failures.add(name + ": error " + std::to_string(err) + " above " + std::to_string(b) +
                         " " + run);
            return false;
        }
        worst = std::max(worst, err / b);
        return true;
    };
    const std::map<std::uint64_t, std::vector<ct_shape>> ct = non_test_ct_shapes(512);
    for (std::uint64_t n : non_test_split_lengths(512)) {
        const reference_set r(n);
        for (const auto &[n1, n2] : coprime_splits(n)) {
            for (const mode &m : kModes) {
                for (bool inverse : {false, true}) {
                    const std::string name = split_name(n1, n2, m.name, inverse);
                    format::plan p;
                    tree t;
                    const std::string why = what_of([&] {
                        p = planner::good_thomas(n1, n2, m.variant, inverse, m.in_place);
                        t = planner::good_thomas_tree(n1, n2, m.variant);
                    });
                    if (!why.empty()) {
                        failures.add(name + ": " + why);
                    } else if (check(name, n, t, p, inverse, m.in_place, r)) {
                        ++flat;
                    }
                }
            }
        }
    }
    for (const auto &[n, shapes] : ct) {
        const reference_set r(n);
        for (const ct_shape &s : shapes) {
            for (bool in_place : {false, true}) {
                for (bool inverse : {false, true}) {
                    const std::string name = ct_name(s, inverse, in_place);
                    format::plan p;
                    tree t;
                    const std::string why = what_of([&] {
                        p = planner::good_thomas_ct(s.n1, s.p, s.q, inverse, in_place);
                        t = planner::good_thomas_ct_tree(s.n1, s.p, s.q);
                    });
                    if (!why.empty()) {
                        failures.add(name + ": " + why);
                    } else if (check(name, n, t, p, inverse, in_place, r)) {
                        ++composed;
                    }
                }
            }
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    // 700 splits of the 256 non-test n <= 512 with one (from lengths.tsv), times 10; 414
    // lower_gt_ct shapes of non-test n <= 512, times 4.
    EXPECT_EQ(flat, 7000u);
    EXPECT_EQ(composed, 1656u);
    RecordProperty("worst_fraction_of_bound", std::to_string(worst));
}

} // namespace
