// B1 (fcp/planner/b1.hpp; docs/planners/b1.md): the report's cost formulas at values worked out by
// hand, the DP's minima against an enumeration that uses neither it nor candidates.cpp, the trees
// it chooses, and the differences between the formulas and exact counts that docs/plan.md's
// appendix lists.
//
// docs/prereg.md section 2 (deviation 1): the cases that take every N up to 4096, or all the
// pre-registered lengths, have test lengths among their roots. Each is one large fixed aggregate,
// plans only, and reports counts, never a length. The appendix's cases over powers of two, coprime
// splits and primes are formulas alone: no planner call at a test length.
#include "baseline_checks.hpp"
#include "report_costs.hpp"

#include "fcp/planner/b1.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/counts.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/tree.hpp"
#include "prereg_lengths.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::planner;
using test::fails;
using test::text_without_k;

using lengths_t = std::vector<std::uint64_t>;

// Trial division, so that the enumerations below share no number theory with the planner.
bool is_prime_by_trial(std::uint64_t n)
{
    for (std::uint64_t p = 2; p * p <= n; ++p) {
        if (n % p == 0) {
            return false;
        }
    }
    return n >= 2;
}

unsigned log2_up(std::uint64_t n)
{
    unsigned k = 0;
    while ((std::uint64_t{1} << k) < n) {
        ++k;
    }
    return k;
}

// ---- The formulas -------------------------------------------------------------------------------

TEST(ReportCosts, StagesAtHandValues)
{
    // 6 and 2 real operations: a radix-r butterfly has r(r - 1) additions and r - 1 twiddles.
    EXPECT_EQ(report::butterfly(2), 4u);
    EXPECT_EQ(report::twiddles(2), 6u);
    EXPECT_EQ(report::butterfly(5), 40u);
    EXPECT_EQ(report::twiddles(5), 24u);
    EXPECT_EQ(report::stage(2, 2), 10u);
    EXPECT_EQ(report::stage(64, 2), 5u * 64);
    EXPECT_EQ(report::stage(64, 4), 672u);      // 64 (8 + 4 - 1.5)
    EXPECT_EQ(report::stage(10, 5), 128u);      // 10 (10 + 4 - 1.2)
    EXPECT_EQ(report::stage(10368, 3), 82944u); // 10368 * 8
    EXPECT_EQ(report::stage(26, 13), 768u);     // 2 (2*13*12 + 6*12)
}

TEST(ReportCosts, DirectAndGoodThomasAtHandValues)
{
    EXPECT_EQ(report::direct_dft(1), 6u); // one multiplication
    EXPECT_EQ(report::direct_dft(2), 28u);
    EXPECT_EQ(report::direct_dft(11), 946u);
    EXPECT_EQ(report::direct_dft(23), 4186u);
    const lengths_t ten = {2, 5};
    EXPECT_EQ(report::good_thomas(ten), 520u); // 8*10*7 - 2*2*10
    const lengths_t forty_two = {2, 3, 7};
    EXPECT_EQ(report::good_thomas(forty_two), 3780u); // 8*42*12 - 2*3*42
}

TEST(ReportCosts, ConvolutionsAtHandValues)
{
    struct row {
        std::uint64_t p, rader_length, rader, bluestein_length, bluestein;
    };
    // 257 is a prime where 2p - 1 = 513 needs twice the length that 2p - 3 = 511 does.
    constexpr std::array<row, 6> kRows = {{
        {11, 32, 1832, 32, 1924},
        {23, 64, 4312, 64, 4500},
        {89, 256, 22368, 256, 23084},
        {257, 512, 50176, 1024, 111628},
        {1031, 4096, 520216, 4096, 528468},
        {13721, 32768, 5166688, 32768, 5276460},
    }};
    for (const row &r : kRows) {
        prereg::require_non_test(r.p);
        EXPECT_EQ(report::rader_length(r.p), r.rader_length) << r.p;
        EXPECT_EQ(report::rader_padded(r.p), r.rader) << r.p;
        EXPECT_EQ(report::bluestein_length(r.p), r.bluestein_length) << r.p;
        EXPECT_EQ(report::bluestein(r.p), r.bluestein) << r.p;
    }
}

// The two transforms inside a convolution are charged 5 L log2(L) each, which is what the radix-2
// stages of that length cost. So the plan B1 makes for L is the one the formula charged.
TEST(ReportCosts, ConvolutionsChargeTwoRadix2Transforms)
{
    for (const std::uint64_t p : {std::uint64_t{11}, std::uint64_t{89}, std::uint64_t{13721}}) {
        prereg::require_non_test(p);
        const std::uint64_t l = report::rader_length(p);
        const std::uint64_t m = report::bluestein_length(p);
        EXPECT_EQ(report::rader_padded(p),
                  2 * log2_up(l) * report::stage(l, 2) + 6 * l + 4 * p - 4);
        EXPECT_EQ(report::bluestein(p), 2 * log2_up(m) * report::stage(m, 2) + 6 * m + 12 * p);
    }
}

// ---- The minimum --------------------------------------------------------------------------------

// Every way to write n as a product of factors above 1 in descending order, n itself included.
void products(std::uint64_t n, std::uint64_t largest, lengths_t &so_far,
              const std::function<void(const lengths_t &)> &use)
{
    if (n == 1) {
        use(so_far);
        return;
    }
    for (std::uint64_t d = 2; d <= std::min(n, largest); ++d) {
        if (n % d == 0) {
            so_far.push_back(d);
            products(n / d, d, so_far, use);
            so_far.pop_back();
        }
    }
}

bool pairwise_coprime(const lengths_t &factors)
{
    for (std::size_t i = 0; i < factors.size(); ++i) {
        for (std::size_t j = 0; j < i; ++j) {
            if (std::gcd(factors[i], factors[j]) != 1) {
                return false;
            }
        }
    }
    return true;
}

std::uint64_t cheapest_prime(std::uint64_t p) // above 8
{
    const std::uint64_t convolution = std::min(report::rader_padded(p), report::bluestein(p));
    return p <= 64 ? std::min(report::direct_dft(p), convolution) : convolution;
}

// The least that the formulas charge over every algorithm of docs/planners/b1.md section 2: no
// order, no recursion over lengths and no tree. `good_thomas` is the least of Good-Thomas alone.
struct least {
    std::uint64_t any = ~std::uint64_t{0};
    std::uint64_t good_thomas = ~std::uint64_t{0};
};
least cheapest(std::uint64_t n)
{
    least out;
    if (n > 8 && is_prime_by_trial(n)) {
        out.any = cheapest_prime(n);
        return out;
    }
    lengths_t so_far;
    products(n, n, so_far, [&](const lengths_t &factors) {
        if (factors.size() >= 2 && pairwise_coprime(factors)) {
            out.good_thomas = std::min(out.good_thomas, report::good_thomas(factors));
        }
        std::uint64_t cost = 0;
        for (const std::uint64_t r : factors) {
            if (r <= 64) {
                cost += report::stage(n, r);
            } else if (is_prime_by_trial(r)) { // a block of its own, with the stage's twiddles
                cost += n / r * (cheapest_prime(r) + report::twiddles(r));
            } else {
                return;
            }
        }
        out.any = std::min(out.any, cost);
    });
    out.any = std::min(out.any, out.good_thomas);
    return out;
}

TEST(B1, CostIsTheMinimumOverEveryAlgorithmTo4096)
{
    std::size_t wrong = 0;
    std::size_t good_thomas = 0;
    for (std::uint64_t n = 2; n <= 4096; ++n) {
        const least want = cheapest(n);
        good_thomas += want.good_thomas == want.any ? 1 : 0;
        wrong += fails([&] { return b1_tree(n).cost == want.any; });
    }
    EXPECT_EQ(wrong, 0u);
    EXPECT_EQ(good_thomas, 0u); // never the cheapest, not even tied
}

// The same at the longer pre-registered lengths, whose factors are few enough to enumerate.
TEST(B1, CostIsTheMinimumAtEveryPreregLength)
{
    std::size_t lengths = 0;
    std::size_t wrong = 0;
    for (const auto &row : prereg::lengths()) {
        ++lengths;
        wrong += fails([&] { return b1_tree(row.first).cost == cheapest(row.first).any; });
    }
    EXPECT_EQ(lengths, 406u);
    EXPECT_EQ(wrong, 0u);
}

// ---- The trees ----------------------------------------------------------------------------------

// Costs and trees worked out by hand from docs/planners/b1.md, before any B1 code existed. K is
// left out.
struct known {
    std::uint64_t n;
    std::uint64_t cost;
    std::string_view tree;
};
constexpr std::array<known, 12> kKnown = {{
    {1, 0, "direct 1"},
    {5, 64, "codelet 5"},
    {6, 78, "direct 6"}, // 30 + 48
    {10, 178, "stockham 10 dit [5 2]"},
    {720, 35136, "stockham 720 dit [5 3 3 2 2 2 2]"},
    {11, 946, "direct 11"},
    {23, 4186, "direct 23"},
    {26, 898, "stockham 26 dit [13 2]"},
    {89, 22368,
     "rader 89 b M=256 fuse (stockham 256 dit [2 2 2 2 2 2 2 2]) (stockham 256 dit [2 2 2 2 2 2 2 "
     "2])"},
    {804, 286584,
     "stockham 804 dit [67 3 2 2] (rader 67 b M=256 fuse (stockham 256 dit [2 2 2 2 2 2 2 2]) "
     "(stockham 256 dit [2 2 2 2 2 2 2 2]))"},
    {13721, 5166688,
     "rader 13721 b M=32768 fuse (stockham 32768 dit [2 2 2 2 2 2 2 2 2 2 2 2 2 2 2]) (stockham "
     "32768 dit [2 2 2 2 2 2 2 2 2 2 2 2 2 2 2])"},
    {20813, 7532032,
     "stockham 20813 dit [1601 13] (rader 1601 b M=4096 fuse (stockham 4096 dit [2 2 2 2 2 2 2 2 2 "
     "2 2 2]) (stockham 4096 dit [2 2 2 2 2 2 2 2 2 2 2 2]))"},
}};

TEST(B1, KnownTrees)
{
    for (const known &at : kKnown) {
        prereg::require_non_test(at.n);
        const costed_tree got = b1_tree(at.n);
        EXPECT_EQ(text_without_k(got.chosen), at.tree) << at.n;
        EXPECT_EQ(got.chosen, with_kernel_depths(got.chosen)) << at.n << ", its K";
        EXPECT_EQ(got.cost, at.cost) << at.n;
    }
}

TEST(B1, KnownTreesHaveAPlanInEveryMode)
{
    for (const std::uint64_t n : {std::uint64_t{26}, std::uint64_t{804}, std::uint64_t{20813}}) {
        test::plans_in_every_mode("B1", n, b1_tree(n).chosen);
    }
}

// What the formulas make of every length (docs/planners/b1.md section 3), read off the finished
// tree: a module up to 8; for a prime the direct DFT at 11, 13, 19 and 23 and padded Rader at all
// others; one pass per prime factor for the rest, the largest first. No Good-Thomas, no Bluestein,
// no unpadded Rader.
bool has_the_shape(const tree &t)
{
    const std::uint64_t n = t.n;
    if (n <= 8) {
        const bool codelet = n != 1 && n != 6; // the two lengths up to 8 that have none
        return t.kind == (codelet ? candidate::codelet : candidate::direct) && t.children.empty();
    }
    if (is_prime_by_trial(n)) {
        if (n == 11 || n == 13 || n == 19 || n == 23) {
            return t.kind == candidate::direct;
        }
        return t.kind == candidate::rader_padded && t.fuse &&
               t.m == std::uint64_t{1} << log2_up(2 * n - 3) && t.children.size() == 2 &&
               t.children[0] == t.children[1] && t.children[0].n == t.m &&
               has_the_shape(t.children[0]);
    }
    if (t.kind != candidate::cooley_tukey || t.order != split_order::dit ||
        !std::is_sorted(t.radices.rbegin(), t.radices.rend())) {
        return false;
    }
    for (std::size_t i = 0; i < t.radices.size(); ++i) {
        const std::uint64_t r = t.radices[i];
        if (!is_prime_by_trial(r)) {
            return false;
        }
        const tree *own = i < t.children.size() ? &t.children[i] : nullptr;
        if (r > 64 ? own == nullptr || own->n != r || !has_the_shape(*own)
                   : own != nullptr && !is_default_pass(*own)) {
            return false;
        }
    }
    return true;
}

TEST(B1, TreesHaveTheShapeTheFormulasGive)
{
    std::size_t wrong = 0;
    std::size_t without_plan = 0;
    const auto check = [&](std::uint64_t n) {
        wrong += fails([&] {
            const tree t = b1_tree(n).chosen;
            return t.n == n && has_the_shape(t);
        });
        without_plan += fails([&] {
            const tree t = b1_tree(n).chosen;
            return lowerable(t, false) && lowerable(t, true);
        });
    };
    for (std::uint64_t n = 1; n <= 4096; ++n) {
        check(n);
    }
    std::size_t lengths = 0;
    for (const auto &row : prereg::lengths()) {
        ++lengths;
        check(row.first);
    }
    EXPECT_EQ(lengths, 406u);
    EXPECT_EQ(wrong, 0u);
    EXPECT_EQ(without_plan, 0u);
}

// The check above is not vacuous.
TEST(B1, OtherTreesDoNotHaveTheShape)
{
    constexpr std::array<std::string_view, 9> kOther = {
        "direct 4",
        "stockham 10 dit [2 5]",
        "gt 10 scratch (codelet 2) (codelet 5)",
        "stockham 64 dit [8 8]",
        "stockham 64 dif [2 2 2 2 2 2]",
        "rader 11 a M=10 (stockham 10 dit [5 2]) (stockham 10 dit [5 2])",
        "direct 43",
        "bluestein 89 M=256 (stockham 256 dit [2 2 2 2 2 2 2 2]) (stockham 256 dit [2 2 2 2 2 2 2 "
        "2])",
        "rader 89 b M=200 fuse (stockham 200 dit [5 5 2 2 2]) (stockham 200 dit [5 5 2 2 2])",
    };
    for (const std::string_view text : kOther) {
        const tree t = from_text(text);
        prereg::require_non_test(t.n);
        EXPECT_FALSE(has_the_shape(t)) << text;
    }
}

TEST(B1, LengthsOutsideTheRangeAndTheCaps)
{
    const std::uint64_t cap = std::uint64_t{1} << 28;
    for (const std::uint64_t n : {std::uint64_t{0}, cap + 1}) {
        prereg::require_non_test(n);
        EXPECT_THROW(b1_tree(n), std::invalid_argument);
        EXPECT_THROW(b1(n, false, false), std::invalid_argument);
    }
    prereg::require_non_test(cap);
    EXPECT_EQ(b1_tree(cap).cost, 28 * 5 * cap);
    // The primes next to 2^27: the last one below it needs L = 2^28, which a plan holds, and the
    // first one above it L = 2^29.
    prereg::require_non_test(cap / 2 - 39);
    EXPECT_EQ(b1_tree(cap / 2 - 39).chosen.m, cap);
    prereg::require_non_test(cap / 2 + 29);
    EXPECT_THROW(b1_tree(cap / 2 + 29), unlowerable);
}

// ---- Where exact counts differ from the report's model ------------------------------------------

// The five points of docs/plan.md's appendix. docs/planners/b1.md section 4 labels each, and its
// section 3 says where one of them, the coprime splits, reads differently once the formulas are
// written out.

// A butterfly is charged additions alone. For the odd primes that misses the multiplications inside
// it, and the codelet executes more; for 4 and 8 the additions of a butterfly that is not split any
// further are too many, and the codelet executes fewer.
TEST(Appendix, ButterfliesAreChargedNoMultiplications)
{
    const auto executes = [](unsigned r) { return objective(codelet_counts(r, 0, false)); };
    EXPECT_EQ(executes(2), report::butterfly(2));
    for (const unsigned r : {3u, 5u, 7u}) {
        EXPECT_GT(executes(r), report::butterfly(r)) << r;
    }
    for (const unsigned r : {4u, 8u, 16u}) {
        EXPECT_LT(executes(r), report::butterfly(r)) << r;
    }
}

// Every butterfly is charged r - 1 twiddles of 6, those equal to 1 or +-i, and the first stage's
// (which are all 1), included. At n = 4 the two stages are charged 40, and the 16 additions are all
// there is to do. For every power of two from 4 the stages come to 5n log2(n). The exact radix-2
// count is 10n - 16 lower, which Counts.TextbookRadix2OnACountingType holds to a run on a counting
// type.
TEST(Appendix, EveryTwiddleIsChargedInFull)
{
    EXPECT_EQ(2 * report::stage(4, 2), 40u);
    EXPECT_EQ(objective(codelet_counts(4, 0, false)), 16u);
    std::size_t lengths = 0;
    std::size_t wrong = 0;
    for (std::uint64_t n = 4; n <= 4096; n *= 2) {
        ++lengths;
        wrong += fails([&] { return log2_up(n) * report::stage(n, 2) == 5 * n * log2_up(n); });
    }
    EXPECT_EQ(lengths, 11u);
    EXPECT_EQ(wrong, 0u);
}

// Good-Thomas is charged a direct DFT per factor, and Cooley-Tukey its stages. Over the same two
// factors Good-Thomas is the cheaper one whenever both are charged the same for the parts, because
// it has no twiddles: here with direct DFTs for both, and under exact counts by 6n
// (docs/planners/b1prime.md section 2). Between the two formulas as the report has them it is the
// dearer one at every coprime split, because a stage (2r + 4 - 6/r per element) costs less than a
// direct DFT (8r - 2) at every r: so B1 never picks it.
TEST(Appendix, GoodThomasWinsWhenThePartsCostTheSame)
{
    std::size_t splits = 0;
    std::size_t wrong = 0;
    for (std::uint64_t n1 = 2; n1 <= 2048; ++n1) {
        for (std::uint64_t n2 = n1 + 1; n1 * n2 <= 4096; ++n2) {
            if (std::gcd(n1, n2) != 1) {
                continue;
            }
            ++splits;
            wrong += fails([&] {
                const std::uint64_t n = n1 * n2;
                const std::array<std::uint64_t, 2> factors = {n1, n2};
                const std::uint64_t direct =
                    n2 * report::direct_dft(n1) + n1 * report::direct_dft(n2);
                const std::uint64_t twiddled =
                    direct + n2 * report::twiddles(n1) + n1 * report::twiddles(n2);
                const std::uint64_t good_thomas = report::good_thomas(factors);
                return good_thomas == direct && good_thomas < twiddled &&
                       report::stage(n, n1) + report::stage(n, n2) < good_thomas;
            });
        }
    }
    EXPECT_EQ(splits, 7881u);
    EXPECT_EQ(wrong, 0u);
}

// The convolution length is a power of two. At 1031 that is 4096, where the 7-smooth 2100 would do:
// the same formula, with B1's own cost for the two transforms, is little more than half there.
TEST(Appendix, PaddingTo4096At1031)
{
    const std::uint64_t p = 1031;
    prereg::require_non_test(p);
    prereg::require_non_test(2100);
    EXPECT_EQ(report::rader_length(p), 4096u);
    EXPECT_EQ(report::bluestein_length(p), 4096u);
    EXPECT_EQ(b1_tree(p).chosen.m, 4096u);
    EXPECT_EQ(b1_tree(p).cost, 520216u);
    EXPECT_EQ(b1_tree(2100).cost, 127560u);
    EXPECT_EQ(2 * b1_tree(2100).cost + 6 * 2100 + 4 * p - 4, 271840u);
}

// Padded Rader needs a length no longer than Bluestein's, and 4p - 4 is below 12p. So for a prime
// the report's "else Bluestein" is never the cheaper branch under its own formulas.
TEST(Appendix, PaddedRaderIsNeverDearerThanBluestein)
{
    std::size_t primes = 0;
    std::size_t wrong = 0;
    for (std::uint64_t p = 11; p <= 65536; p += 2) {
        if (is_prime_by_trial(p)) {
            ++primes;
            wrong += fails([&] { return report::rader_padded(p) < report::bluestein(p); });
        }
    }
    EXPECT_EQ(primes, 6538u); // the 6542 below 2^16, less 2, 3, 5 and 7
    EXPECT_EQ(wrong, 0u);
}

// ---- The pre-registered lengths -----------------------------------------------------------------

TEST(B1ExitFull, PlansEveryPreregLengthPart1)
{
    test::plans_prereg_lengths("B1", 0, 102, 61);
}

TEST(B1ExitFull, PlansEveryPreregLengthPart2)
{
    test::plans_prereg_lengths("B1", 1, 102, 57);
}

TEST(B1ExitFull, PlansEveryPreregLengthPart3)
{
    test::plans_prereg_lengths("B1", 2, 101, 60);
}

TEST(B1ExitFull, PlansEveryPreregLengthPart4)
{
    test::plans_prereg_lengths("B1", 3, 101, 60);
}

} // namespace
