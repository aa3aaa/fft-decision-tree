// B0 (fcp/planner/b0.hpp; docs/planners/b0.md), the report's decision tree: its whole tree at the
// 20 train lengths of docs/prereg.md section 2, and its rules at every length up to 4096 and at all
// the pre-registered ones.
//
// docs/prereg.md section 2 (deviation 1): the cases that take every N up to 4096, or all the
// pre-registered lengths, have test lengths among their roots. Each is one large fixed aggregate,
// plans only, and reports counts, never a length.
#include "baseline_checks.hpp"

#include "fcp/planner/b0.hpp"
#include "fcp/planner/b1prime.hpp"
#include "fcp/planner/baselines.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/tree.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using namespace fcp;
using namespace fcp::planner;
using test::fails;
using test::text_without_k;

// ---- The pin ------------------------------------------------------------------------------------

// The trees were worked out by hand from the rules of docs/planners/b0.md before any B0 code
// existed, and written down here in tree.hpp's text form; no planner printed them. Four lengths of
// each class, ranks 1, 10, 20 and 30 of its train list (docs/prereg.md section 2).
//
// A Cooley-Tukey split N1 x N2 is the passes of N2 and then the N1 butterflies over them (DIT), so
// 16 = 2 x 8 is [8 2]. K, which the kernel FFT's planner sets, is left out.
struct pin {
    std::uint64_t n;
    std::string_view tree;
};
constexpr std::array<pin, 20> kPins = {{
    {10, "gt 10 scratch (codelet 2) (codelet 5)"},
    {245, "gt 245 scratch (codelet 5) (stockham 49 dit [7 7])"},
    {10368, "gt 10368 scratch (stockham 128 dit [8 2 2 2 2]) (stockham 81 dit [3 3 3 3])"},
    {500000, "gt 500000 scratch (stockham 32 dit [8 2 2]) (stockham 15625 dit [5 5 5 5 5 5])"},
    {42, "gt 42 scratch (codelet 2) (gt 21 scratch (codelet 3) (codelet 7))"},
    {720, "gt 720 scratch (stockham 16 dit [8 2]) (gt 45 scratch (stockham 9 dit [3 3]) "
          "(codelet 5))"},
    {21168, "gt 21168 scratch (stockham 16 dit [8 2]) (gt 1323 scratch (stockham 27 dit [3 3 3]) "
            "(stockham 49 dit [7 7]))"},
    {714420, "gt 714420 scratch (codelet 4) (gt 178605 scratch (stockham 729 dit [3 3 3 3 3 3]) "
             "(gt 245 scratch (codelet 5) (stockham 49 dit [7 7])))"},
    {11, "rader 11 a M=10 (gt 10 scratch (codelet 2) (codelet 5)) (gt 10 scratch (codelet 2) "
         "(codelet 5))"},
    {421, "rader 421 a M=420 (gt 420 scratch (codelet 4) (gt 105 scratch (codelet 3) (gt 35 "
          "scratch (codelet 5) (codelet 7)))) (gt 420 scratch (codelet 4) (gt 105 scratch "
          "(codelet 3) (gt 35 scratch (codelet 5) (codelet 7))))"},
    {13721, "rader 13721 a M=13720 (gt 13720 scratch (codelet 8) (gt 1715 scratch (codelet 5) "
            "(stockham 343 dit [7 7 7]))) (gt 13720 scratch (codelet 8) (gt 1715 scratch (codelet"
            " 5) (stockham 343 dit [7 7 7])))"},
    {604801, "rader 604801 a M=604800 (gt 604800 scratch (stockham 128 dit [8 2 2 2 2]) (gt 4725 "
             "scratch (stockham 27 dit [3 3 3]) (gt 175 scratch (stockham 25 dit [5 5]) (codelet "
             "7)))) (gt 604800 scratch (stockham 128 dit [8 2 2 2 2]) (gt 4725 scratch (stockham "
             "27 dit [3 3 3]) (gt 175 scratch (stockham 25 dit [5 5]) (codelet 7))))"},
    {23, "bluestein 23 M=64 (stockham 64 dit [8 2 2 2]) (stockham 64 dit [8 2 2 2])"},
    {839, "bluestein 839 M=2048 (stockham 2048 dit [8 2 2 2 2 2 2 2 2]) (stockham 2048 dit [8 2"
          " 2 2 2 2 2 2 2])"},
    {27239, "bluestein 27239 M=65536 (stockham 65536 dit [8 2 2 2 2 2 2 2 2 2 2 2 2 2]) (stockham"
            " 65536 dit [8 2 2 2 2 2 2 2 2 2 2 2 2 2])"},
    {785033, "bluestein 785033 M=2097152 (stockham 2097152 dit [8 2 2 2 2 2 2 2 2 2 2 2 2 2 2 2 2 "
             "2 2]) (stockham 2097152 dit [8 2 2 2 2 2 2 2 2 2 2 2 2 2 2 2 2 2 2])"},
    {26, "gt 26 scratch (codelet 2) (rader 13 a M=12 (gt 12 scratch (codelet 4) (codelet 3)) "
         "(gt 12 scratch (codelet 4) (codelet 3)))"},
    {804, "gt 804 scratch (codelet 4) (gt 201 scratch (codelet 3) (bluestein 67 M=256 (stockham"
          " 256 dit [8 2 2 2 2 2]) (stockham 256 dit [8 2 2 2 2 2])))"},
    {20813, "gt 20813 scratch (rader 13 a M=12 (gt 12 scratch (codelet 4) (codelet 3)) (gt 12 "
            "scratch (codelet 4) (codelet 3))) (rader 1601 a M=1600 (gt 1600 scratch (stockham 64"
            " dit [8 2 2 2]) (stockham 25 dit [5 5])) (gt 1600 scratch (stockham 64 dit [8 2 2 "
            "2]) (stockham 25 dit [5 5])))"},
    {555179, "gt 555179 scratch (rader 31 a M=30 (gt 30 scratch (codelet 2) (gt 15 scratch "
             "(codelet 3) (codelet 5))) (gt 30 scratch (codelet 2) (gt 15 scratch (codelet 3) "
             "(codelet 5)))) (bluestein 17909 M=65536 (stockham 65536 dit [8 2 2 2 2 2 2 2 2 2 2 2"
             " 2 2]) (stockham 65536 dit [8 2 2 2 2 2 2 2 2 2 2 2 2 2]))"},
}};

TEST(B0, PinnedTrees)
{
    for (const pin &at : kPins) {
        prereg::require_non_test(at.n);
        EXPECT_EQ(text_without_k(b0_tree(at.n)), at.tree) << at.n;
    }
}

TEST(B0, PinnedTreesHaveAPlanInEveryMode)
{
    for (const pin &at : kPins) {
        prereg::require_non_test(at.n);
        for (const bool in_place : {false, true}) {
            EXPECT_TRUE(lowerable(b0_tree(at.n), in_place)) << at.n;
        }
    }
    for (const std::uint64_t n : {std::uint64_t{26}, std::uint64_t{804}, std::uint64_t{20813}}) {
        for (const bool inverse : {false, true}) {
            for (const bool in_place : {false, true}) {
                const planned_tree p = b0(n, inverse, in_place);
                EXPECT_EQ(p.chosen, b0_tree(n));
                EXPECT_EQ(p.plan.n, n);
                const test::loaded_plan loaded(format::serialize(p.plan));
                EXPECT_EQ(loaded.status(), FCP_OK) << n;
            }
        }
    }
}

// ---- The rules ----------------------------------------------------------------------------------

// The rules again, read off a finished tree with trial division alone. It uses no planner code but
// the tree type, so it and b0.cpp can only agree by both following docs/planners/b0.md.
std::uint64_t smallest_prime(std::uint64_t n)
{
    for (std::uint64_t p = 2; p * p <= n; ++p) {
        if (n % p == 0) {
            return p;
        }
    }
    return n;
}

bool only_small_primes(std::uint64_t n) // none above 7
{
    while (n > 1) {
        const std::uint64_t p = smallest_prime(n);
        if (p > 7) {
            return false;
        }
        n /= p;
    }
    return true;
}

bool two_equal_children(const tree &t, std::uint64_t length)
{
    return t.children.size() == 2 && t.m == length && t.children[0].n == length &&
           t.children[0] == t.children[1];
}

// Which question of the tree decided a node: what a case has seen.
enum class rule { module, rader, bluestein, prime_power, coprime };

bool follows_the_rules(const tree &t, std::set<rule> &seen)
{
    const std::uint64_t n = t.n;
    if (n <= 8) {
        seen.insert(rule::module);
        const bool codelet = n != 1 && n != 6; // the two lengths up to 8 that have none
        return t.kind == (codelet ? candidate::codelet : candidate::direct) && t.children.empty();
    }
    const std::uint64_t p = smallest_prime(n);
    if (p == n) {
        if (only_small_primes(n - 1)) {
            seen.insert(rule::rader);
            return t.kind == candidate::rader_unpadded && two_equal_children(t, n - 1) &&
                   follows_the_rules(t.children[0], seen);
        }
        seen.insert(rule::bluestein);
        std::uint64_t m = 1;
        while (m < 2 * n - 1) {
            m *= 2;
        }
        return t.kind == candidate::bluestein && two_equal_children(t, m) &&
               follows_the_rules(t.children[0], seen);
    }
    std::uint64_t power = 1;
    std::uint64_t rest = n;
    while (rest % p == 0) {
        rest /= p;
        power *= p;
    }
    if (rest == 1) {
        // N1 = p and N2 = n / p, over and over, until what is left is at most 8 or p itself.
        seen.insert(rule::prime_power);
        if (t.kind != candidate::cooley_tukey || t.order != split_order::dit) {
            return false;
        }
        std::uint64_t left = n;
        for (std::size_t i = t.radices.size(); i-- > 0;) {
            const std::uint64_t want = left <= 8 ? left : p;
            if (t.radices[i] != want) {
                return false;
            }
            left /= want;
        }
        if (left != 1) {
            return false;
        }
        if (p <= 7) {
            return t.children.empty(); // every pass is its codelet
        }
        if (t.children.size() != t.radices.size()) {
            return false;
        }
        for (const tree &pass : t.children) {
            if (pass.n != p || !follows_the_rules(pass, seen)) {
                return false;
            }
        }
        return true;
    }
    seen.insert(rule::coprime);
    return t.kind == candidate::good_thomas && t.variant == gt_variant::scratch &&
           t.children.size() == 2 && t.children[0].n == power && t.children[1].n == rest &&
           follows_the_rules(t.children[0], seen) && follows_the_rules(t.children[1], seen);
}

const std::set<rule> kEveryRule = {rule::module, rule::rader, rule::bluestein, rule::prime_power,
                                   rule::coprime};

TEST(B0, FollowsTheRulesAtThePins)
{
    // The pins as they are written above, so the two readings of the rules check each other.
    std::set<rule> seen;
    for (const pin &at : kPins) {
        prereg::require_non_test(at.n);
        const tree t = from_text(at.tree);
        EXPECT_EQ(t.n, at.n);
        EXPECT_TRUE(follows_the_rules(t, seen)) << at.n;
    }
    EXPECT_EQ(seen, kEveryRule);
}

TEST(B0, FollowsTheRulesTo4096)
{
    std::set<rule> seen;
    std::size_t wrong = 0;
    std::size_t without_plan = 0;
    for (std::uint64_t n = 1; n <= 4096; ++n) {
        wrong += fails([&] {
            const tree t = b0_tree(n);
            return t.n == n && follows_the_rules(t, seen);
        });
        without_plan += fails([&] {
            const tree t = b0_tree(n);
            return lowerable(t, false) && lowerable(t, true);
        });
    }
    EXPECT_EQ(wrong, 0u);
    EXPECT_EQ(without_plan, 0u);
    EXPECT_EQ(seen, kEveryRule);
}

TEST(B0, FollowsTheRulesAtEveryPreregLength)
{
    std::set<rule> seen;
    std::size_t lengths = 0;
    std::size_t wrong = 0;
    for (const auto &row : prereg::lengths()) {
        ++lengths;
        wrong += fails([&] {
            const tree t = b0_tree(row.first);
            return t.n == row.first && follows_the_rules(t, seen);
        });
    }
    EXPECT_EQ(lengths, 406u);
    EXPECT_EQ(wrong, 0u);
    EXPECT_EQ(seen, kEveryRule);
}

// The check above is not vacuous: one wrong answer to each question, at train or unlisted lengths.
TEST(B0, WrongTreesAreRefused)
{
    constexpr std::array<std::string_view, 14> kWrong = {
        "direct 8",                                          // a module is the codelet
        "stockham 8 dit [4 2]",                              // and no split
        "stockham 10 dit [5 2]",                             // coprime: Good-Thomas
        "gt 10 scratch (codelet 5) (codelet 2)",             // the smallest prime first
        "gt 42 scratch (codelet 2) (codelet 3) (codelet 7)", // two parts
        "gt 42 scratch (direct 6) (codelet 7)",              // the first is a prime power
        "stockham 81 dit [3 3 9]",                           // one prime at a time
        "stockham 64 dit [2 2 2 8]",                         // the module first
        "stockham 64 dit [2 2 2 2 2 2]",                     // down to 8, not 2
        "direct 11",                                         // no prime above 8 is a module
        "bluestein 11 M=32 (stockham 32 dit [8 2 2]) (stockham 32 dit [8 2 2])", // 10 is smooth
        "rader 11 b M=20 (gt 20 scratch (codelet 4) (codelet 5)) (gt 20 scratch (codelet 4) "
        "(codelet 5))", // unpadded
        "rader 23 a M=22 (gt 22 scratch (codelet 2) (direct 11)) (gt 22 scratch (codelet 2) "
        "(direct 11))", // 22 is not
        "bluestein 23 M=128 (stockham 128 dit [8 2 2 2 2]) (stockham 128 dit [8 2 2 2 2])",
    };
    for (const std::string_view text : kWrong) {
        std::set<rule> seen;
        EXPECT_FALSE(follows_the_rules(from_text(text), seen)) << text;
    }
}

// What the rules leave open is what B1' does (docs/planners/b1prime.md section 3): DIT, the variant
// scratch and one tree for both transforms, all checked above, and the kernel folded in where the
// second transform's pass 1 is a codelet. Among Rader nodes that is the Fermat primes.
TEST(B0, FoldsTheKernelWhereB1primeDoes)
{
    for (const std::uint64_t p : {std::uint64_t{257}, std::uint64_t{65537}}) {
        prereg::require_non_test(p);
        const tree t = b0_tree(p);
        EXPECT_EQ(t.kind, candidate::rader_unpadded);
        EXPECT_TRUE(t.fuse) << p;
    }
    prereg::require_non_test(11);
    EXPECT_FALSE(b0_tree(11).fuse); // its transforms are Good-Thomas
}

TEST(B0, LengthsOutsideTheRangeAndTheCaps)
{
    const std::uint64_t cap = std::uint64_t{1} << 28;
    for (const std::uint64_t n : {std::uint64_t{0}, cap + 1}) {
        prereg::require_non_test(n);
        EXPECT_THROW(b0_tree(n), std::invalid_argument);
        EXPECT_THROW(b0(n, false, false), std::invalid_argument);
    }
    prereg::require_non_test(1);
    EXPECT_EQ(b0_tree(1), direct_node(1));
    // The first prime above 2^27. Its N - 1 is not smooth, and 2^28 is too short for Bluestein.
    const std::uint64_t prime = cap / 2 + 29;
    prereg::require_non_test(prime);
    EXPECT_THROW(b0_tree(prime), unlowerable);
}

// ---- The pre-registered lengths -----------------------------------------------------------------

// All 406, by arithmetic on their trees. B0ExitFull plans them.
TEST(B0, EveryPreregLengthIsLowerable)
{
    test::every_prereg_length_is_lowerable(b0_tree);
}

TEST(B0ExitFull, PlansEveryPreregLengthPart1)
{
    test::plans_prereg_lengths("B0", 0, 102, 61);
}

TEST(B0ExitFull, PlansEveryPreregLengthPart2)
{
    test::plans_prereg_lengths("B0", 1, 102, 57);
}

TEST(B0ExitFull, PlansEveryPreregLengthPart3)
{
    test::plans_prereg_lengths("B0", 2, 101, 60);
}

TEST(B0ExitFull, PlansEveryPreregLengthPart4)
{
    test::plans_prereg_lengths("B0", 3, 101, 60);
}

} // namespace
