// B1' (fcp/planner/b1prime.hpp; docs/planners/b1prime.md): the closed forms of the executed counts
// against the lowered plans, the DP's minima against enumerations that use neither it nor
// candidates.cpp, and the trees it chooses among the many that tie.
//
// docs/prereg.md section 2 (deviation 1): the cases that take every N up to some bound, or all the
// pre-registered lengths, have test lengths among their roots. Each is one large fixed aggregate,
// plans only (nothing here runs a plan), and reports counts, never a length, also when it fails:
// fails() drops the message of an exception, which may name one. Every length that another case
// uses on its own went through require_non_test.
#include "b1prime_dp.hpp"
#include "candidates.hpp"

#include "fcp/fcp.h"
#include "fcp/plan.hpp"
#include "fcp/planner/b1prime.hpp"
#include "fcp/planner/baselines.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/counts.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/numtheory.hpp"
#include "fcp/planner/tree.hpp"
#include "fcp/planner/validate.hpp"
#include "plan_runner.hpp"
#include "prereg_lengths.hpp"
#include "sha256.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <fstream>
#include <functional>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::planner;

constexpr std::array<unsigned, 7> kRadices = {2, 3, 4, 5, 7, 8, 16}; // those with a codelet

std::size_t fails(const std::function<bool()> &f)
{
    try {
        return f() ? 0 : 1;
    } catch (const std::exception &) {
        return 1;
    }
}

// The same for a whole case that checks as it goes.
void quietly(const std::function<void()> &body)
{
    const std::size_t threw = fails([&] {
        body();
        return true;
    });
    EXPECT_EQ(threw, 0u) << "an exception";
}

// The 20 train lengths B0 is pinned on (docs/prereg.md section 2), and what B1' costs there.
struct pin {
    std::uint64_t n;
    std::uint64_t objective;
};
constexpr std::array<pin, 20> kPins = {{
    {10, 116},  {245, 10542},  {10368, 552960},  {500000, 48800000},
    {42, 884},  {720, 24672},  {21168, 1342656}, {714420, 73605672},
    {11, 314},  {421, 30786},  {13721, 1996066}, {604801, 96664322},
    {23, 1522}, {839, 143294}, {27239, 6579406}, {785033, 257422610},
    {26, 696},  {804, 70696},  {20813, 2312668}, {555179, 154298184},
}};

// A tree without its recorded K, as the model writes it.
std::string text_without_k(const tree &t)
{
    const std::string text = to_text(t);
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text.compare(i, 3, " K=") == 0) {
            i = std::min(text.find_first_not_of("0123456789", i + 3), text.size());
        }
        if (i < text.size()) {
            out += text[i];
        }
    }
    return out;
}

// ---- The closed forms ---------------------------------------------------------------------------

// The null control of every comparison of tree_count with plans: the 17 rules, each in turn one add
// too high, and which of them some tree has told from the plan's count.
class rule_controls {
  public:
    rule_controls()
    {
        const count_rules rules = executed_rules();
        const auto control = [&](const std::string &name, const auto &field) {
            count_rules wrong = rules;
            field(wrong).add += 1;
            unseen_.emplace(name, wrong);
        };
        for (const unsigned r : kRadices) {
            const std::string index = "[" + std::to_string(r) + "]";
            control("codelet" + index, [r](count_rules &c) -> op_count & { return c.codelet[r]; });
            control("twiddled" + index,
                    [r](count_rules &c) -> op_count & { return c.twiddled[r]; });
        }
        control("generic_term", [](count_rules &c) -> op_count & { return c.generic_term; });
        control("cmul", [](count_rules &c) -> op_count & { return c.cmul; });
        control("addb", [](count_rules &c) -> op_count & { return c.addb; });
    }
    void see(const tree &t, const op_count &of_plan)
    {
        std::erase_if(unseen_,
                      [&](const auto &wrong) { return tree_count(t, wrong.second) != of_plan; });
    }
    std::set<std::string> unseen() const
    {
        std::set<std::string> names;
        for (const auto &[name, rules] : unseen_) {
            names.insert(name);
        }
        return names;
    }

  private:
    std::map<std::string, count_rules> unseen_;
};

// The kinds and forms of a node, adapters included (no tree of the other cases has one), in every
// direction and placement.
TEST(B1prime, TreeCountOfEveryNodeKind)
{
    const std::vector<std::string> texts = {
        "codelet 16",
        "direct 1",
        "direct 11",
        "direct 16",
        "stockham 352 dit [16 11 2]",
        "stockham 352 dif [16 11 2]",
        "stockham 64 dif [4 16] (direct 16)",
        "stockham 64 dit [4 16] (codelet 4) (stockham 16 dif [2 8])",
        "gt 720 scratch (codelet 16) (stockham 9 dit [3 3]) (codelet 5)",
        "gt 10 rotated (codelet 2) (direct 5)",
        "rader 5 a M=4 fuse (codelet 4) (stockham 4 dit [2 2])",
        "rader 5 a M=4 (direct 4) (stockham 4 dif [2 2])",
        "rader 11 b M=32 fuse (stockham 32 dif [2 16]) (stockham 32 dit [4 8] (codelet 4) (direct "
        "8))",
        "bluestein 26 M=60 (gt 60 scratch (codelet 3) (codelet 4) (codelet 5)) (stockham 60 dit "
        "[4 15])",
        // Padded at 7-smooth lengths, which B1' never makes.
        "bluestein 1 M=1 (direct 1) (direct 1)",
        "bluestein 10 M=20 (gt 20 scratch (codelet 4) (codelet 5)) (stockham 20 dit [4 5])",
        "rader 7 b M=12 fuse (gt 12 scratch (codelet 3) (codelet 4)) (stockham 12 dit [3 4])",
        "adapter 12 to_scratch (stockham 12 dit [3 4])",
        "adapter 12 to_scratch (adapter 12 in_place_by_copy (gt 12 scratch (codelet 3) (codelet "
        "4)))",
        "stockham 12 dit [3 4] (adapter 3 to_scratch (codelet 3)) (adapter 4 in_place_by_copy "
        "(direct 4))",
    };
    for (const std::string &text : texts) {
        const tree t = from_text(text);
        prereg::require_non_test(t.n);
        for (const bool inverse : {false, true}) {
            for (const bool in_place : {false, true}) {
                EXPECT_EQ(tree_count(t), op_counts(lower(t, inverse, in_place)))
                    << text << (inverse ? " inverse" : " forward") << (in_place ? " IN_PLACE" : "");
            }
        }
    }
    for (const std::uint64_t n : {6u, 12u}) {
        prereg::require_non_test(n);
    }
    EXPECT_THROW(tree_count(codelet_node(6)), ir_violation);
    EXPECT_THROW(tree_count(gt_node(gt_variant::scratch, {codelet_node(2), direct_node(6)})),
                 ir_violation);
    // A count past 2^64 - 1 throws and does not wrap: 2^31 as 31 passes, each a Bluestein for 2
    // over one for 4 over one for 8 and so on.
    const std::uint64_t huge = std::uint64_t{1} << 31;
    prereg::require_non_test(huge);
    const auto twos = [](std::size_t k) {
        return stockham_node(std::vector<unsigned>(k, 2), split_order::dit);
    };
    tree nested = twos(31);
    for (unsigned k = 30; k >= 1; --k) {
        nested = bluestein_node(std::uint64_t{1} << k, std::uint64_t{2} << k, nested, twos(k + 1));
    }
    const tree t = stockham_passes_node(std::vector<unsigned>(31, 2), split_order::dit,
                                        std::vector<tree>(31, nested));
    EXPECT_EQ(t.n, huge);
    EXPECT_THROW(tree_count(t), std::overflow_error);
}

// What the DP rests on (b1prime.md section 1): in the objective, the twiddles of a codelet cost
// exactly what as many CMULs do. Not in the triple, and not by any law: a codelet that broke it
// would have to stop the DP, as here.
TEST(B1prime, TwiddledCodeletsCostExactlyTheirCmuls)
{
    EXPECT_EQ(codelet_table().size(), 6 * kRadices.size());
    for (const codelet_count &c : codelet_table()) {
        const op_count plain = codelet_counts(c.radix, 0, false);
        const op_count cmuls{0, 2 * std::uint64_t{c.radix}, 2 * std::uint64_t{c.radix}};
        EXPECT_EQ(c.per_invocation, c.tw == 0 ? plain : plain + cmuls)
            << "radix " << c.radix << " tw " << unsigned{c.tw}
            << (c.inverse ? " inverse" : " forward");
    }
    const count_rules rules = executed_rules();
    EXPECT_EQ(objective(rules.cmul), 6u);
    EXPECT_NO_THROW(count_dp{rules});
    for (const unsigned r : kRadices) {
        EXPECT_EQ(rules.codelet[r], codelet_counts(r, 0, false));
        EXPECT_EQ(rules.twiddled[r], codelet_counts(r, format::kDftTwIn, false));
        count_rules wrong = rules;
        wrong.twiddled[r].add += 1;
        EXPECT_THROW(count_dp{wrong}, std::logic_error) << "radix " << r;
    }
    count_rules wrong = rules;
    wrong.cmul.add += 1;
    EXPECT_THROW(count_dp{wrong}, std::logic_error);
}

// What a node executes inside a plan (b1prime.hpp): its tree_count for every vector, and on top the
// twiddles, or the kernel, that its parent folds into its codelets.
TEST(B1prime, FoldedTwiddlesComeOnTopOfTheNodesCount)
{
    for (const std::uint64_t n : {4u, 16u, 64u, 256u, 257u}) {
        prereg::require_non_test(n);
    }
    const op_count folded{0, 2, 2}; // per element
    const op_count addb{2, 0, 0};
    const op_count four = tree_count(codelet_node(4));
    const op_count sixteen = tree_count(codelet_node(16));
    EXPECT_EQ(objective(sixteen), 168u);
    EXPECT_EQ(objective(16 * folded), 96u);
    for (const split_order order : {split_order::dit, split_order::dif}) {
        const tree split = stockham_node({4, 16}, order);
        EXPECT_EQ(op_counts(lower(split, false, false)), 16 * four + 4 * sixteen + 64 * folded);
    }
    const tree transform = stockham_node({16, 16}, split_order::dit);
    const tree rader = rader_a_node(257, transform, transform, std::nullopt, true);
    EXPECT_EQ(op_counts(lower(rader, false, false)),
              2 * tree_count(transform) + 257 * addb + 256 * folded);
}

// Whether p is the plan that was asked for. No count and no tree depends on the last two.
bool is_for(const planned_tree &p, std::uint64_t n, bool inverse, bool in_place)
{
    const std::uint32_t flags =
        (inverse ? format::kFlagInverse : 0) | (in_place ? format::kFlagInPlace : 0);
    return p.chosen.n == n && p.plan.n == n && p.plan.flags == flags;
}

// Every N up to 4096 is planned once, with each direction and placement at odd and at even N. The
// plan's tree, K included, must be that of the DP, which knows neither.
TEST(B1prime, PredictedCountEqualsLoweredCount)
{
    rule_controls controls;
    count_dp dp(executed_rules());
    std::size_t lengths = 0;
    std::size_t wrong = 0;
    for (std::uint64_t n = 2; n <= 4096; ++n) {
        ++lengths;
        wrong += fails([&] {
            const bool inverse = (n >> 1 & 1) != 0;
            const bool in_place = (n >> 2 & 1) != 0;
            const planned_tree p = b1prime(n, inverse, in_place);
            const op_count of_plan = op_counts(p.plan);
            controls.see(p.chosen, of_plan);
            return is_for(p, n, inverse, in_place) && tree_count(p.chosen) == of_plan &&
                   p.chosen == with_kernel_depths(dp.best(n));
        });
    }
    EXPECT_EQ(wrong, 0u) << "of " << lengths << " lengths";
    // No tree here has a GENERIC op or a twiddled radix 2; MinimumOverEveryShapeTo64 has both.
    EXPECT_EQ(controls.unseen(), (std::set<std::string>{"generic_term", "twiddled[2]"}));
}

TEST(B1prime, PredictedCountEqualsLoweredCountAtThePins)
{
    for (const pin &at : kPins) {
        prereg::require_non_test(at.n);
        for (const bool both : {false, true}) {
            const planned_tree p = b1prime(at.n, both, both);
            const op_count count = tree_count(p.chosen);
            EXPECT_TRUE(is_for(p, at.n, both, both)) << at.n;
            EXPECT_EQ(p.chosen, b1prime_tree(at.n).chosen) << at.n; // its recorded K too
            EXPECT_EQ(count, op_counts(p.plan)) << at.n;
            EXPECT_EQ(objective(count), at.objective) << at.n;
        }
    }
}

// ---- Minimality ---------------------------------------------------------------------------------
//
// The enumerations below are written from validate_tree's grammar and docs/plan.md section 3's
// candidates, and use neither candidates.cpp nor the DP. All they share with those is the number
// theory underneath: smooth7_in, next_pow2 and is_prime. They count a tree by lowering it, never by
// a closed form.

using factors = std::vector<std::uint64_t>;

// Every way to write n as an ordered product of one or more factors above 1.
std::vector<factors> ordered_products(std::uint64_t n)
{
    std::vector<factors> out;
    out.push_back({n});
    for (std::uint64_t first = 2; first < n; ++first) {
        if (n % first == 0) {
            for (factors rest : ordered_products(n / first)) {
                rest.insert(rest.begin(), first);
                out.push_back(std::move(rest));
            }
        }
    }
    return out;
}

bool pairwise_coprime(const factors &f)
{
    for (std::size_t i = 0; i < f.size(); ++i) {
        for (std::size_t j = i + 1; j < f.size(); ++j) {
            if (std::gcd(f[i], f[j]) != 1) {
                return false;
            }
        }
    }
    return true;
}

using tree_lists = std::function<const std::vector<tree> &(std::uint64_t n)>;

// Every list of one tree per length, each from `of` that length.
void each_combination(const factors &lengths, const tree_lists &of, std::vector<tree> &chosen,
                      const std::function<void(const std::vector<tree> &)> &use)
{
    if (chosen.size() == lengths.size()) {
        use(chosen);
        return;
    }
    for (const tree &t : of(lengths[chosen.size()])) {
        chosen.push_back(t);
        each_combination(lengths, of, chosen, use);
        chosen.pop_back();
    }
}

// Whether a Rader node may fold its kernel into this second transform.
bool foldable(const tree &second)
{
    const auto has_codelet = [](std::uint64_t r) {
        return std::find(kRadices.begin(), kRadices.end(), r) != kRadices.end();
    };
    return second.kind == candidate::cooley_tukey && second.order == split_order::dit &&
           has_codelet(second.radices[0]) &&
           (second.children.empty() || second.children[0].kind == candidate::codelet);
}

// Every node of length n over every combination of children from `of`: the candidates 1 to 7, with
// an ordered split in both orders, Good-Thomas in all three variants, and the two transforms of a
// convolution independent of each other.
void each_node(std::uint64_t n, const tree_lists &of, const std::function<void(const tree &)> &use)
{
    if (std::find(kRadices.begin(), kRadices.end(), n) != kRadices.end()) {
        use(codelet_node(n));
    }
    if (n <= 64) {
        use(direct_node(n));
    }
    std::vector<tree> chosen;
    for (const factors &f : ordered_products(n)) {
        if (f.size() < 2) {
            continue;
        }
        each_combination(f, of, chosen, [&](const std::vector<tree> &children) {
            for (const split_order order : {split_order::dit, split_order::dif}) {
                use(stockham_passes_node({f.begin(), f.end()}, order, children));
            }
            if (pairwise_coprime(f)) {
                for (const gt_variant variant :
                     {gt_variant::scratch, gt_variant::direct, gt_variant::rotated}) {
                    use(gt_node(variant, children));
                }
            }
        });
    }
    const auto convolution = [&](std::uint64_t m, const auto &make) {
        each_combination({m, m}, of, chosen, [&](const std::vector<tree> &children) {
            use(make(children[0], children[1], false));
            if (foldable(children[1])) {
                use(make(children[0], children[1], true));
            }
        });
    };
    const bool padded = n > 1 && factor(n).back() > 7;
    if (n > 2 && is_prime(n)) {
        convolution(n - 1, [&](const tree &a, const tree &b, bool fuse) {
            return rader_a_node(n, a, b, std::nullopt, fuse);
        });
        if (padded) {
            for (const std::uint64_t m : smooth7_in(2 * n - 3, next_pow2(2 * n - 3))) {
                convolution(m, [&](const tree &a, const tree &b, bool fuse) {
                    return rader_b_node(n, m, a, b, std::nullopt, fuse);
                });
            }
        }
    }
    if (padded) {
        for (const std::uint64_t m : smooth7_in(2 * n - 1, next_pow2(2 * n - 1))) {
            each_combination({m, m}, of, chosen, [&](const std::vector<tree> &children) {
                use(bluestein_node(n, m, children[0], children[1]));
            });
        }
    }
}

// The tree with every Good-Thomas in the variant scratch, the one lower() takes anywhere in a tree.
tree in_scratch(tree t)
{
    if (t.kind == candidate::good_thomas) {
        t.variant = gt_variant::scratch;
    }
    for (tree &c : t.children) {
        c = in_scratch(std::move(c));
    }
    return t;
}

// The lowered count of every tree it is shown that has a plan out of place, and whether tree_count
// agrees. The others have a direct or rotated Good-Thomas that no entry point names: tree_count is
// compared with that of the tree in_scratch, which is among the trees it is shown, with a plan.
struct lowered_counts {
    std::size_t trees = 0;
    std::size_t refused = 0;
    std::size_t wrong = 0;
    rule_controls controls;

    std::optional<std::uint64_t> operator()(const tree &t)
    {
        if (!lowerable(t, false)) {
            ++refused;
            const tree same = in_scratch(t);
            wrong += lowerable(same, false) && tree_count(t) == tree_count(same) ? 0 : 1;
            return std::nullopt;
        }
        ++trees;
        const op_count count = op_counts(lower(t, false, false));
        wrong += tree_count(t) == count ? 0 : 1;
        controls.see(t, count);
        return objective(count);
    }
};

// Complete for the candidates 1 to 7 of docs/plan.md section 3: no tree of these lengths that is
// made of them is left out. Beyond, their number explodes (2.5e12 for 11). What else lower() takes
// is never cheaper: an adapter counts what its child counts (TreeCountOfEveryNodeKind), and for the
// padded nodes of 7-smooth lengths see PaddedNodesNeverHelpSevenSmoothN.
//
// The numbers of trees are the model's. It took a direct Good-Thomas over any two leaves for a tree
// with a plan, but lower() writes one only over the leaves good_thomas_tree() has, so at 6, 10 and
// 12 it counts 6 trees too many: 12,138 of its 12,156 have a plan.
TEST(B1prime, MinimumOverAllLowerableTrees)
{
    struct row {
        std::uint64_t n;
        std::size_t trees;     // as the model counts them
        std::size_t refused;   // of those, direct over two leaves that are not good_thomas()'s
        std::uint64_t minimum; // over the others
        std::size_t attain_it;
    };
    const std::vector<row> rows = {
        {1, 1, 0, 0, 1},       {2, 2, 0, 4, 1},       {3, 6, 0, 16, 1},       {4, 10, 0, 16, 1},
        {5, 122, 0, 48, 1},    {6, 83, 6, 44, 4},     {7, 5915, 0, 96, 1},    {10, 1475, 6, 116, 4},
        {12, 1099, 6, 112, 4}, {16, 1258, 0, 168, 1}, {27, 2185, 0, 756, 10},
    };
    const auto is_leaf = [](const tree &t) {
        return t.kind == candidate::codelet || t.kind == candidate::direct;
    };
    std::map<std::uint64_t, std::vector<tree>> all;
    const tree_lists every_tree = [&](std::uint64_t n) -> const std::vector<tree> & {
        if (const auto known = all.find(n); known != all.end()) {
            return known->second;
        }
        std::vector<tree> of_n;
        each_node(n, every_tree, [&](const tree &t) { of_n.push_back(t); });
        return all.emplace(n, std::move(of_n)).first->second;
    };
    lowered_counts counted;
    for (const row &want : rows) {
        prereg::require_non_test(want.n);
        std::vector<std::uint64_t> costs;
        std::size_t refused = 0;
        each_node(want.n, every_tree, [&](const tree &t) {
            if (const std::optional<std::uint64_t> cost = counted(t)) {
                costs.push_back(*cost);
            } else if (t.variant == gt_variant::direct && t.children.size() == 2 &&
                       is_leaf(t.children[0]) && is_leaf(t.children[1])) {
                ++refused;
            }
        });
        const std::uint64_t minimum = *std::min_element(costs.begin(), costs.end());
        EXPECT_EQ(costs.size() + refused, want.trees) << want.n;
        EXPECT_EQ(refused, want.refused) << want.n;
        EXPECT_EQ(minimum, want.minimum) << want.n;
        EXPECT_EQ(std::count(costs.begin(), costs.end(), minimum),
                  static_cast<std::ptrdiff_t>(want.attain_it))
            << want.n;
        EXPECT_EQ(objective(b1prime_tree(want.n).count), minimum) << want.n;
    }
    EXPECT_EQ(counted.trees, 12138u);
    EXPECT_NE(counted.refused, 0u);
    EXPECT_EQ(counted.wrong, 0u);
    // Nothing here has a factor 14 or 32.
    EXPECT_EQ(counted.controls.unseen(), (std::set<std::string>{"twiddled[16]", "twiddled[7]"}));
}

// Every node shape at each N up to `limit`, and at every length those use: each shape of the
// grammar with every combination of children, each the cheapest tree of its length
//   (i) of all;
//   (ii) that is not a codelet, since a twiddled codelet has a count of its own;
//   (iii) that a Rader node can fold its kernel into. That adds the twiddles of its pass 1, which
//   cost the same for every radix (TwiddledCodeletsCostExactlyTheirCmuls).
// A node's count grows with each child's, so the cheapest of these is the cheapest of all trees of
// the candidates.
void minimum_over_every_shape(std::uint64_t limit, std::size_t lengths, std::size_t shapes)
{
    struct cheapest {
        std::uint64_t cost = 0;
        std::vector<tree> children; // (i), (ii), (iii), each once
    };
    std::map<std::uint64_t, cheapest> found;
    lowered_counts counted;
    const std::function<const cheapest &(std::uint64_t)> at =
        [&](std::uint64_t n) -> const cheapest & {
        if (const auto known = found.find(n); known != found.end()) {
            return known->second;
        }
        struct least {
            std::uint64_t cost = 0;
            std::optional<tree> t;
        };
        std::array<least, 3> best; // the first of the cheapest of (i), (ii), (iii)
        const tree_lists children = [&](std::uint64_t m) -> const std::vector<tree> & {
            return at(m).children;
        };
        each_node(n, children, [&](const tree &t) {
            const std::optional<std::uint64_t> cost = counted(t);
            if (!cost) {
                return;
            }
            const std::array<bool, 3> is = {true, t.kind != candidate::codelet, foldable(t)};
            for (std::size_t i = 0; i < best.size(); ++i) {
                if (is[i] && (!best[i].t || *cost < best[i].cost)) {
                    best[i] = {*cost, t};
                }
            }
        });
        cheapest out;
        out.cost = best[0].cost;
        for (const least &b : best) {
            if (b.t &&
                std::find(out.children.begin(), out.children.end(), *b.t) == out.children.end()) {
                out.children.push_back(*b.t);
            }
        }
        return found.emplace(n, std::move(out)).first->second;
    };
    for (std::uint64_t n = 1; n <= limit; ++n) {
        at(n);
    }
    count_dp dp(executed_rules());
    const auto differ = std::count_if(found.begin(), found.end(), [&](const auto &of_n) {
        return dp.cost(of_n.first) != of_n.second.cost;
    });
    EXPECT_EQ(differ, 0);
    EXPECT_NE(counted.refused, 0u);
    EXPECT_EQ(counted.wrong, 0u);
    EXPECT_EQ(counted.controls.unseen(), std::set<std::string>{});
    EXPECT_EQ(found.size(), lengths);
    EXPECT_EQ(counted.trees, shapes);

    // Null control: a DP that thinks radix 4 is 10 adds cheaper than it is (twiddled or not, so
    // that it accepts the rules) chooses trees that cost more than the minimum.
    count_rules wrong = executed_rules();
    wrong.codelet[4].add -= 10;
    wrong.twiddled[4].add -= 10;
    count_dp misled(wrong);
    std::size_t dearer = 0;
    for (std::uint64_t n = 1; n <= 64; ++n) {
        dearer += objective(tree_count(misled.best(n))) > at(n).cost ? 1 : 0;
    }
    EXPECT_EQ(dearer, 28u);
}

TEST(B1prime, MinimumOverEveryShapeTo64)
{
    quietly([] { minimum_over_every_shape(64, 81, 28447); });
}

TEST(B1primeExitFull, MinimumOverEveryShapeTo128)
{
    quietly([] { minimum_over_every_shape(128, 152, 120464); });
}

// The minimum as plain arithmetic: no tree, no order and no normal form, only that a split of any
// depth is made of two-factor ones, which cost 6N each unless they are coprime.
TEST(B1prime, MinimumEqualsTheBinaryClosure)
{
    const std::map<std::uint64_t, std::uint64_t> codelets = {{2, 4},  {3, 16}, {4, 16},  {5, 48},
                                                             {7, 96}, {8, 56}, {16, 168}};
    const std::vector<std::uint64_t> smooth = smooth7_in(1, 8192);
    std::unordered_map<std::uint64_t, std::uint64_t> known;
    const std::function<std::uint64_t(std::uint64_t)> F = [&](std::uint64_t n) {
        if (const auto f = known.find(n); f != known.end()) {
            return f->second;
        }
        std::uint64_t best = n == 1 ? 0 : n <= 64 ? 8 * n * n : UINT64_MAX;
        if (const auto c = codelets.find(n); c != codelets.end()) {
            best = c->second;
        }
        for (std::uint64_t a = 2; a < n; ++a) {
            if (n % a == 0) {
                const std::uint64_t b = n / a;
                best = std::min(best, b * F(a) + a * F(b) + (std::gcd(a, b) == 1 ? 0 : 6 * n));
            }
        }
        // 2F(M) and the glue, for the 7-smooth M from lo to the next power of two.
        const auto padded = [&](std::uint64_t lo, const auto &glue) {
            const std::uint64_t hi = next_pow2(lo);
            for (const std::uint64_t m : smooth) {
                if (lo <= m && m <= hi) {
                    best = std::min(best, 2 * F(m) + glue(m));
                }
            }
        };
        const bool above_7 = n > 1 && factor(n).back() > 7;
        if (n > 2 && is_prime(n)) {
            best = std::min(best, 2 * F(n - 1) + 6 * (n - 1) + 2 * n);
            if (above_7) {
                padded(2 * n - 3, [&](std::uint64_t m) { return 6 * m + 2 * n; });
            }
        }
        if (above_7) {
            padded(2 * n - 1, [&](std::uint64_t m) { return 6 * (2 * n + m); });
        }
        known.emplace(n, best);
        return best;
    };
    quietly([&] {
        count_dp dp(executed_rules());
        std::size_t differ = 0;
        for (std::uint64_t n = 1; n <= 4096; ++n) {
            differ += dp.cost(n) == F(n) ? 0 : 1;
        }
        EXPECT_EQ(differ, 0u);
    });
}

// The minimum over the candidates is the minimum over all trees lower() takes (b1prime.md section
// 2, point 4). It also takes padded nodes at 7-smooth lengths, which are no candidates. Over the
// cheapest transforms, the cheapest of them still costs at least 2.47 times the minimum, at every
// 7-smooth N that has one: at most 2^27, since no plan holds an M above 2^28.
TEST(B1prime, PaddedNodesNeverHelpSevenSmoothN)
{
    count_dp dp(executed_rules());
    std::size_t nodes = 0;
    const auto cheapest_padded = [&](std::uint64_t n) {
        std::uint64_t best = UINT64_MAX;
        if (n > 2 && is_prime(n)) {
            for (const std::uint64_t m : smooth7_in(2 * n - 3, next_pow2(2 * n - 3))) {
                best = std::min(best, 2 * dp.cost(m) + 6 * m + 2 * n);
                ++nodes;
            }
        }
        for (const std::uint64_t m : smooth7_in(2 * n - 1, next_pow2(2 * n - 1))) {
            best = std::min(best, 2 * dp.cost(m) + 6 * (2 * n + m));
            ++nodes;
        }
        return best;
    };
    const std::vector<std::uint64_t> smooth = smooth7_in(1, std::uint64_t{1} << 27);
    std::size_t too_cheap = 0;
    for (const std::uint64_t n : smooth) {
        const std::uint64_t padded = cheapest_padded(n);
        const std::uint64_t minimum = dp.cost(n);
        too_cheap += padded > minimum && 100 * padded >= 247 * minimum ? 0 : 1;
    }
    EXPECT_EQ(too_cheap, 0u);
    EXPECT_EQ(smooth.size(), 3625u);
    EXPECT_EQ(nodes, 548973u);
    // Where a padded node is the minimum, this finds its cost: Rader (b), and Bluestein.
    for (const std::uint64_t n : {839u, 2209u}) {
        prereg::require_non_test(n);
        EXPECT_EQ(cheapest_padded(n), dp.cost(n)) << n;
    }
}

// ---- The trees ----------------------------------------------------------------------------------

// The counts and trees of every N up to 4096, as the Python model the DP was designed on has them:
// the sum of the counts, and the digest of the lines "N tree\n".
TEST(B1prime, SumAndTreesMatchTheModelTo4096)
{
    op_count sum;
    std::string lines;
    quietly([&] {
        count_dp dp(executed_rules());
        for (std::uint64_t n = 1; n <= 4096; ++n) {
            const tree t = dp.best(n);
            sum = sum + tree_count(t);
            lines += std::to_string(n) + " " + to_text(t) + "\n";
        }
    });
    EXPECT_EQ(sum, (op_count{541857086, 180270016, 127970452}));
    EXPECT_EQ(objective(sum), 978068006u);
    EXPECT_EQ(test::sha256_hex(lines),
              "01ae4ec88dc1add671de55276d13c8cc3f5b4b8bf0a0cf5c01faf08033adb493");
}

// Nothing a tree depends on is left from an earlier call: two calls, a DP of its own against one
// shared over all N, and that one filled from either end.
TEST(B1prime, Deterministic)
{
    constexpr std::uint64_t kLimit = 4096;
    count_dp up(executed_rules());
    count_dp down(executed_rules());
    for (std::uint64_t n = kLimit; n >= 1; --n) {
        down.cost(n);
    }
    std::size_t differ = 0;
    for (std::uint64_t n = 1; n <= kLimit; ++n) {
        differ += fails([&] {
            const counted_tree t = b1prime_tree(n);
            return t.chosen.n == n && b1prime_tree(n).chosen == t.chosen &&
                   with_kernel_depths(up.best(n)) == t.chosen &&
                   with_kernel_depths(down.best(n)) == t.chosen && t.count == tree_count(t.chosen);
        });
    }
    EXPECT_EQ(differ, 0u);
}

// Two calls give the same bytes. That direction and placement change no tree is checked by the two
// PredictedCount cases, on plans they build anyway: planning the longer pins is most of the work of
// this file.
TEST(B1prime, DeterministicPlansAtThePins)
{
    for (const pin &at : kPins) {
        prereg::require_non_test(at.n);
        const std::vector<std::uint8_t> blob = format::serialize(b1prime(at.n, false, false).plan);
        EXPECT_TRUE(format::serialize(b1prime(at.n, false, false).plan) == blob) << at.n;
    }
}

struct structure_row {
    std::uint64_t n;
    std::uint64_t add;
    std::uint64_t mul;
    std::uint64_t fma;
    std::string_view tree;
    std::string_view sha256;
};
constexpr structure_row kStructure[] = {
#include "b1prime_structure.inc"
};

// The plan's bytes but for the values of its COMPLEX tables.
std::string structure_sha256(format::plan p)
{
    for (format::table &t : p.tables) {
        if (t.kind == format::kTabComplex) {
            std::fill(t.re.begin(), t.re.end(), 0.0);
            std::fill(t.im.begin(), t.im.end(), 0.0);
        }
    }
    return test::sha256_hex(format::serialize(p));
}

TEST(B1prime, StructureMatchesManifest)
{
    ASSERT_EQ(test::sha256_hex(std::string_view("abc")),
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    ASSERT_EQ(test::sha256_hex(
                  std::string_view("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    // The rows are those of the model, for the lengths they should be for.
    std::string model;
    std::vector<std::uint64_t> listed;
    for (const structure_row &row : kStructure) {
        prereg::require_non_test(row.n);
        listed.push_back(row.n);
        model += std::to_string(row.n) + "\t" + std::to_string(row.add) + "\t" +
                 std::to_string(row.mul) + "\t" + std::to_string(row.fma) + "\t" +
                 std::string(row.tree) + "\n";
    }
    EXPECT_EQ(test::sha256_hex(model),
              "dadec45796fd21ddf2d746c38e0fa5a26db15de721bf683c54808f244cb695ce");
    std::vector<std::uint64_t> want = prereg::lengths_in(1, 4096, prereg::split::train);
    want.insert(want.end(), {257, 2209});
    for (const pin &at : kPins) {
        if (at.n > 4096) {
            want.push_back(at.n);
        }
    }
    std::sort(want.begin(), want.end());
    EXPECT_EQ(listed, want);

    std::string got;
    std::size_t differ = 0;
    for (const structure_row &row : kStructure) {
        const planned_tree p = b1prime(row.n, false, false);
        const op_count count = op_counts(p.plan);
        const std::string tree = text_without_k(p.chosen);
        const std::string sha256 = structure_sha256(p.plan);
        differ +=
            count == op_count{row.add, row.mul, row.fma} && tree == row.tree && sha256 == row.sha256
                ? 0
                : 1;
        got += "{" + std::to_string(row.n) + ", " + std::to_string(count.add) + ", " +
               std::to_string(count.mul) + ", " + std::to_string(count.fma) + ", \"" + tree +
               "\", \"" + sha256 + "\"},\n";
    }
    if (differ != 0) {
        const std::string path = testing::TempDir() + "b1prime_structure.actual.inc";
        std::ofstream(path) << got;
        ADD_FAILURE() << differ << " rows differ; the actual rows are in " << path;
    }
}

// Two rules of the tie order that decide no tree up to 4096 and no row of the manifest: one pass
// before several for the rest of a split, and the smaller M. The trees are the model's.
TEST(B1prime, TiesThatOnlyLongerLengthsHave)
{
    const std::vector<std::pair<std::uint64_t, std::string>> trees = {
        // [900 60 6] costs the same.
        {324000, "stockham 324000 dit [900 360] (gt 900 scratch (codelet 4) (stockham 225 dit "
                 "[15 15] (gt 15 scratch (codelet 3) (codelet 5)) (gt 15 scratch (codelet 3) "
                 "(codelet 5)))) (gt 360 scratch (codelet 5) (stockham 72 dit [12 6] (gt 12 "
                 "scratch (codelet 3) (codelet 4)) (gt 6 scratch (codelet 2) (codelet 3))))"},
        // M = 41472 costs the same.
        {20183, "rader 20183 b M=40960 (stockham 40960 dit [5120 8] (gt 5120 scratch (codelet 5) "
                "(stockham 1024 dit [16 8 8]))) (stockham 40960 dit [5120 8] (gt 5120 scratch "
                "(codelet 5) (stockham 1024 dit [16 8 8])))"},
    };
    for (const auto &[n, text] : trees) {
        prereg::require_non_test(n);
        EXPECT_EQ(text_without_k(b1prime_tree(n).chosen), text);
    }
}

// ---- The candidates and the bounds --------------------------------------------------------------

TEST(B1prime, ConvolutionLengths)
{
    using list = std::vector<std::uint64_t>;
    const std::uint64_t cap = std::uint64_t{1} << 28;
    const std::uint64_t prime = cap / 2 + 29; // the first above 2^27
    for (const std::uint64_t n : {std::uint64_t{2}, std::uint64_t{7}, std::uint64_t{11},
                                  std::uint64_t{26}, cap / 2 - 1, cap / 2 + 1, prime}) {
        prereg::require_non_test(n);
    }
    EXPECT_EQ(convolution_lengths(candidate::rader_unpadded, 11), (list{10}));
    EXPECT_EQ(convolution_lengths(candidate::rader_padded, 11),
              (list{20, 21, 24, 25, 27, 28, 30, 32}));
    EXPECT_EQ(convolution_lengths(candidate::bluestein, 11), (list{21, 24, 25, 27, 28, 30, 32}));
    // A composite length is offered Bluestein alone, and only with a prime factor above 7.
    EXPECT_EQ(convolution_lengths(candidate::rader_unpadded, 26), list{});
    EXPECT_EQ(convolution_lengths(candidate::rader_padded, 26), list{});
    EXPECT_EQ(convolution_lengths(candidate::bluestein, 26), (list{54, 56, 60, 63, 64}));
    EXPECT_EQ(convolution_lengths(candidate::rader_unpadded, 2), list{});
    EXPECT_EQ(convolution_lengths(candidate::rader_unpadded, 7), (list{6}));
    EXPECT_EQ(convolution_lengths(candidate::rader_padded, 7), list{});
    EXPECT_EQ(convolution_lengths(candidate::bluestein, 7), list{});
    // No plan holds an M above 2^28.
    EXPECT_EQ(convolution_lengths(candidate::bluestein, cap / 2 - 1), (list{cap}));
    EXPECT_EQ(convolution_lengths(candidate::bluestein, cap / 2 + 1), list{});
    EXPECT_EQ(convolution_lengths(candidate::rader_unpadded, prime), (list{prime - 1}));
    EXPECT_EQ(convolution_lengths(candidate::rader_padded, prime), list{});
    EXPECT_THROW(convolution_lengths(candidate::direct, 11), std::invalid_argument);
}

// plan.md section 3: padded candidates only where N has a prime factor above 7. Every 7-smooth N up
// to 2^20, trees only.
TEST(B1prime, NoPaddedCandidateForSevenSmoothN)
{
    const std::function<bool(const tree &)> has_padded = [&](const tree &t) {
        return t.kind == candidate::rader_padded || t.kind == candidate::bluestein ||
               std::any_of(t.children.begin(), t.children.end(), has_padded);
    };
    const std::vector<std::uint64_t> smooth = smooth7_in(1, std::uint64_t{1} << 20);
    EXPECT_EQ(smooth.size(), 1286u);
    std::size_t offered = 0;
    std::size_t padded = 0;
    for (const std::uint64_t n : smooth) {
        offered += fails([&] {
            return convolution_lengths(candidate::rader_padded, n).empty() &&
                   convolution_lengths(candidate::bluestein, n).empty();
        });
        padded += fails([&] { return !has_padded(b1prime_tree(n).chosen); });
    }
    EXPECT_EQ(offered, 0u);
    EXPECT_EQ(padded, 0u);
    // The search finds a padded node where there is one: Rader (b), and Bluestein.
    for (const std::uint64_t n : {839u, 2209u}) {
        prereg::require_non_test(n);
        EXPECT_TRUE(has_padded(b1prime_tree(n).chosen)) << n;
    }
}

TEST(B1prime, LengthsOutsideTheRangeAndTheCaps)
{
    const std::uint64_t cap = std::uint64_t{1} << 28;
    for (const std::uint64_t n : {std::uint64_t{0}, cap + 1}) {
        prereg::require_non_test(n);
        EXPECT_THROW(b1prime_tree(n), std::invalid_argument);
        EXPECT_THROW(b1prime(n, false, false), std::invalid_argument);
    }
    prereg::require_non_test(1);
    const counted_tree one = b1prime_tree(1);
    EXPECT_EQ(one.chosen, direct_node(1));
    EXPECT_EQ(one.count, op_count{});
    EXPECT_EQ(to_text(b1prime(1, false, true).chosen), "direct 1");
    // Above 2^27 every padded M is too long, so a prime has Rader (a) alone.
    const std::uint64_t prime = cap / 2 + 29;
    prereg::require_non_test(prime);
    const tree of_prime = b1prime_tree(prime).chosen;
    EXPECT_EQ(of_prime.kind, candidate::rader_unpadded);
    EXPECT_EQ(of_prime.m, prime - 1);
    // 2^28 has a tree, but its twiddles alone pass 2^31 bytes: b1prime says which cap it is.
    prereg::require_non_test(cap);
    EXPECT_EQ(b1prime_tree(cap).chosen.n, cap);
    try {
        b1prime(cap, false, false);
        ADD_FAILURE() << "2^28 has a plan";
    } catch (const unlowerable &e) {
        EXPECT_EQ(e.limit(), v1_limit::blob_bytes);
    }
}

// ---- The pre-registered lengths -----------------------------------------------------------------

// All 406, by arithmetic on their trees: no plan is built. B1primeExitFull plans them.
TEST(B1prime, EveryPreregLengthIsLowerable)
{
    std::size_t lengths = 0;
    std::size_t without_plan = 0;
    for (const auto &row : prereg::lengths()) {
        ++lengths;
        without_plan += fails([&] {
            const tree t = b1prime_tree(row.first).chosen;
            return lowerable(t, false) && lowerable(t, true);
        });
    }
    EXPECT_EQ(lengths, 406u);
    EXPECT_EQ(without_plan, 0u);
}

// Plans and loads every fourth of the 406 lengths, ascending, from the one at `part` (0 to 3):
// small and large ones alike, so that each part is a large aggregate of its own. Planning only.
void plans_prereg_lengths(unsigned part, std::size_t lengths, std::size_t test_lengths)
{
    std::vector<std::uint64_t> ns;
    std::size_t tests = 0;
    std::size_t position = 0;
    for (const auto &[n, split] : prereg::lengths()) {
        if (position++ % 4 == part) {
            ns.push_back(n);
            tests += prereg::is_test_length(n) ? 1 : 0;
        }
    }
    ASSERT_EQ(ns.size(), lengths);
    ASSERT_EQ(tests, test_lengths);
    std::size_t not_loaded = 0;
    const auto load = [&](std::uint64_t n, const planned_tree &p) {
        not_loaded += fails([&] {
            const test::loaded_plan plan(format::serialize(p.plan));
            return plan.status() == FCP_OK && fcp_plan_n(plan.get()) == n;
        });
    };
    const baseline_tally t =
        plan_each(find_baseline("B1prime"), ns, (part & 1) != 0, (part & 2) != 0, load);
    // Not t.report(), which names the lengths that failed.
    EXPECT_EQ(t.tried, lengths);
    EXPECT_EQ(t.planned, t.tried);
    EXPECT_EQ(t.unlowerable, 0u);
    EXPECT_EQ(t.pending, 0u);
    EXPECT_EQ(t.failed, 0u);
    EXPECT_EQ(not_loaded, 0u);
}

TEST(B1primeExitFull, PlansEveryPreregLengthPart1)
{
    plans_prereg_lengths(0, 102, 61);
}

TEST(B1primeExitFull, PlansEveryPreregLengthPart2)
{
    plans_prereg_lengths(1, 102, 57);
}

TEST(B1primeExitFull, PlansEveryPreregLengthPart3)
{
    plans_prereg_lengths(2, 101, 60);
}

TEST(B1primeExitFull, PlansEveryPreregLengthPart4)
{
    plans_prereg_lengths(3, 101, 60);
}

} // namespace
