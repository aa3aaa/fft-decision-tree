// The plan-tree IR (fcp/planner/tree.hpp): its canonical text form and the accuracy depth L of
// decision D3. Every tree here is built by hand; no case plans, lowers or runs anything, and
// every node length and every M of a tree used on its own is a non-test length
// (docs/prereg.md section 2), checked by require_non_test_tree.
#include "fcp/planner.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/tree.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace fcp::planner;

// Every node length and M of t is a non-test length (throws std::logic_error otherwise).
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

tree checked(tree t)
{
    require_non_test_tree(t);
    return t;
}

std::string describe(const tree &t)
{
    try {
        return to_text(t);
    } catch (const std::exception &e) {
        return std::string("(no text: ") + e.what() + ")";
    }
}

// a == b, and both texts on failure.
::testing::AssertionResult same(const tree &a, const tree &b)
{
    if (a == b) {
        return ::testing::AssertionSuccess();
    }
    return ::testing::AssertionFailure() << describe(a) << " differs from " << describe(b);
}

// ---- Hand-built trees ------------------------------------------------------------------------

tree s1024()
{
    return stockham_node({16, 16, 4}, split_order::dit); // stockham-ct.md: greedy_desc(1024)
}
tree s2100()
{
    return stockham_node({7, 5, 5, 4, 3}, split_order::dit); // rader.md section 8, 1031 (b)
}

// A Rader level of form (a) whose transforms are both `inner` (length p - 1), K stated.
tree rader_a(const tree &inner, unsigned k)
{
    return rader_a_node(inner.n + 1, inner, inner, k);
}

// rader.md section 6.2: a transform of length 2q or 4q, q a prime above 64, has the nested
// block of q as pass 1 and the fixed radix after it.
tree nested(const tree &block, unsigned fixed)
{
    return stockham_node({static_cast<unsigned>(block.n), fixed}, split_order::dit, block);
}

// The chain 4079 -> 2039 -> 1019 -> 509 -> 127, all form (a) (rader.md sections 8 and 11), with
// K stated as ceil(log2 M) at every level. If pad509, 509 is form (b) at M = 1024 instead, and
// the chain stops there (form (b) never nests).
tree chain4079(bool pad509)
{
    tree r509;
    if (pad509) {
        r509 = rader_b_node(509, 1024, s1024(), s1024(), 10);
    } else {
        const tree r127 = rader_a(stockham_node({7, 3, 3, 2}, split_order::dit), 7);
        r509 = rader_a(nested(r127, 4), 9); // 508 = [127 4]
    }
    const tree r1019 = rader_a(nested(r509, 2), 10);  // 1018 = [509 2]
    const tree r2039 = rader_a(nested(r1019, 2), 11); // 2038 = [1019 2]
    return rader_a(nested(r2039, 2), 12);             // 4078 = [2039 2]
}

// The chain 2879 -> 1439 -> 719 -> 359 -> 179 -> 89, all form (a), six levels (rader.md
// section 8), the deepest transform 88 = [11 8]; K = ceil(log2 M) at every level.
tree chain2879()
{
    tree r = rader_a(stockham_node({11, 8}, split_order::dit), 7); // 89
    unsigned k = 8;
    while (r.n < 2879) {
        r = rader_a(nested(r, 2), k++);
    }
    return r;
}

tree bluestein1031(unsigned k)
{
    return bluestein_node(1031, 2100, s2100(), s2100(), k);
}

// A convolution whose two transforms differ in depth: 179 form (a), M = 178, K = 8. The first
// transform is 178 = [89 2] with 89 form (a) on 88 = [11 8] (K = 7) as pass 1, the second
// 178 = [89 2] with 89 form (b) at M = 175 = [7 5 5] (K = 8).
tree uneven179()
{
    const tree a89 = rader_a(stockham_node({11, 8}, split_order::dit), 7);
    const tree b89 = rader_b_node(89, 175, stockham_node({7, 5, 5}, split_order::dit),
                                  stockham_node({7, 5, 5}, split_order::dit), 8);
    return rader_a_node(179, nested(a89, 2), nested(b89, 2), 8);
}

// One tree of every kind and option, each a whole tree for its root length.
std::vector<tree> every_kind()
{
    std::vector<tree> out;
    out.push_back(codelet_node(16));
    out.push_back(codelet_node(7));
    out.push_back(direct_node(1));
    out.push_back(direct_node(63));
    out.push_back(s1024());
    out.push_back(stockham_node({4, 16}, split_order::dif, direct_node(16)));        // generic_pass
    out.push_back(stockham_node({16, 4}, split_order::dit, direct_node(16)));        // generic_pass
    out.push_back(stockham_node({11, 4}, split_order::dit));                         // generic 11
    out.push_back(gt_node(gt_variant::scratch, {codelet_node(5), codelet_node(7)})); // 35
    out.push_back(gt_node(gt_variant::direct, {codelet_node(7), direct_node(10)}));  // 70
    out.push_back(
        gt_node(gt_variant::rotated, {codelet_node(3), stockham_node({16, 16}, split_order::dit)}));
    out.push_back(
        gt_node(gt_variant::scratch, {codelet_node(2), codelet_node(3), codelet_node(7)}));
    out.push_back(rader_a(direct_node(42), 6));                        // 43, M = 42 one GENERIC op
    out.push_back(rader_a_node(43, direct_node(42), direct_node(42))); // K unrecorded
    out.push_back(rader_b_node(1031, 2100, s2100(), s2100(), 12, true));            // fused
    out.push_back(nested(rader_a(stockham_node({11, 8}, split_order::dit), 7), 2)); // 178
    out.push_back(bluestein1031(12));
    out.push_back(bluestein_node(1, 1, direct_node(1), direct_node(1), 0));
    out.push_back(adapter_node(adapter_kind::to_scratch, s1024()));
    out.push_back(adapter_node(adapter_kind::in_place_by_copy, bluestein1031(12)));
    out.push_back(chain4079(false));
    out.push_back(chain4079(true));
    out.push_back(chain2879());
    out.push_back(uneven179());
    for (const tree &t : out) {
        require_non_test_tree(t);
    }
    return out;
}

// ---- The text form ---------------------------------------------------------------------------

TEST(Tree, TextFormRoundTrips)
{
    const std::vector<tree> trees = every_kind();
    ASSERT_EQ(trees.size(), 24u);
    for (const tree &t : trees) {
        const std::string s = to_text(t);
        SCOPED_TRACE(s);
        const tree back = from_text(s);
        EXPECT_TRUE(same(back, t));
        EXPECT_EQ(to_text(back), s);
    }
}

// The exact spelling, so a change to the grammar of tree.hpp is a change to this test.
TEST(Tree, TextFormIsTheDocumentedGrammar)
{
    const std::vector<std::pair<tree, std::string>> cases = {
        {codelet_node(16), "codelet 16"},
        {direct_node(1), "direct 1"},
        {s1024(), "stockham 1024 dit [16 16 4]"},
        {stockham_node({4, 16}, split_order::dif, direct_node(16)),
         "stockham 64 dif [4 16] (direct 16)"},
        {gt_node(gt_variant::rotated, {codelet_node(3), stockham_node({16, 16}, split_order::dit)}),
         "gt 768 rotated (codelet 3) (stockham 256 dit [16 16])"},
        {gt_node(gt_variant::direct, {codelet_node(7), direct_node(10)}),
         "gt 70 direct (codelet 7) (direct 10)"},
        {bluestein1031(12), "bluestein 1031 M=2100 K=12 (stockham 2100 dit [7 5 5 4 3]) "
                            "(stockham 2100 dit [7 5 5 4 3])"},
        {rader_b_node(1031, 2100, s2100(), s2100(), 12, true),
         "rader 1031 b M=2100 K=12 fuse (stockham 2100 dit [7 5 5 4 3]) "
         "(stockham 2100 dit [7 5 5 4 3])"},
        {rader_a_node(43, direct_node(42), direct_node(42)),
         "rader 43 a M=42 (direct 42) (direct 42)"},
        {nested(rader_a_node(89, stockham_node({11, 8}, split_order::dit),
                             stockham_node({11, 8}, split_order::dit)),
                2),
         "stockham 178 dit [89 2] (rader 89 a M=88 (stockham 88 dit [11 8]) "
         "(stockham 88 dit [11 8]))"},
        {adapter_node(adapter_kind::in_place_by_copy, s1024()),
         "adapter 1024 in_place_by_copy (stockham 1024 dit [16 16 4])"},
        {adapter_node(adapter_kind::to_scratch, codelet_node(16)),
         "adapter 16 to_scratch (codelet 16)"},
    };
    for (const auto &[t, s] : cases) {
        require_non_test_tree(t);
        EXPECT_EQ(to_text(t), s);
        EXPECT_TRUE(same(from_text(s), t));
    }
}

// A malformed tree is still text: the form is syntax, and validate_tree judges the meaning.
TEST(Tree, TextFormCarriesMalformedTrees)
{
    for (const char *s :
         {"stockham 1023 dit [16 16 4]", "gt 64 scratch (codelet 4) (codelet 16)",
          "rader 1023 a M=7", "stockham 1 dit []", "codelet 0", "adapter 3 to_scratch",
          "gt 35 scratch (codelet 5) (codelet 7) (codelet 7) (codelet 7)"}) {
        SCOPED_TRACE(s);
        const tree t = from_text(s);
        require_non_test_tree(t);
        EXPECT_EQ(to_text(t), s);
    }
}

TEST(Tree, TextFormRejectsWhatIsNotInTheGrammar)
{
    EXPECT_TRUE(same(from_text("codelet 16"), codelet_node(16))); // the control
    // A number one past 2^64 - 1 for n, and one past 2^32 - 1 for a radix and for K.
    const std::string big_n = "direct 18446744073709551616";
    const std::string big_r = "stockham 16 dit [4294967296 4]";
    const std::string big_k = "rader 43 a M=42 K=4294967296 (direct 42) (direct 42)";
    for (const std::string &s :
         std::vector<std::string>{"",
                                  " codelet 16",
                                  "codelet 16 ",
                                  "codelet  16",
                                  "codelet 016",
                                  "codelet +16",
                                  "codelet -16",
                                  "codelet",
                                  "codelet x",
                                  "Codelet 16",
                                  "codlet 16",
                                  "codelet 16\n",
                                  "codelet 16 (",
                                  "codelet 16 ()",
                                  "codelet 16 (codelet 2",
                                  "codelet 16 (codelet 2))",
                                  "codelet 16(codelet 2)",
                                  "codelet 16  (codelet 2)",
                                  "stockham 1024 DIT [16 16 4]",
                                  "stockham 1024 dit 16 16 4",
                                  "stockham 1024 dit [16 16 4",
                                  "stockham 1024 dit [ 16]",
                                  "stockham 1024 dit [16 ]",
                                  "stockham 1024 dit [16,16,4]",
                                  "stockham 1024 [16 16 4]",
                                  "gt 35 (codelet 5) (codelet 7)",
                                  "gt 35 transposed (codelet 5) (codelet 7)",
                                  "rader 43 c M=42 (direct 42) (direct 42)",
                                  "rader 43 a (direct 42) (direct 42)",
                                  "rader 43 a M=42 fuse K=6 (direct 42) (direct 42)",
                                  "rader 43 a M= (direct 42) (direct 42)",
                                  "rader 43 a M=42 K= (direct 42)",
                                  "rader 43 a m=42 (direct 42) (direct 42)",
                                  "rader 43 a M=42 fused (direct 42)",
                                  "bluestein 1031 M=2100 fuse (direct 1) (direct 1)",
                                  "bluestein 1031 (direct 1)",
                                  "adapter 16 (codelet 16)",
                                  "adapter 16 to-scratch (codelet 16)",
                                  big_n,
                                  big_r,
                                  big_k}) {
        SCOPED_TRACE(s);
        EXPECT_THROW(from_text(s), std::invalid_argument);
    }
}

// The nesting limit at its boundary, in both directions: a node may sit under at most 256
// others (the root is at depth 0), so 256 nested adapters around a codelet print and parse, and
// 257 are refused by from_text as text and by to_text as a tree.
TEST(Tree, TextFormNestsAtMost256Deep)
{
    auto text = [](int k) {
        std::string s;
        for (int i = 0; i < k; ++i) {
            s += "adapter 16 to_scratch (";
        }
        return s + "codelet 16" + std::string(static_cast<std::size_t>(k), ')');
    };
    auto built = [](int k) {
        tree t = codelet_node(16);
        for (int i = 0; i < k; ++i) {
            t = adapter_node(adapter_kind::to_scratch, std::move(t));
        }
        return checked(std::move(t));
    };
    const tree at = built(256);
    EXPECT_EQ(to_text(at), text(256));
    EXPECT_TRUE(same(from_text(text(256)), at));
    EXPECT_THROW(from_text(text(257)), std::invalid_argument);
    EXPECT_THROW(to_text(built(257)), std::invalid_argument);
}

// A tree with a field its kind does not use set away from its default, or an out-of-range kind,
// has no text that parses back to it, so to_text refuses it.
TEST(Tree, TextFormRefusesFieldsItCannotPrint)
{
    std::vector<tree> bad(8, codelet_node(16));
    bad[0].radices = {16};
    bad[1].m = 16;
    bad[2].kernel_depth = 4;
    bad[3].fuse = true;
    bad[4].order = split_order::dif;
    bad[5].variant = gt_variant::rotated;
    bad[6].adapter = adapter_kind::in_place_by_copy;
    bad[7].kind = static_cast<candidate>(9);
    tree blue = bluestein1031(12);
    blue.fuse = true; // Bluestein has no fuse
    bad.push_back(blue);
    tree gt = gt_node(gt_variant::scratch, {codelet_node(5), codelet_node(7)});
    gt.order = split_order::dif;
    bad.push_back(gt);
    tree ct = s1024();
    ct.variant = static_cast<gt_variant>(3);
    bad.push_back(ct);
    tree inner = s1024();
    inner.order = static_cast<split_order>(2);
    bad.push_back(adapter_node(adapter_kind::to_scratch, inner)); // deep in a child
    EXPECT_NO_THROW(to_text(codelet_node(16)));                   // the control
    for (const tree &t : bad) {
        require_non_test_tree(t);
        EXPECT_THROW(to_text(t), std::invalid_argument);
    }
}

// ---- Building trees --------------------------------------------------------------------------

TEST(Tree, MakeFunctionsFillTheirKind)
{
    for (const tree &t : {s1024(), s2100(), direct_node(42), codelet_node(5), codelet_node(7)}) {
        require_non_test_tree(t);
    }
    const tree s = s1024();
    EXPECT_EQ(s.kind, candidate::cooley_tukey);
    EXPECT_EQ(s.n, 1024u);
    EXPECT_TRUE(s.children.empty());
    const tree g = gt_node(gt_variant::scratch, {codelet_node(5), codelet_node(7)});
    EXPECT_EQ(g.kind, candidate::good_thomas);
    EXPECT_EQ(g.n, 35u);
    const tree a = rader_a(direct_node(42), 6);
    EXPECT_EQ(a.kind, candidate::rader_unpadded);
    EXPECT_EQ(a.n, 43u);
    EXPECT_EQ(a.m, 42u);
    EXPECT_EQ(a.kernel_depth, 6u);
    const tree b = rader_b_node(1031, 2100, s2100(), s2100());
    EXPECT_EQ(b.kind, candidate::rader_padded);
    EXPECT_FALSE(b.kernel_depth.has_value());
    const tree ad = adapter_node(adapter_kind::in_place_by_copy, s1024());
    EXPECT_EQ(ad.kind, candidate::adapter);
    EXPECT_EQ(ad.n, 1024u);
    EXPECT_TRUE(same(tree{}, direct_node(1))); // the default tree is the length-1 identity
    EXPECT_THROW(stockham_node({65536, 65536, 65536, 65536, 2}, split_order::dit),
                 std::invalid_argument); // 2^65
}

// stockham_passes_node writes each split in its one form (tree.hpp): the children as given only
// when a twiddled pass is not the default.
TEST(Tree, StockhamPassesNodeIsCanonical)
{
    for (std::uint64_t n : {44u, 178u, 1024u}) {
        fcp::prereg::require_non_test(n);
    }
    const tree c2 = codelet_node(2);
    const tree c4 = codelet_node(4);
    const tree c16 = codelet_node(16);
    const tree d16 = direct_node(16);
    const tree r89 = rader_a(stockham_node({11, 8}, split_order::dit), 7);
    EXPECT_FALSE(is_default_pass(d16));
    EXPECT_TRUE(is_default_pass(c16));
    EXPECT_TRUE(is_default_pass(direct_node(11)));
    EXPECT_FALSE(is_default_pass(r89));

    const auto dit = split_order::dit;
    const auto dif = split_order::dif;
    EXPECT_TRUE(same(stockham_passes_node({16, 16, 4}, dit, {c16, c16, c4}), s1024()));
    EXPECT_TRUE(same(stockham_passes_node({11, 4}, dif, {direct_node(11), c4}),
                     stockham_node({11, 4}, dif)));
    // Only the twiddle-free pass is not the default: one child (pass 1 under DIT, k under DIF).
    EXPECT_TRUE(same(stockham_passes_node({16, 16, 4}, dit, {d16, c16, c4}),
                     stockham_node({16, 16, 4}, dit, d16)));
    EXPECT_TRUE(
        same(stockham_passes_node({2, 89}, dif, {c2, r89}), stockham_node({2, 89}, dif, r89)));
    // A twiddled pass is not the default: all of them, and the validator accepts the tree.
    for (const tree &t : {stockham_passes_node({16, 16, 4}, dif, {d16, c16, c4}),
                          stockham_passes_node({2, 89}, dit, {c2, r89}),
                          stockham_passes_node({89, 2}, dif, {r89, c2})}) {
        EXPECT_EQ(t.children.size(), t.radices.size());
        EXPECT_NO_THROW(validate_tree(t)) << to_text(t);
        EXPECT_TRUE(same(from_text(to_text(t)), t));
    }
    // The depth takes the deepest child: c(178) + E(89) = 8 + 21, as for [89 2] above.
    EXPECT_EQ(accuracy_depth(stockham_passes_node({2, 89}, dit, {c2, r89})), 29u);
    EXPECT_THROW(stockham_passes_node({16, 16, 4}, dit, {c16, c16}), std::invalid_argument);
}

// The tree of each Stockham plan the M1 lowering writes (planner.hpp, stockham_options).
TEST(Tree, StockhamTreeOfTheM1Lowering)
{
    for (std::uint64_t n : {1u, 16u, 44u, 1023u, 1024u}) {
        fcp::prereg::require_non_test(n);
    }
    const std::vector<unsigned> none;
    const std::vector<unsigned> r16{16};
    const std::vector<unsigned> r1024{16, 16, 4};
    const std::vector<unsigned> r44{4, 11};
    EXPECT_TRUE(same(stockham_tree(1, none, split_order::dit, false), direct_node(1)));
    EXPECT_TRUE(same(stockham_tree(16, r16, split_order::dit, false), codelet_node(16)));
    EXPECT_TRUE(same(stockham_tree(16, r16, split_order::dif, true), direct_node(16)));
    EXPECT_TRUE(same(stockham_tree(1024, r1024, split_order::dit, false), s1024()));
    EXPECT_TRUE(same(stockham_tree(1024, r1024, split_order::dit, true),
                     stockham_node({16, 16, 4}, split_order::dit, direct_node(16))));
    EXPECT_TRUE(same(stockham_tree(1024, r1024, split_order::dif, true),
                     stockham_node({16, 16, 4}, split_order::dif, direct_node(4))));
    // 11 has no codelet: GENERIC already, so generic_pass adds no child.
    EXPECT_TRUE(same(stockham_tree(44, r44, split_order::dif, true),
                     stockham_node({4, 11}, split_order::dif)));
    EXPECT_THROW(stockham_tree(1023, r1024, split_order::dit, false), std::invalid_argument);
    EXPECT_THROW(stockham_tree(1, r16, split_order::dit, false), std::invalid_argument);
}

// ---- The accuracy depth L (decision D3) ------------------------------------------------------

// Each L by hand from tree.hpp's rule, d = ceil(log2 n) + extra; c(x) is ceil(log2 x).
TEST(Tree, AccuracyDepthTable)
{
    struct row {
        tree t;
        unsigned L;
    };
    const std::vector<row> table = {
        // Stockham 1024: c(1024) = 10, no child.
        {s1024(), 10},
        // A single codelet: c(16) = 4, c(7) = 3. The direct DFT: c(63) = 6, c(1) = 0.
        {codelet_node(16), 4},
        {codelet_node(7), 3},
        {direct_node(63), 6},
        {direct_node(1), 0},
        // A generic pass child adds nothing: c(1024) = 10.
        {stockham_node({16, 16, 4}, split_order::dit, direct_node(16)), 10},
        // Good-Thomas with leaves: c(35) = 6 + max(0, 0).
        {gt_node(gt_variant::scratch, {codelet_node(5), codelet_node(7)}), 6},
        // Good-Thomas with a Stockham child: c(768) = 10 + max(0, 0).
        {gt_node(gt_variant::scratch, {codelet_node(3), stockham_node({16, 16}, split_order::dit)}),
         10},
        // Bluestein 1031 at M = 2100, K = 12: c(1031) + c(2100) + K + c(2100) = 11 + 12 + 12 + 12.
        {bluestein1031(12), 47},
        // K counts once: 11 + 12 + 15 + 12.
        {bluestein1031(15), 50},
        // Rader (b) 1031 at M = 2100, fused, K = 12: the same 47 (11 + 3 * 12, the smooth-M
        // figure).
        {rader_b_node(1031, 2100, s2100(), s2100(), 12, true), 47},
        // An adapter passes its child's d through.
        {adapter_node(adapter_kind::in_place_by_copy, bluestein1031(12)), 47},
        {adapter_node(adapter_kind::to_scratch, s1024()), 10},
        // A nested block as pass 1: 178 = [89 2], 89 form (a) on 88 = [11 8], K = 7:
        // c(178) + (c(88) + 7 + c(88)) = 8 + (7 + 7 + 7) = 29.
        {nested(rader_a(stockham_node({11, 8}, split_order::dit), 7), 2), 29},
        // Good-Thomas over a convolution: 2062 = 2 x 1031, the factor Rader (b) as above:
        // c(2062) + max(0, 12 + 12 + 12) = 12 + 36 = 48.
        {gt_node(gt_variant::scratch,
                 {codelet_node(2), rader_b_node(1031, 2100, s2100(), s2100(), 12)}),
         48},
        // 4079, form (a) all the way down to 127 (5 levels). Write E(q) = extra(rader q) and
        // T(N) = c(N) + E(nested block) for each transform; K = c(M) at every level.
        //   E(127)  = 2*c(126) + 7            = 2*7 + 7     = 21
        //   T(508)  = 9 + 21 = 30;    E(509)  = 2*30 + 9    = 69
        //   T(1018) = 10 + 69 = 79;   E(1019) = 2*79 + 10   = 168
        //   T(2038) = 11 + 168 = 179; E(2039) = 2*179 + 11  = 369
        //   T(4078) = 12 + 369 = 381; E(4079) = 2*381 + 12  = 774;   L = c(4079) + 774 = 786
        {chain4079(false), 786},
        // 4079 with 509 padded (form (b), M = 1024 = [16 16 4], K = 10), so the chain stops there:
        //   E(509)  = 10 + 10 + 10 = 30
        //   T(1018) = 10 + 30 = 40;   E(1019) = 2*40 + 10   = 90
        //   T(2038) = 11 + 90 = 101;  E(2039) = 2*101 + 11  = 213
        //   T(4078) = 12 + 213 = 225; E(4079) = 2*225 + 12  = 462;   L = 12 + 462 = 474
        {chain4079(true), 474},
        // 2879 -> 1439 -> 719 -> 359 -> 179 -> 89 (6 levels), K = c(M):
        //   E(89)   = 2*c(88) + 7              = 21
        //   T(178)  = 8 + 21 = 29;     E(179)  = 2*29 + 8    = 66
        //   T(358)  = 9 + 66 = 75;     E(359)  = 2*75 + 9    = 159
        //   T(718)  = 10 + 159 = 169;  E(719)  = 2*169 + 10  = 348
        //   T(1438) = 11 + 348 = 359;  E(1439) = 2*359 + 11  = 729
        //   T(2878) = 12 + 729 = 741;  E(2879) = 2*741 + 12  = 1494;  L = 12 + 1494 = 1506
        {chain2879(), 1506},
        // Two transforms of different depth, so the sum d(first) + K + d(second) itself is
        // pinned: 179 form (a), M = 178, K = 8 (uneven179):
        //   first  = 178 = [89 2], 89 (a) on 88, K = 7:      d = c(178) + (7 + 7 + 7) = 29
        //   second = 178 = [89 2], 89 (b) at M = 175, K = 8: d = c(178) + (8 + 8 + 8) = 32
        //   L = c(179) + 29 + 8 + 32 = 8 + 69 = 77
        // (2*max(d) + K would give 80, the first transform twice 74, the second twice 80).
        {uneven179(), 77},
    };
    for (const row &r : table) {
        require_non_test_tree(r.t);
        EXPECT_EQ(accuracy_depth(r.t), r.L) << to_text(r.t);
    }
}

TEST(Tree, AccuracyDepthNeedsEveryK)
{
    const tree known = checked(bluestein1031(12));
    EXPECT_EQ(accuracy_depth(known), 47u); // the control
    EXPECT_THROW(accuracy_depth(bluestein_node(1031, 2100, s2100(), s2100())),
                 std::invalid_argument);
    tree deep = chain4079(false);
    // 1019, inside 2039's first transform, inside 4079's second.
    deep.children[1].children[0].children[0].children[0].kernel_depth.reset();
    EXPECT_THROW(accuracy_depth(checked(deep)), std::invalid_argument);
    tree one = known;
    one.children.pop_back();
    EXPECT_THROW(accuracy_depth(one), std::invalid_argument);
    EXPECT_THROW(accuracy_depth(checked(codelet_node(0))), std::invalid_argument);
    tree lone = checked(adapter_node(adapter_kind::to_scratch, s1024()));
    lone.children.clear();
    EXPECT_THROW(accuracy_depth(lone), std::invalid_argument);
}

// M1's values are unchanged: the tree of every Stockham plan the M1 lowering writes for a
// non-test 7-smooth n <= 4096 has the L of planner.hpp's accuracy_depth(n), ceil(log2 n). One
// aggregate case; it builds trees only and prints nothing per length.
TEST(Tree, StockhamTreesKeepTheM1Depth)
{
    std::size_t trees = 0;
    std::size_t failed = 0;
    std::vector<std::string> failures; // the first few, reported once at the end
    for (std::uint64_t n = 1; n <= 4096; ++n) {
        if (!is_smooth7(n) || fcp::prereg::is_test_length(n)) {
            continue;
        }
        std::vector<std::vector<unsigned>> orders{{}};
        if (n > 1) {
            orders = {greedy_desc(n), greedy_asc(n), primes_asc(n)};
        }
        for (const auto &order : orders) {
            for (split_order o : {split_order::dit, split_order::dif}) {
                for (bool generic : {false, true}) {
                    const tree t = stockham_tree(n, order, o, generic);
                    ++trees;
                    if (accuracy_depth(t) != accuracy_depth(n)) {
                        ++failed;
                        if (failures.size() < 8) {
                            failures.push_back(to_text(t));
                        }
                    }
                }
            }
        }
    }
    // n = 1: 2 x 2; the other 193 non-test 7-smooth n <= 4096: 3 orders x 2 x 2.
    EXPECT_EQ(trees, 2320u);
    EXPECT_EQ(failed, 0u) << "the first: " << (failures.empty() ? "" : failures[0]);
}

} // namespace
