// M4's cost model (docs/planners/b2.md): the features, the pieces the DP costs, the root's entry
// points, B2, B2⁻, B1′-fit and fcp explain.
//
// docs/prereg.md section 2: no fitted planner runs on a test length before step 1, Stage A priors
// and prototypes included. Every length here is a train length or unlisted, and each passes
// require_non_test before anything plans it.
#include "b2.hpp"
#include "builder.hpp"
#include "candidates.hpp"
#include "compose_size.hpp"
#include "explain.hpp"
#include "features.hpp"
#include "node_ops.hpp"
#include "prereg_lengths.hpp"

#include "fcp/planner/compose.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/numtheory.hpp"
#include "fcp/planner/rader.hpp"
#include "fcp/planner/tree.hpp"
#include "fcp/planner/validate.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::planner;
using namespace fcp::planner::model;

std::vector<std::uint64_t> train(std::uint64_t lo, std::uint64_t hi, std::size_t every = 1)
{
    std::vector<std::uint64_t> out;
    const std::vector<std::uint64_t> all = prereg::lengths_in(lo, hi, prereg::split::train);
    for (std::size_t i = 0; i < all.size(); i += every) {
        prereg::require_non_test(all[i]);
        out.push_back(all[i]);
    }
    return out;
}

// A θ with about 15% of its coefficients 0 and the rest spread over e^-2 to e^2.
theta random_theta(std::uint64_t seed)
{
    std::mt19937_64 rng(seed);
    std::uniform_real_distribution<double> u(0.0, 1.0);
    theta t{};
    for (double &v : t) {
        v = u(rng) < 0.15 ? 0.0 : std::exp(4 * u(rng) - 2);
    }
    return t;
}

bool fixed_radix(std::uint64_t n)
{
    return n <= kRadixMax && is_fixed_radix(static_cast<unsigned>(n));
}

cost_t plan_cost(const fixed_theta &q, const format::plan &p)
{
    return cost(q, features_of(shapes_of(p), feature_params{}));
}

std::vector<std::uint64_t> primes_of(std::uint64_t n)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t p = 2; p * p <= n; ++p) {
        if (n % p == 0) {
            out.push_back(p);
            while (n % p == 0) {
                n /= p;
            }
        }
    }
    if (n > 1) {
        out.push_back(n);
    }
    return out;
}

// Random trees. With `grammar` they keep to the trees B2 searches (docs/planners/b2.md section 4):
// a split's pass is no split, and a Good-Thomas factor no Good-Thomas node. Without it, any tree.
class tree_gen {
  public:
    tree_gen(std::uint64_t seed, bool grammar) : rng_(seed), grammar_(grammar) {}

    tree any(std::uint64_t n)
    {
        return gen(n, role::any, 0, false);
    }

  private:
    enum class role { any, pass, factor };

    bool coin(double p)
    {
        return std::uniform_real_distribution<double>(0, 1)(rng_) < p;
    }
    template <class T> T pick(const std::vector<T> &v)
    {
        if (v.empty()) {
            throw std::logic_error("tree_gen: nothing to pick from");
        }
        return v[rng_() % v.size()];
    }

    // A tree exists for r in a pass's place.
    static bool passable(std::uint64_t r)
    {
        return r <= kRadixMax || primes_of(r).size() >= 2 || is_prime(r) || offers_padded(r);
    }

    tree gen(std::uint64_t n, role r, int depth, bool in_adapter)
    {
        const std::vector<std::uint64_t> ps = primes_of(n);
        const bool prime = ps.size() == 1 && ps[0] == n;
        const bool pass = grammar_ && r == role::pass;
        const bool factor = grammar_ && r == role::factor;
        std::vector<int> opts;
        if (n <= kRadixMax) {
            opts.insert(opts.end(), {0, 0});
        }
        if (fixed_radix(n)) {
            opts.insert(opts.end(), {1, 1});
        }
        if (!prime && !pass && depth < 4) {
            opts.insert(opts.end(), {2, 2, 2});
        }
        if (ps.size() >= 2 && !factor && depth < 4) {
            opts.insert(opts.end(), {3, 3});
        }
        if (prime && n > 2 && depth < 3) {
            opts.push_back(4);
        }
        if (offers_padded(n) && depth < 2 && n < 3000 &&
            !convolution_lengths(candidate::bluestein, n).empty()) {
            opts.push_back(5);
        }
        if (!in_adapter && depth > 0 && depth < 3 && coin(0.1)) {
            opts.push_back(6);
        }
        if (opts.empty()) { // deep down, above 64: the node that n can still take
            opts.push_back(prime ? 4 : (!pass ? 2 : 3));
        }
        switch (pick(opts)) {
        case 0:
            return direct_node(n);
        case 1:
            return codelet_node(n);
        case 2:
            return split(n, depth);
        case 3:
            return good_thomas(n, ps, depth);
        case 4:
            return rader(n, depth);
        case 5: {
            const std::uint64_t M = pick(convolution_lengths(candidate::bluestein, n));
            return bluestein_node(n, M, gen(M, role::any, depth + 1, false),
                                  gen(M, role::any, depth + 1, false));
        }
        default:
            return adapter_node(coin(0.5) ? adapter_kind::to_scratch
                                          : adapter_kind::in_place_by_copy,
                                gen(n, r, depth + 1, true));
        }
    }

    tree split(std::uint64_t n, int depth)
    {
        std::vector<unsigned> rs;
        for (int attempt = 0; attempt < 10; ++attempt) {
            rs.clear();
            std::uint64_t rest = n;
            const int k = 2 + static_cast<int>(rng_() % 3);
            for (int i = 0; i + 1 < k && rest > 1; ++i) {
                const std::vector<std::uint64_t> ds = proper_divisors(rest);
                if (ds.empty()) {
                    break;
                }
                const std::uint64_t d = pick(ds);
                rs.push_back(static_cast<unsigned>(d));
                rest /= d;
            }
            rs.push_back(static_cast<unsigned>(rest));
            if (rs.size() >= 2 && std::all_of(rs.begin(), rs.end(), passable)) {
                break;
            }
            rs.clear();
        }
        if (rs.empty()) { // the prime factors, each passable
            for (std::uint64_t rest = n; rest > 1;) {
                const std::uint64_t p = primes_of(rest)[0];
                rs.push_back(static_cast<unsigned>(p));
                rest /= p;
            }
        }
        std::shuffle(rs.begin(), rs.end(), rng_);
        std::vector<tree> passes;
        for (const unsigned r : rs) {
            if (r <= kRadixMax && (coin(0.6) || depth > 3)) {
                passes.push_back(fixed_radix(r) ? codelet_node(r) : direct_node(r));
            } else {
                passes.push_back(gen(r, role::pass, depth + 1, false));
            }
        }
        return stockham_passes_node(std::move(rs), coin(0.5) ? split_order::dit : split_order::dif,
                                    std::move(passes));
    }

    tree good_thomas(std::uint64_t n, const std::vector<std::uint64_t> &ps, int depth)
    {
        std::vector<std::uint64_t> pp;
        std::uint64_t r = n;
        for (const std::uint64_t p : ps) {
            std::uint64_t q = 1;
            while (r % p == 0) {
                r /= p;
                q *= p;
            }
            pp.push_back(q);
        }
        std::shuffle(pp.begin(), pp.end(), rng_);
        const std::size_t k = 2 + rng_() % (pp.size() - 1);
        std::vector<std::uint64_t> f(k, 1);
        for (std::size_t i = 0; i < pp.size(); ++i) {
            f[i < k ? i : rng_() % k] *= pp[i];
        }
        std::vector<tree> children;
        for (const std::uint64_t ni : f) {
            children.push_back(gen(ni, role::factor, depth + 1, false));
        }
        return gt_node(gt_variant::scratch, std::move(children));
    }

    tree rader(std::uint64_t n, int depth)
    {
        std::vector<std::uint64_t> ms{n - 1};
        const bool padded = offers_padded(n) && coin(0.5) &&
                            !convolution_lengths(candidate::rader_padded, n).empty();
        if (padded) {
            ms = convolution_lengths(candidate::rader_padded, n);
        }
        const std::uint64_t M = pick(ms);
        tree a = gen(M, role::any, depth + 1, false);
        tree b = gen(M, role::any, depth + 1, false);
        const bool fuse = can_fuse(b) && coin(0.5);
        return padded ? rader_b_node(n, M, std::move(a), std::move(b), std::nullopt, fuse)
                      : rader_a_node(n, std::move(a), std::move(b), std::nullopt, fuse);
    }

    std::mt19937_64 rng_;
    bool grammar_;
};

// ---- The coefficient list -----------------------------------------------------------------------

TEST(ModelFeatures, CoefficientListHasGroupsAndB1primeFitsKeep)
{
    ASSERT_EQ(features().size(), kFeatures);
    const std::set<std::string_view> groups{"codelet",     "generic", "glue",
                                            "dispatch",    "memory",  "loop",
                                            "re-indexing", "stride",  "twiddle"};
    std::set<std::string_view> names;
    for (std::size_t f = 0; f < kFeatures; ++f) {
        const feature_info &i = features()[f];
        EXPECT_TRUE(names.insert(i.name).second) << i.name;
        EXPECT_EQ(groups.count(i.group), 1u) << i.name;
        // B1′-fit keeps the arithmetic and the dispatch per op, nothing else (docs/prereg.md §5).
        const bool kept =
            i.group == "codelet" || i.group == "generic" || i.group == "glue" || i.name == "op";
        EXPECT_EQ(i.b1prime_fit, kept) << i.name;
    }
    for (const unsigned r : kRadices) {
        for (unsigned kind = 0; kind < 3; ++kind) {
            const std::string_view name = features()[codelet_feature(r, kind)].name;
            EXPECT_EQ(name.substr(0, 3 + std::to_string(r).size()), "k.r" + std::to_string(r));
        }
    }
}

// ---- The pieces against the emitter
// ---------------------------------------------------------------

// What the DP adds up for a tree is what emit_general writes: the same op shapes in the same
// order, at every place in the tree. Random trees, not only the grammar's.
TEST(ModelPieces, GeneralShapesAreTheEmittersOps)
{
    tree_gen g(987654321, false);
    std::size_t compared = 0;
    for (const std::uint64_t n : train(2, 3000)) {
        for (int i = 0; i < 6; ++i) {
            const tree t = g.any(n);
            try {
                validate_tree(t);
            } catch (const std::exception &) {
                continue;
            }
            for (const bool ip : {false, true}) {
                format::plan p;
                try {
                    p = emit_general(t, false, ip);
                } catch (const unlowerable &) {
                    continue;
                }
                ASSERT_EQ(general_shapes(t, ip), shapes_of(p))
                    << "n = " << n << (ip ? " in place: " : ": ") << to_text(t);
                ++compared;
            }
        }
    }
    EXPECT_GT(compared, 500u);
}

// M1's passes, as the root's DP over stockham trees costs them, are stockham()'s ops.
TEST(ModelPieces, M1PassesAreStockhamsOps)
{
    std::size_t compared = 0;
    for (const std::uint64_t n : train(4, 4096)) {
        // Every ordered factorisation into fixed radices, up to 4 passes.
        std::vector<std::vector<unsigned>> all;
        std::vector<unsigned> cur;
        const auto walk = [&](auto &&self, std::uint64_t rest) -> void {
            if (rest == 1) {
                if (cur.size() >= 2) {
                    all.push_back(cur);
                }
                return;
            }
            if (cur.size() == 4) {
                return;
            }
            for (const unsigned r : kRadices) {
                if (rest % r == 0) {
                    cur.push_back(r);
                    self(self, rest / r);
                    cur.pop_back();
                }
            }
        };
        walk(walk, n);
        for (const std::vector<unsigned> &rs : all) {
            for (const split_order order : {split_order::dit, split_order::dif}) {
                for (const bool ip : {false, true}) {
                    const tree t = stockham_tree(n, rs, order, false);
                    if (!named(t)) {
                        continue;
                    }
                    shape_list want = shapes_of(lower(t, false, ip));
                    shape_list got;
                    std::uint64_t l = 1;
                    const std::size_t k = rs.size();
                    for (std::size_t i = 0; i < k; ++i) {
                        const bool free_pass = order == split_order::dit ? i == 0 : i + 1 == k;
                        const m1_kind kind = free_pass ? m1_kind::plain : m1_kind::twiddled;
                        const bool on_out = ip && i + 1 == k && k % 2 == 1;
                        m1_pass(rs[i], l, n / (l * rs[i]), order, kind, on_out, got);
                        l *= rs[i];
                    }
                    ASSERT_EQ(got, want)
                        << "n = " << n << " " << to_text(t) << (ip ? " in place" : "");
                    ++compared;
                }
            }
        }
    }
    EXPECT_GT(compared, 200u);
}

// ---- The root's entry points (docs/planners/b2.md section 5) -----------------------------------

std::map<std::string, long> as_multiset(const shape_list &s)
{
    std::map<std::string, long> m;
    for (const op_shape &x : s) {
        std::ostringstream k;
        const format::op &o = x.op;
        k << int(o.opcode) << ' ' << int(o.radix) << ' ' << int(o.op_flags) << ' ' << int(o.ndims);
        for (unsigned d = 0; d < 4; ++d) {
            k << ' ' << o.counts[d];
        }
        for (const format::slot *sl : {&o.dst, &o.src, &o.aux}) {
            k << " | " << int(sl->kind) << ' ' << sl->inner;
            for (unsigned d = 0; d < 4; ++d) {
                k << ' ' << sl->strides[d];
            }
        }
        k << " | " << x.same_slot << ' ' << x.trivial;
        ++m[k.str()];
    }
    return m;
}

// rader()'s plan costs at least what the general plan's ops other than COPY cost, under every θ
// >= 0: its features are at least theirs, one by one. named_rader_best skips a tree on that bound.
TEST(ModelRoot, RaderEntryCostsAtLeastTheGeneralOpsOtherThanCopy)
{
    std::size_t compared = 0;
    for (const std::uint64_t q : train(3, 3000)) {
        if (!is_prime(q)) {
            continue;
        }
        std::vector<rader_options> opts;
        for (const bool fuse : {false, true}) {
            for (const rader_form child : {rader_form::a, rader_form::b}) {
                rader_options o;
                o.fuse = fuse;
                o.child = child;
                opts.push_back(o);
            }
        }
        for (const std::uint64_t M : convolution_lengths(candidate::rader_padded, q)) {
            for (const bool fuse : {false, true}) {
                rader_options o;
                o.form = rader_form::b;
                o.m = M;
                o.fuse = fuse;
                opts.push_back(o);
            }
        }
        for (const rader_options &o : opts) {
            tree t;
            try {
                t = rader_tree(q, o);
            } catch (const std::exception &) {
                continue;
            }
            for (const bool ip : {false, true}) {
                format::plan p;
                try {
                    p = lower(t, false, ip);
                } catch (const unlowerable &) {
                    continue;
                }
                shape_list floor;
                for (const op_shape &x : general_shapes(t, ip)) {
                    if (x.op.opcode != format::kOpCopy) {
                        floor.push_back(x);
                    }
                }
                const fvec entry = features_of(shapes_of(p), feature_params{});
                const fvec bound = features_of(floor, feature_params{});
                for (std::size_t f = 0; f < kFeatures; ++f) {
                    ASSERT_GE(entry[f], bound[f]) << features()[f].name << ", " << to_text(t);
                }
                ++compared;
            }
        }
    }
    EXPECT_GT(compared, 100u);
}

// The root takes Bluestein trees and leaves through the general categories: their entry points
// write the general emitter's ops.
TEST(ModelRoot, BluesteinAndLeafEntriesAreTheGeneralPlan)
{
    tree_gen g(12345, true);
    std::size_t compared = 0;
    for (const std::uint64_t n : train(2, 3000)) {
        std::vector<tree> ts;
        if (n <= kRadixMax) {
            ts.push_back(direct_node(n));
        }
        if (fixed_radix(n)) {
            ts.push_back(codelet_node(n));
        }
        if (offers_padded(n)) {
            for (const std::uint64_t M : convolution_lengths(candidate::bluestein, n)) {
                ts.push_back(bluestein_node(n, M, g.any(M), g.any(M)));
            }
        }
        for (const tree &t : ts) {
            for (const bool ip : {false, true}) {
                format::plan p;
                try {
                    p = lower(with_kernel_depths(t), false, ip);
                } catch (const unlowerable &) {
                    continue;
                }
                ASSERT_EQ(as_multiset(shapes_of(p)), as_multiset(general_shapes(t, ip)))
                    << to_text(t) << (ip ? " in place" : "");
                ++compared;
            }
        }
    }
    EXPECT_GT(compared, 100u);
}

// ---- Fixed point --------------------------------------------------------------------------------

TEST(ModelB2, FixedThetaIsExactAndScalesWithItsExponent)
{
    const theta t = random_theta(7);
    const fixed_theta q = to_fixed(t);
    const std::uint64_t top = *std::max_element(q.q.begin(), q.q.end());
    EXPECT_LE(top, std::uint64_t{1} << 52);
    EXPECT_GT(top, std::uint64_t{1} << 51);
    for (std::size_t f = 0; f < kFeatures; ++f) {
        EXPECT_NEAR(std::ldexp(static_cast<double>(q.q[f]), q.exp), t[f], 1e-12 * t[f] + 1e-300);
    }
    theta twice = t;
    for (double &v : twice) {
        v *= 2;
    }
    const fixed_theta q2 = to_fixed(twice);
    EXPECT_EQ(q2.q, q.q);
    EXPECT_EQ(q2.exp, q.exp + 1);
    EXPECT_EQ(to_fixed(theta{}).exp, 0);
    theta negative = t;
    negative[3] = -1;
    EXPECT_THROW(to_fixed(negative), std::invalid_argument);
}

// ---- B2, B2⁻ and B1′-fit ----------------------------------------------------------------------

// The additivity check (b2 throws std::logic_error when it fails) in the modes `modes` of: 0 B2,
// 1 B2 in place, 2 B2⁻, 3 B1′-fit.
std::size_t check_additivity(const std::vector<std::uint64_t> &ns, std::uint64_t seed,
                             const std::vector<int> &modes)
{
    const theta t = random_theta(seed);
    std::size_t planned = 0;
    for (const std::uint64_t n : ns) {
        for (const int mode : modes) {
            try {
                b2_options o;
                o.state = mode == 2 ? dp_state::length : dp_state::context;
                const theta used = mode == 3 ? b1prime_fit_theta(t) : t;
                const b2_plan p =
                    mode == 3 ? b1prime_fit(n, used, false, false) : b2(n, t, false, mode == 1, o);
                EXPECT_EQ(cost(to_fixed(used), p.phi), p.cost);
                ++planned;
            } catch (const unlowerable &) {
                // no plan at n: the planner looks for no second best
            } catch (const std::exception &e) {
                ADD_FAILURE() << "n = " << n << ", mode " << mode << ": " << e.what();
            }
        }
    }
    return planned;
}

TEST(ModelB2, AdditivityHoldsInEveryMode)
{
    const std::vector<std::uint64_t> ns = train(2, 1000);
    std::size_t planned = 0;
    for (const std::uint64_t seed : {11u, 12u}) {
        planned += check_additivity(ns, seed, {0, 1, 2, 3});
    }
    EXPECT_GT(planned, 300u);
}

// Above 512 a pass's radix no longer fits a byte, and convolutions take M in the thousands.
TEST(ModelB2, AdditivityHoldsAtLongerLengths)
{
    EXPECT_GT(check_additivity(train(1000, 6000, 3), 11, {0, 2}), 15u);
}

// No tree of B2's search costs less than the minimum it reports, and B2⁻'s tree, which is one of
// them, does not either.
TEST(ModelB2, NoTreeOfItsSearchCostsLess)
{
    tree_gen g(424242, true);
    const fixed_theta q = to_fixed(random_theta(13));
    std::size_t compared = 0;
    for (const std::uint64_t n : train(2, 600)) {
        for (const bool ip : {false, true}) {
            const dp_tree best = b2_tree(n, q, ip);
            b2_options minus;
            minus.state = dp_state::length;
            EXPECT_GE(b2_tree(n, q, ip, minus).cost, best.cost) << n;
            for (int i = 0; i < 12; ++i) {
                const tree t = g.any(n);
                format::plan p;
                try {
                    validate_tree(t);
                    p = lower(with_kernel_depths(t), false, ip);
                } catch (const std::exception &) {
                    continue;
                }
                ASSERT_GE(plan_cost(q, p), best.cost)
                    << "n = " << n << (ip ? " in place: " : ": ") << to_text(t) << " beats "
                    << to_text(best.chosen);
                ++compared;
            }
        }
    }
    EXPECT_GT(compared, 1000u);
}

TEST(ModelB2, ScalingThetaKeepsTheTree)
{
    const theta t = random_theta(21);
    theta big = t;
    for (double &v : big) {
        v *= 1024;
    }
    for (const std::uint64_t n : train(2, 2000, 4)) {
        try {
            EXPECT_EQ(to_text(b2(n, t, false, false).chosen),
                      to_text(b2(n, big, false, false).chosen))
                << n;
        } catch (const unlowerable &) {
        }
    }
}

TEST(ModelB2, B1primeFitKeepsOnlyItsCoefficients)
{
    const theta t = random_theta(5);
    const theta kept = b1prime_fit_theta(t);
    for (std::size_t f = 0; f < kFeatures; ++f) {
        EXPECT_EQ(kept[f], features()[f].b1prime_fit ? t[f] : 0.0) << features()[f].name;
    }
    const std::uint64_t n = train(100, 200).at(0);
    theta bad = kept;
    for (std::size_t f = 0; f < kFeatures; ++f) {
        if (!features()[f].b1prime_fit) {
            bad[f] = 1;
            break;
        }
    }
    EXPECT_THROW(b1prime_fit(n, bad, false, false), std::invalid_argument);
    EXPECT_EQ(to_text(b1prime_fit(n, kept, false, false).chosen),
              to_text(b2(n, kept, false, false).chosen));
}

TEST(ModelB2, RefusesLengthsOutsideItsDomain)
{
    const fixed_theta q = to_fixed(random_theta(3));
    EXPECT_THROW(b2_tree(0, q, false), std::invalid_argument);
    EXPECT_THROW(b2_tree((std::uint64_t{1} << 20) + 1, q, false), std::invalid_argument);
}

// ---- fcp explain --------------------------------------------------------------------------------

TEST(ModelExplain, ThetaTextReadsBack)
{
    const theta t = random_theta(9);
    std::istringstream in("# a comment\n\n" + theta_text(t));
    EXPECT_EQ(parse_theta(in), t);
}

TEST(ModelExplain, ParseThetaRefusesWhatIsNotATheta)
{
    const std::string good = theta_text(random_theta(9));
    const auto parse = [](const std::string &s) {
        std::istringstream in(s);
        return parse_theta(in);
    };
    const std::string first = good.substr(0, good.find('\n') + 1);
    EXPECT_THROW(parse(good.substr(first.size())), std::invalid_argument); // one missing
    EXPECT_THROW(parse(good + first), std::invalid_argument);              // one twice
    EXPECT_THROW(parse(good + "no.such 1\n"), std::invalid_argument);      // unknown
    EXPECT_THROW(parse(good + "op\n"), std::invalid_argument);             // no value
    std::string bad = good;
    bad.replace(bad.find(' ', 0) + 1, 1, "x");
    EXPECT_THROW(parse(bad), std::invalid_argument); // not a number
    theta ones{};
    ones.fill(1.0);
    std::string negative = theta_text(ones);
    negative.insert(negative.find(' ', 0) + 1, "-");
    EXPECT_THROW(parse(negative), std::invalid_argument); // check_theta: below 0
}

TEST(ModelExplain, ReportShowsTheTreeAndItsSum)
{
    const theta t = random_theta(17);
    for (const std::uint64_t n : train(300, 1200, 7)) {
        b2_plan p;
        try {
            p = b2(n, t, false, false);
        } catch (const unlowerable &) {
            continue;
        }
        explain_options o;
        o.per_op = true;
        const std::string text = explain(p, t, feature_params{}, o);
        EXPECT_NE(text.find("tree        " + to_text(p.chosen) + "\n"), std::string::npos) << n;
        EXPECT_NE(text.find("additivity  holds"), std::string::npos) << n;
        // The per-op section comes last: one line per op after its header.
        const std::size_t header = text.find("\nop ");
        ASSERT_NE(header, std::string::npos) << n;
        const std::size_t body = text.find('\n', header + 1) + 1;
        EXPECT_EQ(static_cast<std::size_t>(
                      std::count(text.begin() + static_cast<long>(body), text.end(), '\n')),
                  p.plan.ops.size())
            << n;
    }
}

} // namespace
