// The lowering of whole trees (fcp/planner/compose.hpp; docs/lowerings/composition.md): the entry
// points' bytes for the trees they name, lowerable() and the size model against the plans, and the
// hard error bound 8*u*L on the four pre-registered inputs.
//
// docs/prereg.md section 2 (deviation 1): a test length may be a node inside another length's
// plan, as here it often is, but the root of a tree is a test length only in the cases named
// EveryNTo4096..., which plan, lower and load for every N and are one aggregate each. Every other
// aggregate takes only N that are not test lengths, and every hard-coded root goes through
// require_non_test (from_text trees in T()). No aggregate prints anything per length: each collects
// its failures and reports them once, at the end.
#include "compose_size.hpp"
#include "passes.hpp"

#include "fcp/fcp.h"
#include "fcp/plan.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/bluestein.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/direct.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/goodthomas.hpp"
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
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <numeric>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::planner;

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
        return std::string("threw: ") + e.what();
    }
    return "";
}

// A hard-coded tree, with every K recorded. Its root is not a test length.
tree T(const std::string &text)
{
    const tree t = from_text(text);
    prereg::require_non_test(t.n);
    return with_kernel_depths(t);
}

std::string name_of(const tree &t, bool inverse, bool in_place)
{
    return to_text(t) + (inverse ? " inverse" : " forward") + (in_place ? " IN_PLACE" : "");
}

// ---- Trees --------------------------------------------------------------------------------------

bool fixed_radix(std::uint64_t r)
{
    return r == 2 || r == 3 || r == 4 || r == 5 || r == 7 || r == 8 || r == 16;
}

tree leaf_of(std::uint64_t n)
{
    return fixed_radix(n) ? codelet_node(n) : direct_node(n);
}

std::vector<std::uint64_t> smooth_m(std::uint64_t lo)
{
    return smooth7_in(lo, next_pow2(lo));
}

// The prime powers n is a product of, ascending by prime.
std::vector<std::uint64_t> prime_powers(std::uint64_t n)
{
    std::vector<std::uint64_t> out;
    std::uint64_t last = 0;
    for (const std::uint64_t p : factor(n)) {
        if (p == last) {
            out.back() *= p;
        } else {
            out.push_back(p);
        }
        last = p;
    }
    return out;
}

using maker = std::function<tree(std::uint64_t)>;

// The split of n into radices, each pass a leaf where one op can do it and else large(r).
tree split_of(const std::vector<std::uint64_t> &radices, split_order order, const maker &large)
{
    std::vector<unsigned> r;
    std::vector<tree> passes;
    for (const std::uint64_t f : radices) {
        r.push_back(static_cast<unsigned>(f));
        passes.push_back(f <= 64 ? leaf_of(f) : large(f));
    }
    return stockham_passes_node(r, order, passes);
}

std::vector<std::uint64_t> radices_of(const std::vector<pass_step> &steps)
{
    std::vector<std::uint64_t> out;
    for (const pass_step &s : steps) {
        out.push_back(s.r);
    }
    return out;
}

tree gt_of(const std::vector<std::uint64_t> &factors, const maker &child)
{
    std::vector<tree> c;
    for (const std::uint64_t f : factors) {
        c.push_back(child(f));
    }
    return gt_node(gt_variant::scratch, c);
}

// A plain tree for n: a leaf up to 64, Rader (b) at the smallest M for a larger prime, and else
// DIT over the planner's pass list with such blocks on the passes above 64.
tree base(std::uint64_t n)
{
    if (n <= 64) {
        return leaf_of(n);
    }
    if (is_prime(n)) {
        const std::uint64_t m = smooth_m(2 * n - 3).front();
        return rader_b_node(n, m, base(m), base(m));
    }
    return split_of(radices_of(dit_passes(n)), split_order::dit, base);
}

// Another one, of other families where n has them: Good-Thomas by prime powers, DIF by primes for
// a prime power, Rader (a) for an odd prime, Bluestein for 2.
tree alt(std::uint64_t n)
{
    if (n == 2) {
        return bluestein_node(2, 3, base(3), base(3));
    }
    if (is_prime(n)) {
        return rader_a_node(n, base(n - 1), base(n - 1));
    }
    const std::vector<std::uint64_t> powers = prime_powers(n);
    if (powers.size() > 1) {
        return gt_of(powers, base);
    }
    return split_of(factor(n), split_order::dif, base);
}

// Whether a Rader node over this second transform may fold its kernel into it (tree.hpp).
bool foldable(const tree &second)
{
    return second.kind == candidate::cooley_tukey && second.order == split_order::dit &&
           fixed_radix(second.radices[0]) &&
           (second.children.empty() || second.children[0].kind == candidate::codelet);
}

// The trees of N the sweeps run, every family over every other at the top two levels or so. Each
// once, K recorded.
std::vector<tree> enumeration(std::uint64_t N)
{
    std::vector<tree> out;
    std::set<std::string> seen;
    const auto add = [&](const tree &t) {
        tree k = with_kernel_depths(t);
        if (seen.insert(to_text(k)).second) {
            out.push_back(std::move(k));
        }
    };
    const auto split2 = [&](std::uint64_t a, std::uint64_t b, split_order order, const tree &x,
                            const tree &y) {
        add(stockham_passes_node({static_cast<unsigned>(a), static_cast<unsigned>(b)}, order,
                                 {x, y}));
    };
    if (fixed_radix(N)) {
        add(codelet_node(N));
    }
    if (N <= 64) {
        add(direct_node(N));
    }
    for (std::uint64_t a = 2; a < N; ++a) {
        if (N % a != 0) {
            continue;
        }
        const std::uint64_t b = N / a;
        for (const split_order order : {split_order::dit, split_order::dif}) {
            split2(a, b, order, base(a), base(b));
            split2(a, b, order, alt(a), base(b));
            split2(a, b, order, base(a), alt(b));
        }
        if (std::gcd(a, b) == 1) {
            add(gt_node(gt_variant::scratch, {base(a), base(b)}));
            add(gt_node(gt_variant::scratch, {alt(a), alt(b)}));
        }
    }
    std::vector<std::uint64_t> primes = factor(N);
    if (primes.size() > 1) {
        for (int pass = 0; pass < 2; ++pass) {
            add(split_of(primes, split_order::dit, base));
            add(split_of(primes, split_order::dif, base));
            std::reverse(primes.begin(), primes.end());
        }
    }
    std::vector<std::uint64_t> powers = prime_powers(N);
    if (powers.size() > 1) {
        add(gt_of(powers, base));
        if (powers.size() > 2) {
            const tree inner = gt_of({powers[0], powers[1]}, base);
            std::vector<tree> c{inner};
            for (std::size_t i = 2; i < powers.size(); ++i) {
                c.push_back(base(powers[i]));
            }
            add(gt_node(gt_variant::scratch, c));
        }
        std::reverse(powers.begin(), powers.end());
        add(gt_of(powers, base));
    }
    const auto convolutions = [&](std::uint64_t M, const auto &make) {
        add(make(base(M), base(M), false));
        add(make(alt(M), base(M), false));
        add(make(base(M), alt(M), false));
        if (foldable(base(M))) {
            add(make(alt(M), base(M), true));
        }
    };
    const auto both_ends = [](std::uint64_t lo) {
        const std::vector<std::uint64_t> all = smooth_m(lo);
        return std::set<std::uint64_t>{all.front(), all.back()};
    };
    if (N > 2 && is_prime(N)) {
        convolutions(N - 1, [&](const tree &a, const tree &b, bool fuse) {
            return rader_a_node(N, a, b, std::nullopt, fuse);
        });
        for (const std::uint64_t M : both_ends(2 * N - 3)) {
            convolutions(M, [&](const tree &a, const tree &b, bool fuse) {
                return rader_b_node(N, M, a, b, std::nullopt, fuse);
            });
        }
    }
    for (const std::uint64_t M : both_ends(2 * N - 1)) {
        convolutions(
            M, [&](const tree &a, const tree &b, bool) { return bluestein_node(N, M, a, b); });
    }
    add(adapter_node(adapter_kind::to_scratch, base(N)));
    add(adapter_node(adapter_kind::in_place_by_copy, base(N)));
    add(adapter_node(adapter_kind::to_scratch,
                     adapter_node(adapter_kind::in_place_by_copy, alt(N))));
    return out;
}

// A random tree for n, deterministic in the generator: any family at any node, sub-plans on any
// pass, Good-Thomas over any grouping of the prime powers, folded kernels, adapters.
class random_trees {
  public:
    explicit random_trees(std::uint64_t seed) : rng_(seed) {}

    tree make(std::uint64_t n, unsigned depth = 0)
    {
        if (depth >= 4 || n == 1) {
            return base(n);
        }
        if (n <= 64 && pick(3) != 0) {
            return fixed_radix(n) && pick(3) != 0 ? codelet_node(n) : direct_node(n);
        }
        if (pick(12) == 0) {
            const adapter_kind kind =
                pick(2) == 0 ? adapter_kind::to_scratch : adapter_kind::in_place_by_copy;
            return adapter_node(kind, make(n, depth + 1));
        }
        if (n == 2 || (!is_prime(n) && pick(6) == 0)) {
            return convolution(n, 2, depth);
        }
        if (is_prime(n)) {
            return convolution(n, pick(3), depth);
        }
        if (const std::vector<std::uint64_t> powers = prime_powers(n);
            powers.size() > 1 && pick(2) == 0) {
            return coprime(powers, depth);
        }
        return split(n, depth);
    }

  private:
    std::mt19937_64 rng_;

    std::uint64_t pick(std::uint64_t below)
    {
        return rng_() % below;
    }
    template <class V> void shuffle(V &v)
    {
        for (std::size_t i = v.size(); i > 1; --i) {
            std::swap(v[i - 1], v[pick(i)]);
        }
    }

    tree split(std::uint64_t n, unsigned depth)
    {
        std::vector<std::uint64_t> f = factor(n);
        shuffle(f);
        while (f.size() > 2 && pick(2) == 0) { // join two neighbours
            const std::size_t i = pick(f.size() - 1);
            f[i] *= f[i + 1];
            f.erase(f.begin() + static_cast<std::ptrdiff_t>(i) + 1);
        }
        std::vector<unsigned> radices;
        std::vector<tree> passes;
        for (const std::uint64_t r : f) {
            radices.push_back(static_cast<unsigned>(r));
            passes.push_back(make(r, depth + 1));
        }
        return stockham_passes_node(radices, pick(2) == 0 ? split_order::dit : split_order::dif,
                                    passes);
    }
    tree coprime(std::vector<std::uint64_t> powers, unsigned depth)
    {
        shuffle(powers);
        while (powers.size() > 2 && pick(3) == 0) {
            powers[0] *= powers.back();
            powers.pop_back();
        }
        return gt_of(powers, [&](std::uint64_t f) { return make(f, depth + 1); });
    }
    // family 0: Rader (a), 1: Rader (b), 2: Bluestein.
    tree convolution(std::uint64_t n, std::uint64_t family, unsigned depth)
    {
        std::uint64_t M = n - 1;
        if (family != 0) {
            const std::vector<std::uint64_t> all = smooth_m(family == 1 ? 2 * n - 3 : 2 * n - 1);
            M = all[pick(all.size())];
        }
        const tree first = make(M, depth + 1);
        const tree second = make(M, depth + 1);
        if (family == 2) {
            return bluestein_node(n, M, first, second);
        }
        const bool fuse = foldable(second) && pick(2) == 0;
        return family == 0 ? rader_a_node(n, first, second, std::nullopt, fuse)
                           : rader_b_node(n, M, first, second, std::nullopt, fuse);
    }
};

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

// Inputs of one n and their forward reference. The inverse runs on conj(x), whose unscaled inverse
// DFT is conj(DFT(x)) exactly, so one reference serves both.
struct reference_set {
    std::vector<ref::vec> inputs;
    std::vector<ref::vec_dd> outputs;

    // The four pre-registered inputs, against the naive sum.
    explicit reference_set(std::uint64_t n)
        : inputs(ref::accuracy_inputs(n)), outputs(ref::dft_naive_many(inputs, -1))
    {
    }
    // The first `count` of them, against the double-double FFT.
    reference_set(std::uint64_t n, std::size_t count) : inputs(ref::accuracy_inputs(n))
    {
        inputs.resize(count);
        for (const ref::vec &x : inputs) {
            outputs.push_back(ref::dft_dd_fft(x, -1));
        }
    }
};

// The largest error of a loaded plan over the inputs, against the reference. Memory the plan should
// not read (OUT, the work area) starts as a NaN, so a read of it shows up.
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

// The sizes of a plan as fcp_load and its blob have them, with none of the planner's arithmetic.
// (fcp_plan_work_elems adds the core's own staging area to the plan's.)
plan_size loaded_size(const format::plan &p, const std::vector<std::uint8_t> &blob,
                      const test::loaded_plan &lp)
{
    return {p.ops.size(), p.tables.size(),         p.buffers.size(),
            p.work_elems, fcp_plan_work(lp.get()), blob.size()};
}

std::string to_string(const plan_size &s)
{
    return std::to_string(s.ops) + "/" + std::to_string(s.tables) + "/" +
           std::to_string(s.buffers) + "/" + std::to_string(s.work_elems) + "/" +
           std::to_string(s.work) + "/" + std::to_string(s.blob_bytes);
}

std::optional<v1_limit> limit_of(const std::function<void()> &f)
{
    try {
        f();
    } catch (const unlowerable &e) {
        return e.limit();
    }
    return std::nullopt;
}

// The ops of the general emitter's plan for t, and its element-steps per vector, summed over the
// tree alone by the table of composition.md section 6. This third count knows no table, buffer or
// map. It is what ties a plan to its tree: the emitter and general_size walk the tree in the same
// way, so a slip made in both (a child run twice, a codelet for a GENERIC leaf) leaves them equal.
struct tree_total {
    std::uint64_t ops = 0;
    std::uint64_t work = 0;
};

tree_total total_of(const tree &t)
{
    tree_total s;
    const auto add = [&s](const tree_total &x, std::uint64_t times) {
        s.ops += x.ops;
        s.work += times * x.work;
    };
    switch (t.kind) {
    case candidate::codelet:
        return {1, t.n};
    case candidate::direct:
        return {1, t.n * t.n};
    case candidate::cooley_tukey: {
        const std::size_t k = t.radices.size();
        const std::size_t no_twiddles = t.order == split_order::dit ? 0 : k - 1;
        for (std::size_t i = 0; i < k; ++i) {
            tree pass = leaf_of(t.radices[i]);
            if (t.children.size() == k) {
                pass = t.children[i];
            } else if (!t.children.empty() && i == no_twiddles) {
                pass = t.children[0];
            }
            add(total_of(pass), t.n / t.radices[i]);
            if (i != no_twiddles && pass.kind != candidate::codelet) {
                add({1, t.n}, 1); // the twiddles' CMUL
            }
        }
        return s;
    }
    case candidate::good_thomas:
        for (const tree &c : t.children) {
            add(total_of(c), t.n / c.n);
        }
        return s;
    case candidate::rader_unpadded:
    case candidate::rader_padded:
        add(total_of(t.children[0]), 1);
        add(total_of(t.children[1]), 1);
        add({4, 3 + t.n}, 1);
        if (!t.fuse) {
            add({1, t.m}, 1); // the kernel's CMUL
        }
        if (t.kind == candidate::rader_padded) {
            add({2, t.m}, 1); // the gather's COPY and the ZERO
        }
        return s;
    case candidate::bluestein:
        add(total_of(t.children[0]), 1);
        add(total_of(t.children[1]), 1);
        add({t.m > t.n ? 4u : 3u, t.n + 2 * t.m}, 1);
        return s;
    case candidate::adapter:
        add(total_of(t.children[0]), 1);
        add({1, t.n}, 1);
        return s;
    }
    throw std::logic_error("total_of: unknown kind");
}

// Everything lowerable() promises of one tree, against the general emitter, which does not ask it,
// and against fcp_load: "" or what is wrong. t has only the gt variant scratch. `lower_too`: also
// what lower() gives for a composed tree, which is the general emitter's plan over again.
std::string disagreement(const tree &t, bool inverse, bool in_place, bool lower_too = true)
{
    return what_of([&] {
        const auto need = [](bool ok, const std::string &what) {
            if (!ok) {
                throw std::runtime_error(what);
            }
        };
        need(lowerable(t, in_place), "not lowerable");
        const format::plan p = emit_general(t, inverse, in_place);
        const std::vector<std::uint8_t> blob = format::serialize(p);
        {
            const test::loaded_plan lp(blob);
            const std::string load = load_error(lp, t.n, inverse, in_place);
            need(load.empty(), "the general plan: " + load);
            const plan_size got = loaded_size(p, blob, lp);
            const plan_size want = general_size(t, in_place);
            need(got == want, "sizes " + to_string(got) + ", general_size " + to_string(want));
            need(size_of(p) == got, "size_of " + to_string(size_of(p)));
            const tree_total total = total_of(t);
            need(got.ops == total.ops && got.work == total.work,
                 "sizes " + to_string(got) + ", but the tree has " + std::to_string(total.ops) +
                     " ops and W = " + std::to_string(total.work));
            need(got.buffers <= 6, "more than 4 SCRATCH buffers");
        }
        validate(t, p, inverse, in_place);
        const std::optional<entry_point> e = named(t);
        if (!e && !lower_too) {
            return;
        }
        const format::plan q = lower(t, inverse, in_place);
        validate(t, q, inverse, in_place);
        const std::vector<std::uint8_t> lowered = format::serialize(q);
        if (!e) {
            need(lowered == blob, "lower() is not the general plan of a composed tree");
            return;
        }
        const test::loaded_plan lp(lowered);
        const std::string load = load_error(lp, t.n, inverse, in_place);
        need(load.empty(), "lower(): " + load);
        if (const std::optional<plan_size> size = entry_size(*e, t, in_place)) {
            const plan_size got = loaded_size(q, lowered, lp);
            need(got == *size, "sizes " + to_string(got) + ", entry_size " + to_string(*size));
        }
    });
}

// The non-test lengths in [lo, hi].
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

// ---- The entry points ---------------------------------------------------------------------------

// For an entry point's tree: lower() writes the entry point's own bytes, in both directions and
// placements, of the size entry_size() gives where it gives one, and lowerable() says so; K does
// not matter. Counts the plans, and the trees whose general plan (forward, out of place) differs.
struct known_count {
    std::size_t plans = 0;
    std::size_t differ = 0; // the general emitter would write other bytes
};

// The counts are pinned, here and in the other aggregates, so that none can come to check less
// unnoticed.
void expect_count(const char *what, const known_count &count, std::size_t plans, std::size_t differ)
{
    EXPECT_EQ(count.plans, plans) << what;
    EXPECT_EQ(count.differ, differ) << what;
}

void check_known(failure_list &failures, known_count &count, const tree &t, entry_point::function f,
                 const std::function<format::plan(bool inverse, bool in_place)> &own,
                 bool in_place_too = true)
{
    for (const bool in_place : {false, true}) {
        if (in_place && !in_place_too) {
            continue;
        }
        for (const bool inverse : {false, true}) {
            const std::string why = what_of([&] {
                const std::optional<entry_point> e = named(t);
                if (!e || e->f != f) {
                    throw std::runtime_error("named() does not name its entry point");
                }
                if (!lowerable(t, in_place)) {
                    throw std::runtime_error("not lowerable");
                }
                const format::plan p = own(inverse, in_place);
                if (const std::optional<plan_size> size = entry_size(*e, t, in_place);
                    size && *size != size_of(p)) {
                    throw std::runtime_error("sizes " + to_string(size_of(p)) + ", entry_size " +
                                             to_string(*size));
                }
                const std::vector<std::uint8_t> want = format::serialize(p);
                if (format::serialize(lower(t, inverse, in_place)) != want) {
                    throw std::runtime_error("other bytes than the entry point's");
                }
                ++count.plans;
                if (inverse || in_place) {
                    return;
                }
                tree bare = t; // no K recorded
                std::function<void(tree &)> clear = [&](tree &x) {
                    x.kernel_depth.reset();
                    std::for_each(x.children.begin(), x.children.end(), clear);
                };
                clear(bare);
                if (with_kernel_depths(bare) != t) {
                    throw std::runtime_error("with_kernel_depths does not give its K");
                }
                if (format::serialize(lower(bare, inverse, in_place)) != want) {
                    throw std::runtime_error("other bytes without K");
                }
                if (t.kind != candidate::good_thomas || t.variant == gt_variant::scratch) {
                    const format::plan general = emit_general(t, inverse, in_place);
                    count.differ += format::serialize(general) != want ? 1 : 0;
                }
            });
            if (!why.empty()) {
                failures.add(name_of(t, inverse, in_place) + ": " + why);
            }
        }
    }
}

// Aggregates over non-test lengths. The general emitter writes other bytes for most of these trees,
// so equality here is the dispatch's doing.
TEST(Compose, KnownTreesKeepTheirBytes)
{
    using function = entry_point::function;
    failure_list failures;
    known_count leaves;
    known_count stockhams;
    for (const std::uint64_t n : non_test_lengths(1, 512)) {
        if (n <= 64) {
            check_known(failures, leaves, direct_node(n), function::direct,
                        [&](bool inverse, bool in_place) { return direct(n, inverse, in_place); });
        }
        // Stockham: the pass list of plan() for a 7-smooth n, else one prime up to 61 on the
        // twiddle-free pass; both orders, with and without the GENERIC pass.
        std::vector<std::uint64_t> r = radices_of(dit_passes(n));
        if (r.empty() || r[0] > 64 || (r.size() > 1 && !fixed_radix(r[1]))) {
            continue;
        }
        for (const split_order order : {split_order::dit, split_order::dif}) {
            std::vector<unsigned> radices(r.begin(), r.end());
            if (order == split_order::dif) {
                std::reverse(radices.begin(), radices.end());
            }
            for (const bool generic_pass : {false, true}) {
                const tree t = stockham_tree(n, radices, order, generic_pass);
                if (t.kind == candidate::direct) {
                    continue; // direct(n), above
                }
                check_known(failures, t.kind == candidate::codelet ? leaves : stockhams, t,
                            function::stockham, [&](bool inverse, bool in_place) {
                                stockham_options o;
                                o.inverse = inverse;
                                o.in_place = in_place;
                                o.tw = order == split_order::dit ? twiddles::dit : twiddles::dif;
                                o.generic_pass = generic_pass;
                                return stockham(n, radices, o);
                            });
            }
        }
    }
    expect_count("leaves", leaves, 200, 0);
    expect_count("stockhams", stockhams, 3904, 976);

    known_count gt;
    known_count gt_ct;
    for (std::uint64_t n1 = 2; n1 <= 64; ++n1) {
        for (std::uint64_t n2 = 2; n2 <= 64; ++n2) {
            if (std::gcd(n1, n2) != 1 || (n1 * 5 + n2) % 11 != 0 ||
                prereg::is_test_length(n1 * n2)) {
                continue;
            }
            for (const gt_variant v :
                 {gt_variant::scratch, gt_variant::direct, gt_variant::rotated}) {
                check_known(
                    failures, gt, good_thomas_tree(n1, n2, v), function::good_thomas,
                    [&](bool inverse, bool in_place) {
                        return good_thomas(n1, n2, v, inverse, in_place);
                    },
                    v != gt_variant::direct);
            }
        }
    }
    for (const std::uint64_t n1 : {3u, 5u, 9u, 11u, 13u, 64u}) {
        for (const std::uint64_t p : {2u, 4u, 11u, 16u, 63u}) {
            for (const std::uint64_t q : {5u, 8u, 16u, 25u, 49u}) {
                if (p * q <= 64 || n1 * p * q > 20000 || std::gcd(n1, p * q) != 1 ||
                    prereg::is_test_length(n1 * p * q)) {
                    continue;
                }
                check_known(failures, gt_ct, good_thomas_ct_tree(n1, p, q),
                            function::good_thomas_ct, [&](bool inverse, bool in_place) {
                                return good_thomas_ct(n1, p, q, inverse, in_place);
                            });
            }
        }
    }
    expect_count("gt", gt, 1820, 182);
    expect_count("gt_ct", gt_ct, 240, 60);
    EXPECT_EQ(failures.count(), 0u) << failures.text();
}

TEST(Compose, KnownConvolutionsKeepTheirBytes)
{
    using function = entry_point::function;
    failure_list failures;
    // Rader: both forms at both ends of M, both child forms, fused or not; 167, 179, 227, 263 and
    // 269 have a nested block in form (a), and 2879 (below) is a chain of six.
    known_count raders;
    const auto check_rader = [&](std::uint64_t p) {
        std::vector<rader_options> options;
        for (const bool fuse : {false, true}) {
            rader_options o;
            o.fuse = fuse;
            options.push_back(o);
            o.child = rader_form::b;
            options.push_back(o);
            o.form = rader_form::b;
            options.push_back(o);
            o.m = next_pow2(2 * p - 3);
            options.push_back(o);
        }
        for (const rader_options &o : options) {
            check_known(failures, raders, rader_tree(p, o), function::rader,
                        [&](bool inverse, bool in_place) {
                            rader_options own = o;
                            own.inverse = inverse;
                            own.in_place = in_place;
                            return rader(p, own);
                        });
        }
    };
    for (const std::uint64_t p : non_test_lengths(3, 270)) {
        if (is_prime(p)) {
            check_rader(p);
        }
    }
    prereg::require_non_test(2879);
    check_rader(2879);
    expect_count("raders", raders, 1152, 288);

    known_count bluesteins;
    for (const std::uint64_t n : non_test_lengths(1, 96)) {
        for (const std::uint64_t m : {std::uint64_t{0}, next_pow2(2 * n - 1)}) {
            for (const bluestein_inner inner :
                 {bluestein_inner::automatic, bluestein_inner::generic,
                  bluestein_inner::stockham}) {
                bluestein_options o;
                o.m = m;
                o.inner = inner;
                if (inner == bluestein_inner::generic && smooth_m(2 * n - 1).back() > 64) {
                    continue; // no single op
                }
                check_known(failures, bluesteins, bluestein_tree(n, o), function::bluestein,
                            [&](bool inverse, bool in_place) {
                                bluestein_options own = o;
                                own.inverse = inverse;
                                own.in_place = in_place;
                                return bluestein(n, own);
                            });
            }
        }
    }
    expect_count("bluesteins", bluesteins, 1144, 277);
    EXPECT_EQ(failures.count(), 0u) << failures.text();
}

// Trees near an entry point's that it does not write: lower() must not hand them over.
TEST(Compose, NearMissesAreNotNamed)
{
    for (const char *s : {
             // GENERIC on a twiddled pass, which stockham() refuses.
             "stockham 44 dit [4 11]",
             "stockham 44 dif [11 4]",
             "stockham 143 dit [13 11]",
             "stockham 121 dif [11 11]",
             "stockham 132 dit [4 11 3]",
             "stockham 1024 dit [16 16 4] (codelet 16) (direct 16) (codelet 4)",
             // Two leaf factors that are not the codelets good_thomas() picks, or a third factor.
             "gt 12 scratch (direct 3) (direct 4)",
             "gt 165 scratch (codelet 3) (codelet 5) (direct 11)",
             // A DIF or three-pass sub-plan, which good_thomas_ct() does not write.
             "gt 240 scratch (codelet 3) (stockham 80 dif [16 5])",
             "gt 768 scratch (codelet 3) (stockham 256 dit [16 4 4])",
             // Two transforms that differ, and a nested block that rader() does not choose.
             "rader 89 a M=88 (stockham 88 dit [11 8]) (stockham 88 dit [11 4 2])",
             "rader 89 a M=88 (stockham 88 dif [8 11]) (stockham 88 dif [8 11])",
             "bluestein 23 M=45 (direct 45) (stockham 45 dit [5 3 3])",
             "bluestein 23 M=45 (gt 45 scratch (codelet 5) (direct 9)) "
             "(gt 45 scratch (codelet 5) (direct 9))",
             "adapter 1024 to_scratch (stockham 1024 dit [16 16 4])",
         }) {
        const tree t = T(s);
        EXPECT_FALSE(named(t)) << s;
        for (const bool in_place : {false, true}) {
            EXPECT_EQ(disagreement(t, in_place, in_place), "") << s;
        }
    }
}

// ---- lowerable(), the sizes and the plans -------------------------------------------------------

// Every tree of enumeration(N), for every non-test N in the range, each in one direction and
// placement; lower() for one in eight of the composed ones, which emits the same plan over again.
void lowerable_agrees(std::uint64_t lo, std::uint64_t hi, std::size_t lengths, std::size_t trees)
{
    failure_list failures;
    std::size_t count = 0;
    const std::vector<std::uint64_t> ns = non_test_lengths(lo, hi);
    for (const std::uint64_t n : ns) {
        for (const tree &t : enumeration(n)) {
            const bool by_copy =
                t.kind == candidate::adapter && t.adapter == adapter_kind::in_place_by_copy;
            const bool inverse = count % 2 == 1;
            const bool in_place = by_copy || count % 4 >= 2;
            const std::string why = disagreement(t, inverse, in_place, count / 4 % 8 == 0);
            ++count;
            if (!why.empty()) {
                failures.add(name_of(t, inverse, in_place) + ": " + why);
            }
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    EXPECT_EQ(ns.size(), lengths);
    EXPECT_EQ(count, trees);
}

TEST(Compose, LowerableAgreesWithLowerTo128)
{
    lowerable_agrees(2, 128, 85, 2990);
}

TEST(Compose, LowerableAgreesWithLowerTo256)
{
    lowerable_agrees(129, 256, 111, 4818);
}

TEST(Compose, LowerableAgreesWithLowerTo384)
{
    lowerable_agrees(257, 384, 121, 5825);
}

TEST(Compose, LowerableAgreesWithLowerTo448)
{
    lowerable_agrees(385, 448, 60, 2949);
}

TEST(Compose, LowerableAgreesWithLowerTo512)
{
    lowerable_agrees(449, 512, 57, 2949);
}

// Random trees, deeper and stranger than the enumeration, of random non-test lengths.
TEST(Compose, LowerableAgreesWithLowerOnRandomTrees)
{
    failure_list failures;
    std::mt19937_64 rng(20261203);
    random_trees make(71);
    std::size_t count = 0;
    std::size_t composed = 0;
    while (count < 900) {
        const std::uint64_t hi = count < 840 ? 512 : 20000;
        const std::uint64_t n = 2 + rng() % (hi - 1);
        if (prereg::is_test_length(n)) {
            continue;
        }
        const tree t = with_kernel_depths(make.make(n));
        const bool by_copy =
            t.kind == candidate::adapter && t.adapter == adapter_kind::in_place_by_copy;
        const bool inverse = rng() % 2 == 1;
        const bool in_place = by_copy || rng() % 2 == 1;
        ++count;
        composed += named(t) ? 0 : 1;
        const std::string why = disagreement(t, inverse, in_place, count % 8 == 0);
        if (!why.empty()) {
            failures.add(name_of(t, inverse, in_place) + ": " + why);
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    EXPECT_EQ(composed, 784u);
}

// ---- Accuracy -----------------------------------------------------------------------------------

// Runs trees of one length against one reference: the largest error as a fraction of 8*u*L, with
// the failures added to the list.
double worst_fraction(const std::vector<tree> &trees, const reference_set &r,
                      failure_list &failures, std::size_t index)
{
    double worst = 0;
    for (const tree &t : trees) {
        const bool by_copy =
            t.kind == candidate::adapter && t.adapter == adapter_kind::in_place_by_copy;
        const bool inverse = index % 2 == 1;
        const bool in_place = by_copy || index % 4 >= 2;
        ++index;
        double fraction = 0;
        const std::string why = what_of([&] {
            const format::plan p =
                named(t) ? emit_general(t, inverse, in_place) : lower(t, inverse, in_place);
            const test::loaded_plan lp(format::serialize(p));
            fraction = max_error(lp, r, inverse) / ref::error_bound(accuracy_depth(t));
        });
        if (!why.empty() || !(fraction <= 1)) {
            failures.add(name_of(t, inverse, in_place) + ": " +
                         (why.empty() ? std::to_string(fraction) + " of the bound" : why));
        }
        worst = std::isnan(fraction) ? fraction : std::max(worst, fraction);
    }
    return worst;
}

// The general emitter's plans, the named trees' included (their own plans are the entry points'
// tests), for every non-test N in the range: all of its trees or every stride-th, `expected` in
// all.
void within_the_bound(std::uint64_t lo, std::uint64_t hi, std::size_t stride, std::size_t expected)
{
    failure_list failures;
    double worst = 0;
    std::size_t index = 0;
    std::size_t plans = 0;
    for (const std::uint64_t n : non_test_lengths(lo, hi)) {
        std::vector<tree> trees;
        for (const tree &t : enumeration(n)) {
            if (index++ % stride == 0) {
                trees.push_back(t);
            }
        }
        if (trees.empty()) {
            continue;
        }
        const double f = worst_fraction(trees, reference_set(n), failures, plans);
        worst = std::isnan(f) ? f : std::max(worst, f);
        plans += trees.size();
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    EXPECT_EQ(plans, expected);
    ::testing::Test::RecordProperty("plans", static_cast<int>(plans));
    ::testing::Test::RecordProperty("worst_fraction_of_the_bound", std::to_string(worst));
}

TEST(Compose, ComposedTreesWithinTheBoundTo64)
{
    within_the_bound(2, 64, 1, 1120);
}

TEST(Compose, ComposedTreesWithinTheBoundTo256)
{
    within_the_bound(65, 256, 7, 956);
}

TEST(Compose, ComposedTreesWithinTheBoundTo512)
{
    within_the_bound(257, 512, 13, 902);
}

// ---- Hand-picked trees --------------------------------------------------------------------------

// composition.md's worked examples and the composed trees the M2 plan names, each with its sizes,
// its L by hand (decision D3; c(x) = ceil(log2 x)) and its error on the four inputs against the
// naive sum, in both directions and placements. The last five are trees that a mix-up between
// nodes, the same in the emitter and in general_size, would turn into another plan.
TEST(Compose, WorkedExamples)
{
    struct row {
        const char *text;
        bool in_place;
        plan_size size;
        unsigned L;
    };
    const std::vector<row> rows = {
        // c(165) = 8, leaves only.
        {"gt 165 scratch (codelet 3) (codelet 5) (direct 11)",
         false,
         {3, 3, 3, 165, 2145, 2072},
         8},
        {"adapter 165 in_place_by_copy (gt 165 scratch (codelet 3) (codelet 5) (direct 11))",
         true,
         {4, 3, 4, 330, 2310, 2216},
         8},
        // 804 = 12 * 67: c(804) + c(66) + K(66) + c(66) = 10 + 3 * 7.
        {"gt 804 scratch (direct 12) (rader 67 a M=66 (stockham 66 dit [11 3 2]) "
         "(stockham 66 dit [11 3 2]))",
         false,
         {12, 8, 5, 1620, 31872, 14528},
         31},
        {"gt 804 scratch (rader 67 a M=66 (stockham 66 dit [11 3 2]) (stockham 66 dit [11 3 2])) "
         "(direct 12)",
         false,
         {12, 8, 6, 2424, 31872, 14544},
         31},
        // Form (b) at M = 135: 10 + 3 * 8, with the kernel folded and not.
        {"gt 804 scratch (direct 12) (rader 67 b M=135 fuse (stockham 135 dit [3 3 3 5]) "
         "(stockham 135 dit [3 3 3 5]))",
         false,
         {15, 8, 6, 4884, 25068, 17008},
         34},
        {"gt 804 scratch (direct 12) (rader 67 b M=135 (stockham 135 dit [3 3 3 5]) "
         "(stockham 135 dit [3 3 3 5]))",
         false,
         {16, 8, 6, 4884, 26688, 17136},
         34},
        // DIF, whose twiddle-free pass, the block's, is the last: c(268) + 3 * 7.
        {"stockham 268 dif [4 67] (rader 67 a M=66 (stockham 66 dit [11 3 2]) "
         "(stockham 66 dit [11 3 2]))",
         false,
         {12, 7, 5, 540, 7676, 11096},
         30},
        // Bluestein under Good-Thomas: c(92) + 3 * c(45).
        {"gt 92 scratch (codelet 4) (bluestein 23 M=45 (stockham 45 dit [5 3 3]) "
         "(stockham 45 dit [5 3 3]))",
         false,
         {11, 7, 4, 360, 1624, 4856},
         25},
        // A block on every pass, so one with twiddles: c(4489) + 3 * 7.
        {"stockham 4489 dit [67 67] (rader 67 a M=66 (stockham 66 dit [11 3 2]) "
         "(stockham 66 dit [11 3 2])) (rader 67 a M=66 (stockham 66 dit [11 3 2]) "
         "(stockham 66 dit [11 3 2]))",
         true,
         {23, 8, 6, 13534, 252657, 131816},
         34},
        // Twiddled GENERIC passes, which no entry point writes: leaves only, c(n).
        {"stockham 143 dit [13 11]", false, {3, 3, 3, 143, 3575, 3240}, 8},
        {"stockham 44 dif [11 4]", true, {3, 2, 3, 44, 572, 1424}, 6},
        {"gt 1155 scratch (codelet 3) (codelet 5) (codelet 7) (direct 11)",
         false,
         {4, 3, 3, 1155, 16170, 10120},
         11},
        // Two Good-Thomas nodes of one length whose index maps must not be shared: other factor
        // orders (the gathers' and, in the Bluestein, the scatters' too), then another batch.
        {"stockham 225 dit [15 15] (gt 15 scratch (codelet 3) (codelet 5)) "
         "(gt 15 scratch (codelet 5) (codelet 3))",
         false,
         {5, 5, 4, 450, 1125, 8104},
         8},
        {"bluestein 10 M=21 (gt 21 scratch (codelet 3) (codelet 7)) "
         "(gt 21 scratch (codelet 7) (codelet 3))",
         false,
         {8, 7, 5, 63, 136, 2224},
         19}, // c(10) + 3 * c(21)
        {"stockham 225 dit [15 15] (gt 15 scratch (codelet 3) (codelet 5)) "
         "(gt 15 scratch (codelet 3) (codelet 5))",
         false,
         {5, 4, 4, 450, 1125, 7176},
         8},
        // Each transform and each leaf as the tree has it: two unlike transforms in one Rader
        // block, c(19) + 3 * c(18), and GENERIC DFTs of radices that have a codelet.
        {"rader 19 a M=18 (stockham 18 dif [2 9]) (stockham 18 dit [3 6])",
         false,
         {10, 7, 6, 57, 364, 2872},
         20},
        {"gt 165 scratch (direct 3) (direct 5) (direct 11)", false, {3, 5, 3, 165, 3135, 2248}, 8},
    };
    failure_list failures;
    double worst = 0;
    for (const row &r : rows) {
        const tree t = T(r.text);
        EXPECT_EQ(to_string(general_size(t, r.in_place)), to_string(r.size)) << r.text;
        EXPECT_EQ(accuracy_depth(t), r.L) << r.text;
        const reference_set ref(t.n);
        for (const bool in_place : {false, true}) {
            const bool by_copy = t.kind == candidate::adapter; // at the root: IN_PLACE only
            if (by_copy && !in_place) {
                continue;
            }
            for (const bool inverse : {false, true}) {
                EXPECT_EQ(disagreement(t, inverse, in_place), "") << r.text;
                const test::loaded_plan lp(format::serialize(lower(t, inverse, in_place)));
                const double f = max_error(lp, ref, inverse) / ref::error_bound(r.L);
                if (!(f <= 1)) {
                    failures.add(name_of(t, inverse, in_place) + ": " + std::to_string(f) +
                                 " of the bound");
                }
                worst = std::isnan(f) ? f : std::max(worst, f);
            }
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    RecordProperty("worst_fraction_of_the_bound", std::to_string(worst));
}

// Where an adapter's COPY stands: before the child's ops or after them. The DFT and the sizes are
// the same either way, so only the op list shows it.
TEST(Compose, AdaptersCopyOnTheirOwnSide)
{
    using format::kOpCopy;
    using format::kOpDft;
    const auto opcodes = [](const char *s) {
        std::vector<std::uint8_t> out;
        for (const format::op &o : lower(T(s), false, false).ops) {
            out.push_back(o.opcode);
        }
        return out;
    };
    EXPECT_EQ(opcodes("stockham 49 dit [7 7] (adapter 7 to_scratch (codelet 7))"),
              (std::vector<std::uint8_t>{kOpCopy, kOpDft, kOpDft}));
    EXPECT_EQ(opcodes("stockham 49 dit [7 7] (adapter 7 in_place_by_copy (codelet 7))"),
              (std::vector<std::uint8_t>{kOpDft, kOpCopy, kOpDft}));
}

// One large hand-picked tree, forward and inverse, against the double-double FFT.
void large_tree(const char *text, const plan_size &size, unsigned L, std::size_t inputs)
{
    const tree t = T(text);
    EXPECT_EQ(to_string(general_size(t, false)), to_string(size));
    EXPECT_EQ(accuracy_depth(t), L);
    ASSERT_TRUE(lowerable(t, false));
    ASSERT_TRUE(lowerable(t, true));
    const reference_set ref(t.n, inputs);
    double worst = 0;
    for (const bool inverse : {false, true}) {
        const bool in_place = inverse;
        const test::loaded_plan lp(format::serialize(lower(t, inverse, in_place)));
        ASSERT_EQ(load_error(lp, t.n, inverse, in_place), "");
        worst = std::max(worst, max_error(lp, ref, inverse) / ref::error_bound(L));
    }
    EXPECT_LE(worst, 1.0);
    ::testing::Test::RecordProperty("worst_fraction_of_the_bound", std::to_string(worst));
}

// 13 * 1601, with L = c(20813) + c(1600) + K(1600) + c(1600) = 15 + 3 * 11.
TEST(Compose, PinnedTrainLength20813WithinTheBound)
{
    large_tree("gt 20813 scratch (direct 13) (rader 1601 a M=1600 (stockham 1600 dit [16 5 5 4]) "
               "(stockham 1600 dit [16 5 5 4]))",
               {14, 8, 6, 62439, 478621, 311000}, 48, 4);
}

// 31 * 17909, with L = c(555179) + c(17908) + K(17908) + c(17908) = 20 + 3 * 15.
TEST(Compose, PinnedTrainLength555179WithinTheBound)
{
    large_tree("gt 555179 scratch (direct 31) (rader 17909 a M=17908 "
               "(stockham 17908 dit [37 11 11 4]) (stockham 17908 dit [37 11 11 4]))",
               {18, 10, 6, 1665537, 87159321, 7317328}, 65, 1);
}

// The smallest p that rader() refuses for scope, p - 1 = 2 * 67 * 89, by Good-Thomas inside:
// c(11927) + T + K + T with T = c(11926) + 3 * c(88) = 14 + 21 and K = c(11926) + 3 * c(256), the
// planner's kernel FFT taking the factor 89 by Bluestein: 14 + 35 + 38 + 35.
TEST(Compose, TwoLargePrimesUnderRaderWithinTheBound)
{
    large_tree("rader 11927 a M=11926 (gt 11926 scratch (codelet 2) "
               "(rader 67 a M=66 (stockham 66 dit [11 3 2]) (stockham 66 dit [11 3 2])) "
               "(rader 89 a M=88 (stockham 88 dit [11 8]) (stockham 88 dit [11 8]))) "
               "(gt 11926 scratch (codelet 2) "
               "(rader 67 a M=66 (stockham 66 dit [11 3 2]) (stockham 66 dit [11 3 2])) "
               "(rader 89 a M=88 (stockham 88 dit [11 8]) (stockham 88 dit [11 8])))",
               {47, 14, 6, 36003, 1321276, 536896}, 122, 2);
}

// The smallest p whose form-(a) chain, seven levels, passes rader()'s 14 SCRATCH buffers: its tree
// exists, and lower() takes it to the general emitter, which needs four.
TEST(Compose, ADeepRaderChainFallsBackToTheGeneralEmitter)
{
    prereg::require_non_test(34549);
    const tree t = rader_tree(34549, {});
    EXPECT_EQ(limit_of([] { rader(34549, {}); }), v1_limit::buffers);
    ASSERT_TRUE(named(t));
    EXPECT_GT(entry_size(*named(t), t, false).value().buffers, 16u);
    EXPECT_TRUE(lowerable(t, false));
    const format::plan p = lower(t, false, false);
    EXPECT_EQ(p, emit_general(t, false, false));
    EXPECT_EQ(what_of([&] { validate(t, p, false, false); }), "");
    const test::loaded_plan lp(format::serialize(p));
    ASSERT_EQ(load_error(lp, 34549, false, false), "");
    const reference_set ref(34549, 1);
    EXPECT_LE(max_error(lp, ref, false), ref::error_bound(accuracy_depth(t)));
}

// ---- Refusals -----------------------------------------------------------------------------------

// Both functions, both directions: lower() throws unlowerable with this limit, lowerable() is
// false.
void expect_refused(const tree &t, bool in_place, v1_limit limit)
{
    prereg::require_non_test(t.n);
    // First, and alone: a tree this is wrong about may be large.
    ASSERT_FALSE(lowerable(t, in_place)) << to_text(t).substr(0, 300);
    for (const bool inverse : {false, true}) {
        EXPECT_EQ(limit_of([&] { lower(t, inverse, in_place); }), limit)
            << to_text(t).substr(0, 300);
    }
}

// Good-Thomas in the variants direct and rotated lowers as good_thomas()'s own plan or not at all.
TEST(Compose, OtherGoodThomasVariantsAreOutOfScopeInside)
{
    for (const gt_variant v : {gt_variant::direct, gt_variant::rotated}) {
        const tree own = good_thomas_tree(2, 5, v);
        prereg::require_non_test(own.n);
        EXPECT_TRUE(lowerable(own, false));
        if (v == gt_variant::direct) {
            expect_refused(own, true, v1_limit::scope); // good_thomas() has no such form
        } else {
            EXPECT_TRUE(lowerable(own, true));
        }
        for (const bool in_place : {false, true}) {
            // Below the root, under every kind of node.
            expect_refused(adapter_node(adapter_kind::to_scratch, own), in_place, v1_limit::scope);
            expect_refused(gt_node(gt_variant::scratch, {codelet_node(7), own}), in_place,
                           v1_limit::scope);
            expect_refused(stockham_node({10, 4}, split_order::dit, own), in_place,
                           v1_limit::scope);
            expect_refused(rader_a_node(11, own, direct_node(10)), in_place, v1_limit::scope);
            expect_refused(bluestein_node(5, 10, direct_node(10), own), in_place, v1_limit::scope);
            // Three factors, and a factor that is not a leaf.
            expect_refused(gt_node(v, {codelet_node(2), codelet_node(3), codelet_node(7)}),
                           in_place, v1_limit::scope);
            expect_refused(gt_node(v, {codelet_node(3), stockham_node({16, 16}, split_order::dit)}),
                           in_place, v1_limit::scope);
            // Two leaves, but not the ones good_thomas() has for these factors.
            expect_refused(gt_node(v, {direct_node(2), direct_node(5)}), in_place, v1_limit::scope);
        }
    }
    // The same splits lower as scratch.
    EXPECT_EQ(disagreement(T("gt 42 scratch (codelet 2) (codelet 3) (codelet 7)"), false, true),
              "");
}

// A malformed tree or request is a bug, reported as one by both functions, and never "unlowerable".
TEST(Compose, MalformedTreesAreInvalidArguments)
{
    const auto expect_invalid = [](const tree &t, bool in_place) {
        EXPECT_THROW(lowerable(t, in_place), std::invalid_argument) << to_text(t);
        EXPECT_THROW(lower(t, false, in_place), std::invalid_argument) << to_text(t);
    };
    for (const char *s : {
             "stockham 1023 dit [16 16 4]",
             "gt 64 scratch (codelet 4) (codelet 16)",
             "rader 89 a M=88 (stockham 88 dit [11 8])",
             "gt 768 scratch (codelet 3) (stockham 256 dit [16 12])",
             "codelet 6",
         }) {
        const tree t = from_text(s);
        prereg::require_non_test(t.n);
        expect_invalid(t, false);
        expect_invalid(t, true);
    }
    // This adapter serves an IN_PLACE request, so at the root of another one it is a mistake; below
    // the root it is a plain copy.
    const tree by_copy = T("adapter 1024 in_place_by_copy (stockham 1024 dit [16 16 4])");
    expect_invalid(by_copy, false);
    EXPECT_TRUE(lowerable(by_copy, true));
    EXPECT_TRUE(lowerable(adapter_node(adapter_kind::to_scratch, by_copy), false));
    // No validator message is lost.
    const std::string why = what_of([] { lower(from_text("codelet 6"), false, false); });
    EXPECT_NE(why.find("2, 3, 4, 5, 7, 8 or 16"), std::string::npos) << why;
}

// K bounds the kernel's error, so a tree that records another K than its kernel FFT has would get
// the wrong L.
TEST(Compose, ARecordedKernelDepthIsChecked)
{
    prereg::require_non_test(89);
    const std::string head = "gt 178 scratch (codelet 2) (rader 89 a M=88";
    const std::string tail = " (stockham 88 dit [11 8]) (stockham 88 dit [11 8]))";
    prereg::require_non_test(178);
    const tree unset = from_text(head + tail);
    EXPECT_EQ(with_kernel_depths(unset), from_text(head + " K=7" + tail)); // c(88)
    EXPECT_TRUE(lowerable(unset, false));
    EXPECT_EQ(lower(unset, false, false), lower(with_kernel_depths(unset), false, false));
    for (const char *k : {" K=0", " K=6", " K=8", " K=4000"}) {
        const tree wrong = from_text(head + k + tail);
        EXPECT_THROW(lowerable(wrong, false), std::invalid_argument) << k;
        EXPECT_THROW(lower(wrong, false, false), std::invalid_argument) << k;
        EXPECT_EQ(with_kernel_depths(wrong), with_kernel_depths(unset)) << k;
    }
    // At any node: in a first child, and inside a convolution's own transform.
    for (const char *s : {
             "gt 35 scratch (rader 7 b M=12 K=99 (direct 12) (direct 12)) (codelet 5)",
             "rader 23 a M=22 (stockham 22 dif [2 11] "
             "(rader 11 b M=20 K=99 (direct 20) (direct 20))) (direct 22)",
         }) {
        const tree wrong = from_text(s);
        prereg::require_non_test(wrong.n);
        EXPECT_THROW(lowerable(wrong, false), std::invalid_argument) << s;
        EXPECT_THROW(lower(wrong, false, false), std::invalid_argument) << s;
        EXPECT_TRUE(lowerable(with_kernel_depths(wrong), false)) << s;
    }
}

// ---- Caps ---------------------------------------------------------------------------------------

constexpr v1_limit kCapOrder[] = {v1_limit::ops,        v1_limit::buffers, v1_limit::tables,
                                  v1_limit::work_elems, v1_limit::work,    v1_limit::blob_bytes};

std::uint64_t &field(plan_size &s, v1_limit limit)
{
    switch (limit) {
    case v1_limit::ops:
        return s.ops;
    case v1_limit::buffers:
        return s.buffers;
    case v1_limit::tables:
        return s.tables;
    case v1_limit::work_elems:
        return s.work_elems;
    case v1_limit::work:
        return s.work;
    case v1_limit::blob_bytes:
        return s.blob_bytes;
    case v1_limit::dims:
    case v1_limit::indexed_base:
    case v1_limit::scope:
        break;
    }
    throw std::logic_error("no such size");
}

// A plan exactly at the caps fits, and one element over any of them does not: on the comparison
// lowerable() makes, and on the emitter's builder, with the caps lowered to a small plan's sizes.
TEST(Compose, TheCapsAreExact)
{
    // format v1's: docs/format.md sections 1, 2 and 5.
    const plan_size v1{4096, 64, 16, 268435456, 17179869184, 2147483648};
    EXPECT_EQ(plan_caps{}.max, v1);
    EXPECT_EQ(first_over(v1), std::nullopt);
    for (const v1_limit limit : kCapOrder) {
        plan_size s = v1;
        ++field(s, limit);
        EXPECT_EQ(first_over(s), limit);
    }
    plan_size all = v1;
    for (const v1_limit limit : kCapOrder) {
        ++field(all, limit);
    }
    for (const v1_limit limit : kCapOrder) { // reported in this order
        EXPECT_EQ(first_over(all), limit);
        --field(all, limit);
    }

    for (const char *s : {"gt 804 scratch (direct 12) (rader 67 a M=66 (stockham 66 dit [11 3 2]) "
                          "(stockham 66 dit [11 3 2]))",
                          "gt 92 scratch (codelet 4) (bluestein 23 M=45 (stockham 45 dit [5 3 3]) "
                          "(stockham 45 dit [5 3 3]))",
                          "stockham 143 dif [13 11]"}) {
        const tree t = T(s);
        const plan_size size = general_size(t, false);
        builder_limits limits;
        limits.ops = size.ops;
        limits.work_elems = size.work_elems;
        limits.blob_bytes = size.blob_bytes;
        EXPECT_EQ(size_of(emit_general(t, false, false, limits)), size);
        builder_limits less = limits;
        --less.ops;
        EXPECT_EQ(limit_of([&] { emit_general(t, false, false, less); }), v1_limit::ops);
        less = limits;
        --less.work_elems;
        EXPECT_EQ(limit_of([&] { emit_general(t, false, false, less); }), v1_limit::work_elems);
        less = limits;
        --less.blob_bytes;
        EXPECT_EQ(limit_of([&] { emit_general(t, false, false, less); }), v1_limit::blob_bytes);
        for (const v1_limit limit : kCapOrder) {
            plan_caps caps{size};
            EXPECT_EQ(first_over(size, caps), std::nullopt);
            --field(caps.max, limit);
            EXPECT_EQ(first_over(size, caps), limit);
        }
    }
}

// f(0) is the codelet of 3 and f(d) is Rader 3 (b), M = 3, over f(d - 1) twice: 2*f + 7 ops, so
// 8 * 2^d - 7, and f(9) has 4089. Seven adapters, one COPY each, make 4096.
TEST(Compose, TheOpCap)
{
    tree t = codelet_node(3);
    for (int d = 0; d < 9; ++d) {
        t = rader_b_node(3, 3, t, t);
    }
    EXPECT_EQ(general_size(t, false).ops, 4089u);
    for (int i = 0; i < 7; ++i) {
        t = adapter_node(adapter_kind::to_scratch, t);
    }
    EXPECT_EQ(general_size(t, false).ops, 4096u);
    EXPECT_EQ(disagreement(with_kernel_depths(t), false, false), "");
    prereg::require_non_test(3);
    const test::loaded_plan lp(format::serialize(lower(t, false, false)));
    EXPECT_LE(max_error(lp, reference_set(3), false),
              ref::error_bound(accuracy_depth(with_kernel_depths(t))));

    const tree over = adapter_node(adapter_kind::to_scratch, t);
    EXPECT_EQ(general_size(over, false).ops, 4097u);
    expect_refused(over, false, v1_limit::ops);
    expect_refused(over, true, v1_limit::ops);
    EXPECT_EQ(limit_of([&] { emit_general(over, false, false); }), v1_limit::ops);
}

// Nested Bluestein blocks whose convolution lengths all differ bring three tables or more each.
// From n = 2, four levels deep: a block takes the smallest M it may as a first transform and the
// next one as a second, and each of its leaves is one op; then, of the 16 leaves in order, the
// first `more` become blocks on their smallest M.
tree bluestein_thicket(std::uint64_t n, unsigned depth, unsigned which, unsigned &more)
{
    const std::vector<std::uint64_t> all = smooth_m(2 * n - 1);
    if (depth == 0) {
        if (more == 0) {
            return leaf_of(n);
        }
        --more;
        return bluestein_node(n, all[0], base(all[0]), base(all[0]));
    }
    const std::uint64_t M = all[which % all.size()];
    const tree first = bluestein_thicket(M, depth - 1, 0, more);
    const tree second = bluestein_thicket(M, depth - 1, 1, more);
    return bluestein_node(n, M, first, second);
}

TEST(Compose, TheTableCap)
{
    unsigned more = 13;
    const tree t = with_kernel_depths(bluestein_thicket(2, 4, 0, more));
    prereg::require_non_test(2);
    EXPECT_EQ(general_size(t, false).tables, 64u);
    EXPECT_EQ(disagreement(t, false, false), "");
    const test::loaded_plan lp(format::serialize(lower(t, false, false)));
    EXPECT_LE(max_error(lp, reference_set(2), false), ref::error_bound(accuracy_depth(t)));

    // Pass 2 of a split over it has twiddles of its own, the 65th table.
    prereg::require_non_test(4);
    const tree over = stockham_node({2, 2}, split_order::dit, t);
    EXPECT_EQ(general_size(over, false).tables, 65u);
    expect_refused(over, false, v1_limit::tables);
    EXPECT_EQ(limit_of([&] { emit_general(over, false, false); }), v1_limit::tables);
}

// The other caps, on trees too large to emit here: lowerable() and lower() only, which compute no
// table for a tree that is refused. Each pair is as near to both sides of the cap as the lengths
// allow.
TEST(Compose, TheWorkAndByteCaps)
{
    const auto blue = [](std::uint64_t n, std::uint64_t M, const std::vector<unsigned> &radices) {
        const tree s = stockham_node(radices, split_order::dit);
        EXPECT_EQ(s.n, M);
        return bluestein_node(n, M, s, s);
    };
    // Work elements. Two buffers of V*M elements with V = 64: 2 * 64 * 2^21 = 2^28, the cap; then
    // M = 2099520 = 2^6 * 3^8 * 5, the next 7-smooth length.
    const std::vector<unsigned> eights(7, 8);
    const tree at = gt_node(gt_variant::scratch, {direct_node(64), blue(1048575, 2097152, eights)});
    prereg::require_non_test(at.n);
    EXPECT_EQ(general_size(at, false).work_elems, 268435456u);
    EXPECT_TRUE(lowerable(at, false));
    const tree over =
        gt_node(gt_variant::scratch,
                {direct_node(64), blue(1048577, 2099520, {16, 4, 3, 3, 3, 3, 3, 3, 3, 3, 5})});
    prereg::require_non_test(over.n);
    EXPECT_EQ(general_size(over, false).work_elems, 268738560u);
    expect_refused(over, false, v1_limit::work_elems);

    // W. The passes of 64 are GENERIC ops of 64 elements of work per point, and M is 2^20.
    const tree b = blue(524287, 1048576, {64, 64, 64, 4});
    const tree light = gt_node(gt_variant::scratch, {direct_node(39), b});
    prereg::require_non_test(light.n);
    EXPECT_EQ(general_size(light, false).work, 16848517608u);
    EXPECT_TRUE(lowerable(light, false));
    const tree heavy = gt_node(gt_variant::scratch, {direct_node(41), b});
    prereg::require_non_test(heavy.n);
    EXPECT_EQ(general_size(heavy, false).work, 17755535686u); // 2^34 = 17179869184
    expect_refused(heavy, false, v1_limit::work);

    // Placement: seven stages alternate between OUT and one scratch buffer, OUT last. IN_PLACE, the
    // first reads its input in OUT, so it cannot write there, and a second buffer makes up the odd
    // number. n is above 2^27.
    const tree wide = gt_of({16, 7, 5, 27, 13, 23, 31}, leaf_of);
    prereg::require_non_test(wide.n);
    EXPECT_EQ(wide.n, 140147280u);
    EXPECT_EQ(general_size(wide, false).work_elems, wide.n);
    EXPECT_EQ(general_size(wide, true).work_elems, 2 * wide.n);
    EXPECT_TRUE(lowerable(wide, false));
    expect_refused(wide, true, v1_limit::work_elems);

    // The blob: a whole Stockham plan, whose entry point has the size model of its own.
    std::vector<unsigned> r(7, 16);
    r.back() = 4;
    const tree small = stockham_node(r, split_order::dit); // 2^26
    prereg::require_non_test(small.n);
    EXPECT_TRUE(named(small));
    EXPECT_TRUE(lowerable(small, false));
    r.back() = 8;
    const tree large = stockham_node(r, split_order::dit); // 2^27
    prereg::require_non_test(large.n);
    expect_refused(large, false, v1_limit::blob_bytes);
}

// ---- Index maps ---------------------------------------------------------------------------------

// Good-Thomas over three and four factors, each one op: k ops, the gather is the map
// j = sum j_i * n/n_i mod n and the scatter the CRT, both against plain loops over the digits
// (good-thomas.md section 1 for two factors; composition.md section 4 for k). The strides between
// the two are the accuracy cases' business.
TEST(Compose, ManyFactorGoodThomasMaps)
{
    failure_list failures;
    std::size_t plans = 0;
    const auto check = [&](const std::vector<std::uint64_t> &f) {
        const tree t = gt_of(f, leaf_of);
        const std::uint64_t n = t.n;
        const std::size_t k = f.size();
        ++plans;
        const std::string why = what_of([&] {
            const auto need = [](bool ok, const char *what) {
                if (!ok) {
                    throw std::runtime_error(what);
                }
            };
            const format::plan p = lower(t, false, plans % 2 == 0);
            need(p.ops.size() == k, "not one op per factor");
            for (std::size_t i = 0; i < k; ++i) {
                need(p.ops[i].opcode == format::kOpDft && p.ops[i].radix == f[i],
                     "the factors are not transformed in order");
            }
            need(p.ops.front().src.kind == format::kSlotIndexed &&
                     p.ops.back().dst.kind == format::kSlotIndexed,
                 "no gather or no scatter");
            const format::table &g = p.tables.at(p.ops.front().src.index);
            const format::table &s = p.tables.at(p.ops.back().dst.index);
            need(g.entries.size() == n && s.entries.size() == n && s.flags == format::kTabPerm,
                 "a map of another length, or a scatter that is not PERM");
            std::vector<std::uint64_t> d(k, 0); // the digits, last one fastest for the gather
            for (std::uint64_t i = 0; i < n; ++i) {
                std::uint64_t j = 0;
                std::uint64_t at = 0; // the scatter's position: first digit fastest
                std::uint64_t stride = 1;
                for (std::size_t m = 0; m < k; ++m) {
                    j += d[m] * (n / f[m]);
                    at += d[m] * stride;
                    stride *= f[m];
                }
                need(g.entries[i] == j % n, "the gather is not sum j_i * n/n_i mod n");
                for (std::size_t m = 0; m < k; ++m) {
                    need(s.entries[at] % f[m] == d[m], "the scatter is not the CRT");
                }
                for (std::size_t m = k; m-- > 0;) {
                    if (++d[m] < f[m]) {
                        break;
                    }
                    d[m] = 0;
                }
            }
        });
        if (!why.empty()) {
            failures.add(to_text(t) + ": " + why);
        }
    };
    for (const std::uint64_t n : non_test_lengths(2, 4096)) {
        std::vector<std::uint64_t> f = prime_powers(n);
        if (f.size() < 3 || f.back() > 64 || *std::max_element(f.begin(), f.end()) > 64) {
            continue;
        }
        check(f);
        std::rotate(f.begin(), f.begin() + 1, f.end());
        check(f);
        if (f.size() == 4 && f[0] * f[3] <= 64) {
            check({f[1], f[0] * f[3], f[2]});
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    EXPECT_EQ(plans, 2176u);
}

// ---- Negative controls --------------------------------------------------------------------------

// The loader's rules and the error checks reject a composed plan with one thing wrong. Op numbers
// are those of composition.md's worked examples.
TEST(Compose, NegativeControls)
{
    struct base_plan {
        explicit base_plan(const char *s)
            : t(T(s)), p(lower(t, false, false)), ref(t.n),
              bound(ref::error_bound(accuracy_depth(t)))
        {
        }
        tree t;
        format::plan p;
        reference_set ref;
        double bound;
    };
    const base_plan gt_rader("gt 804 scratch (direct 12) (rader 67 a M=66 "
                             "(stockham 66 dit [11 3 2]) (stockham 66 dit [11 3 2]))");
    const base_plan dif_rader("stockham 268 dif [4 67] (rader 67 a M=66 "
                              "(stockham 66 dit [11 3 2]) (stockham 66 dit [11 3 2]))");
    const base_plan gt_bluestein("gt 92 scratch (codelet 4) (bluestein 23 M=45 "
                                 "(stockham 45 dit [5 3 3]) (stockham 45 dit [5 3 3]))");
    const base_plan three("gt 165 scratch (codelet 3) (codelet 5) (direct 11)");
    const base_plan generic("stockham 143 dit [13 11]");

    const auto drop = [](std::size_t i, unsigned opcode) {
        return [i, opcode](format::plan &p) {
            ASSERT_EQ(p.ops.at(i).opcode, opcode);
            p.ops.erase(p.ops.begin() + static_cast<std::ptrdiff_t>(i));
        };
    };
    const auto swap_entries = [](format::table &t, std::size_t i, std::size_t j) {
        ASSERT_NE(t.entries.at(i), t.entries.at(j));
        std::swap(t.entries[i], t.entries[j]);
    };
    const auto conjugate = [](format::table &t) {
        for (double &v : t.im) {
            v = -v;
        }
    };
    struct mutant {
        fcp_status rule; // FCP_OK: it loads, and is wrong
        const char *name;
        const base_plan *from;
        std::function<void(format::plan &)> edit;
    };
    const std::vector<mutant> mutants = {
        {FCP_E_D2_SCATTER, "804: the scatter not PERM", &gt_rader,
         [](format::plan &p) { p.tables.at(p.ops.back().dst.index).flags = 0; }},
        {FCP_OK, "804: two entries of the block's gather swapped", &gt_rader,
         [&](format::plan &p) { swap_entries(p.tables.at(p.ops.at(2).src.index), 20, 300); }},
        {FCP_OK, "804: two entries of the scatter swapped", &gt_rader,
         [&](format::plan &p) { swap_entries(p.tables.at(p.ops.back().dst.index), 20, 300); }},
        {FCP_OK, "804: the copy of the x_0 over D dropped", &gt_rader, drop(10, format::kOpCopy)},
        {FCP_E_I1_UNINIT, "804: the A_0 + x_0 cells written over the x_0", &gt_rader,
         [](format::plan &p) { p.ops.at(5).dst.off = 0; }},
        {FCP_OK, "804: one set of cells for the x_0 and the A_0", &gt_rader,
         [](format::plan &p) {
             p.ops.at(5).dst.off = 0;
             p.ops.at(10).src.off = 0;
         }},
        {FCP_OK, "804: the kernel's CMUL dropped", &gt_rader, drop(6, format::kOpCmul)},
        {FCP_E_O3_BOUNDS, "804: the second scratch one element short", &gt_rader,
         [](format::plan &p) { --p.buffers.at(4).len; }},
        {FCP_OK, "268: the outer twiddles conjugated", &dif_rader,
         [&](format::plan &p) { conjugate(p.tables.at(p.ops.at(0).aux.target)); }},
        {FCP_OK, "268: the inner twiddles conjugated", &dif_rader,
         [&](format::plan &p) { conjugate(p.tables.at(p.ops.at(3).aux.target)); }},
        {FCP_E_I1_UNINIT, "92: the ZERO of the padding dropped", &gt_bluestein,
         drop(2, format::kOpZero)},
        {FCP_OK, "92: the second transform read in order, not reversed", &gt_bluestein,
         [](format::plan &p) {
             std::vector<std::uint32_t> &e = p.tables.at(p.ops.back().src.index).entries;
             std::iota(e.begin(), e.end(), 0u);
         }},
        {FCP_OK, "92: the output chirp dropped", &gt_bluestein,
         [](format::plan &p) {
             p.ops.back().opcode = format::kOpCopy;
             p.ops.back().aux = {};
         }},
        {FCP_OK, "165: the second stage's SRC strides swapped", &three,
         [](format::plan &p) {
             std::swap(p.ops.at(1).src.strides[0], p.ops.at(1).src.strides[1]);
         }},
        {FCP_E_D3_DST_TARGET, "165: the second stage writing IN", &three,
         [](format::plan &p) { p.ops.at(1).dst.target = format::kInId; }},
        {FCP_E_A1_ALIAS, "165: the second stage writing over its input", &three,
         [](format::plan &p) { p.ops.at(1).dst.target = p.ops.at(1).src.target; }},
        {FCP_OK, "165: the last stage dropped, OUT full since the first", &three,
         drop(2, format::kOpDft)},
        {FCP_OK, "143: the twiddle CMUL dropped", &generic, drop(1, format::kOpCmul)},
    };
    const auto error_of = [](const base_plan &b, const test::loaded_plan &lp) {
        return max_error(lp, b.ref, false);
    };
    for (const base_plan *b : {&gt_rader, &dif_rader, &gt_bluestein, &three, &generic}) {
        const test::loaded_plan lp(format::serialize(b->p)); // the null control
        ASSERT_EQ(lp.status(), FCP_OK) << to_text(b->t);
        EXPECT_LE(error_of(*b, lp), b->bound) << to_text(b->t);
    }
    for (const mutant &m : mutants) {
        format::plan p = m.from->p;
        m.edit(p);
        const test::loaded_plan lp(format::serialize(p));
        EXPECT_EQ(lp.status(), m.rule) << m.name << ": " << fcp_status_name(lp.status())
                                       << ", want " << fcp_status_name(m.rule);
        if (lp.status() == FCP_OK && m.rule == FCP_OK) {
            EXPECT_GT(error_of(*m.from, lp), 1e-3) << m.name;
        }
    }

    // The comparison of sizes: one table more than the tree's, which the core accepts.
    format::plan more = three.p;
    more.tables.push_back(more.tables.back());
    const std::vector<std::uint8_t> blob = format::serialize(more);
    const test::loaded_plan lp(blob);
    ASSERT_EQ(lp.status(), FCP_OK);
    EXPECT_NE(loaded_size(more, blob, lp), general_size(three.t, false));
    EXPECT_EQ(loaded_size(three.p, format::serialize(three.p),
                          test::loaded_plan(format::serialize(three.p))),
              general_size(three.t, false));
}

// ---- Every N ------------------------------------------------------------------------------------

// One canonical tree per family, for each family n has: 0, Cooley-Tukey as DIT, over the pass list
// of M1 where that has more than one pass, else the prime factors; 1, Good-Thomas by prime powers;
// 2 and 3, Rader with form (a) or (b) all the way down, (b) at the smallest M; 4, Bluestein at the
// smallest M.
constexpr unsigned kFamilies = 5;

std::optional<tree> canonical(std::uint64_t n, unsigned family)
{
    const bool prime = is_prime(n);
    switch (family) {
    case 0: {
        std::vector<std::uint64_t> r = radices_of(dit_passes(n));
        if (r.size() < 2) {
            r = factor(n);
        }
        return prime ? std::nullopt : std::optional(split_of(r, split_order::dit, base));
    }
    case 1: {
        const std::vector<std::uint64_t> f = prime_powers(n);
        return f.size() < 2 ? std::nullopt : std::optional(gt_of(f, base));
    }
    case 2:
    case 3: {
        rader_options o;
        o.form = o.child = family == 2 ? rader_form::a : rader_form::b;
        return prime && n > 2 ? std::optional(rader_tree(n, o)) : std::nullopt;
    }
    default:
        return bluestein_tree(n, {});
    }
}

// docs/prereg.md section 2 (deviation 1): the cases of this section take every N up to 4096, test
// lengths included, and plan and load only. Nothing in them runs a plan, takes one length or prints
// per length.

// What the baselines rest on (composition.md section 7): v1 holds every family at every N.
TEST(Compose, EveryNTo4096IsLowerableInEveryFamily)
{
    std::size_t unlowered = 0;
    std::array<std::size_t, kFamilies> count{};
    for (std::uint64_t n = 2; n <= 4096; ++n) {
        for (unsigned family = 0; family < kFamilies; ++family) {
            if (const std::optional<tree> t = canonical(n, family)) {
                ++count[family];
                unlowered += lowerable(*t, false) && lowerable(*t, true) ? 0 : 1;
            }
        }
    }
    EXPECT_EQ(unlowered, 0u);
    // Composite N; those of at least two primes; odd primes, twice; all.
    EXPECT_EQ(count, (std::array<std::size_t, kFamilies>{3531, 3491, 563, 563, 4095}));
}

// Plans and loads the trees of [lo, hi]: all of them, or one family per N in rotation.
void every_n(std::uint64_t lo, std::uint64_t hi, bool all, std::size_t trees)
{
    failure_list failures;
    std::size_t count = 0;
    std::size_t turn = 0;
    const auto check = [&](const tree &family) {
        const tree t = with_kernel_depths(family);
        const bool inverse = count % 2 == 1;
        const bool in_place = count % 4 >= 2;
        ++count;
        const std::string why = what_of([&] {
            const format::plan p = lower(t, inverse, in_place);
            validate(t, p, inverse, in_place);
            const std::string load =
                load_error(test::loaded_plan(format::serialize(p)), t.n, inverse, in_place);
            if (!load.empty()) {
                throw std::runtime_error(load);
            }
        });
        if (!why.empty()) {
            failures.add(name_of(t, inverse, in_place) + ": " + why);
        }
    };
    for (std::uint64_t n = lo; n <= hi; ++n) {
        std::vector<tree> of_n;
        for (unsigned family = 0; family < kFamilies; ++family) {
            if (std::optional<tree> t = canonical(n, family)) {
                of_n.push_back(std::move(*t));
            }
        }
        if (all) {
            std::for_each(of_n.begin(), of_n.end(), check);
        } else {
            check(of_n[turn++ % of_n.size()]);
        }
    }
    EXPECT_EQ(failures.count(), 0u) << failures.text();
    EXPECT_EQ(count, trees);
}

TEST(Compose, EveryNTo4096PlansAndLoadsPart1)
{
    every_n(2, 1024, true, 3041);
}

TEST(Compose, EveryNTo4096PlansAndLoadsPart2)
{
    every_n(1025, 2048, false, 1024);
}

TEST(Compose, EveryNTo4096PlansAndLoadsPart3)
{
    every_n(2049, 2560, false, 512);
}

TEST(Compose, EveryNTo4096PlansAndLoadsPart4)
{
    every_n(2561, 3072, false, 512);
}

TEST(Compose, EveryNTo4096PlansAndLoadsPart5)
{
    every_n(3073, 3584, false, 512);
}

TEST(Compose, EveryNTo4096PlansAndLoadsPart6)
{
    every_n(3585, 4096, false, 512);
}

} // namespace
