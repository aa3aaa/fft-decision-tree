// The audit sample (planner/audit.hpp, docs/prereg.md section 6). It does not depend on the model
// and times nothing. Every case that uses a length on its own passes require_non_test; the test
// lengths appear only in one aggregate case, which prints nothing per length (deviation 1).
#include "audit.hpp"
#include "natural.hpp"
#include "plan_space.hpp"
#include "prereg_lengths.hpp"
#include "rng.hpp"

#include "fcp/planner/compose.hpp"
#include "fcp/planner/tree.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::planner::audit {
namespace {

using space::natural;

constexpr std::size_t kK = std::size(kStrata);

std::vector<audit_plan> seeded(space::plan_space &s, std::uint64_t n, bool in_place,
                               std::uint64_t seed = kAuditSeed)
{
    ref::SplitMix64 g(seed);
    return audit_sample(s, n, in_place, [&g] { return g.next(); });
}

TEST(Audit, StrataAreTheKindsAndAnAdapterTakesItsChilds)
{
    EXPECT_EQ(static_cast<unsigned>(kStrata[0]), 1u);
    EXPECT_EQ(static_cast<unsigned>(kStrata[kK - 1]), 7u);
    const tree inner = stockham_node({4, 4}, split_order::dif);
    EXPECT_EQ(stratum_of(inner), candidate::cooley_tukey);
    EXPECT_EQ(stratum_of(adapter_node(adapter_kind::to_scratch,
                                      adapter_node(adapter_kind::in_place_by_copy, inner))),
              candidate::cooley_tukey);
    tree bad = adapter_node(adapter_kind::to_scratch, inner);
    bad.children.clear();
    EXPECT_THROW(stratum_of(bad), std::invalid_argument);
}

// A length with at most 64 plans takes them all, in rank order, and draws nothing.
TEST(Audit, AllPlansWhenThereAreAtMost64)
{
    space::plan_space s;
    for (const std::uint64_t n : {1ULL, 2ULL, 3ULL, 4ULL}) {
        prereg::require_non_test(n);
        for (const bool ip : {false, true}) {
            const natural total = s.count(n, ip);
            ASSERT_TRUE(total <= natural(kAuditPlans)) << n << ' ' << ip;
            int draws = 0;
            const std::vector<audit_plan> a = audit_sample(s, n, ip, [&draws] {
                ++draws;
                return std::uint64_t{0};
            });
            ASSERT_EQ(natural(a.size()), total) << n << ' ' << ip;
            for (std::size_t r = 0; r < a.size(); ++r) {
                EXPECT_EQ(a[r].place, r);
                EXPECT_EQ(a[r].rank, natural(r));
                EXPECT_EQ(a[r].t, s.at(n, ip, natural(r)));
                EXPECT_EQ(a[r].stratum, stratum_of(a[r].t));
            }
            EXPECT_EQ(draws, 0);
        }
    }
}

// The places a sample deals to each stratum, worked out from the strata's sizes alone.
std::vector<std::size_t> expected_deal(space::plan_space &s, std::uint64_t n, bool ip)
{
    std::array<natural, kK> left;
    for (std::size_t k = 0; k < kK; ++k) {
        left[k] = s.count(n, ip, kStrata[k]);
    }
    std::vector<std::size_t> deal;
    std::size_t turn = 0;
    while (deal.size() < kAuditPlans) {
        if (!left[turn].is_zero()) {
            left[turn] -= natural(1);
            deal.push_back(turn);
        }
        turn = (turn + 1) % kK;
    }
    return deal;
}

void check_sample(space::plan_space &s, std::uint64_t n, bool ip, const std::vector<audit_plan> &a)
{
    ASSERT_EQ(a.size(), kAuditPlans) << n << ' ' << ip;
    const std::vector<std::size_t> deal = expected_deal(s, n, ip);
    std::set<natural> ranks;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const audit_plan &p = a[i];
        EXPECT_EQ(p.place, i);
        EXPECT_EQ(p.stratum, kStrata[deal[i]]) << n << ' ' << ip << " place " << i;
        const natural first = s.first_rank(n, ip, p.stratum);
        EXPECT_TRUE(first <= p.rank && p.rank < first + s.count(n, ip, p.stratum));
        EXPECT_EQ(stratum_of(p.t), p.stratum);
        EXPECT_EQ(s.rank(p.t, ip), p.rank);
        ranks.insert(p.rank);
    }
    EXPECT_EQ(ranks.size(), a.size()) << "drawn without replacement: " << n << ' ' << ip;
}

// Every train length in both placements: 64 plans, dealt round-robin over the strata that have
// plans left, each in its stratum's run of ranks, none twice.
TEST(Audit, DealsRoundRobinAndDrawsWithoutReplacement)
{
    space::plan_space s;
    const std::vector<std::uint64_t> train = prereg::lengths_in(1, 1u << 20, prereg::split::train);
    ASSERT_EQ(train.size(), 160u);
    for (const std::uint64_t n : train) {
        prereg::require_non_test(n);
        for (const bool ip : {false, true}) {
            check_sample(s, n, ip, seeded(s, n, ip));
        }
    }
}

// The sample written out again where every stratum is small enough to list: each place's stratum
// by the round-robin, a rank j below the stratum's plans left by uniform_below, and the j-th of
// those left in rank order, from an explicit list. That is every non-test n up to 64 with more
// than 64 and at most 30 000 plans in a placement (16 has 106 out of place, 64 has 961 and 12 has
// 2 729), so some strata run out.
TEST(Audit, TheDrawsFollowTheRuleWrittenOutAgain)
{
    space::plan_space s;
    int checked = 0;
    for (std::uint64_t n = 2; n <= 64; ++n) {
        if (prereg::is_test_length(n)) {
            continue;
        }
        prereg::require_non_test(n);
        for (const bool ip : {false, true}) {
            const natural total = s.count(n, ip);
            if (total <= natural(kAuditPlans) || natural(30000) < total) {
                continue;
            }
            ++checked;
            std::array<std::vector<natural>, kK> left;
            for (std::size_t k = 0; k < kK; ++k) {
                const natural first = s.first_rank(n, ip, kStrata[k]);
                const std::uint64_t c = s.count(n, ip, kStrata[k]).to_u64();
                for (std::uint64_t j = 0; j < c; ++j) {
                    left[k].push_back(first + natural(j));
                }
            }
            ref::SplitMix64 g(kAuditSeed);
            std::vector<natural> want;
            std::size_t turn = 0;
            while (want.size() < kAuditPlans) {
                if (!left[turn].empty()) {
                    const std::uint64_t j = space::uniform_below(natural(left[turn].size()), [&g] {
                                                return g.next();
                                            }).to_u64();
                    want.push_back(left[turn][j]);
                    left[turn].erase(left[turn].begin() + static_cast<std::ptrdiff_t>(j));
                }
                turn = (turn + 1) % kK;
            }
            const std::vector<audit_plan> a = seeded(s, n, ip);
            check_sample(s, n, ip, a);
            ASSERT_EQ(a.size(), want.size());
            for (std::size_t i = 0; i < a.size(); ++i) {
                EXPECT_EQ(a[i].rank, want[i]) << n << ' ' << ip << " place " << i;
            }
            // A stratum with no more plans than places is taken whole.
            for (std::size_t k = 0; k < kK; ++k) {
                const natural c = s.count(n, ip, kStrata[k]);
                const auto dealt = static_cast<std::uint64_t>(
                    std::count_if(a.begin(), a.end(),
                                  [&](const audit_plan &p) { return p.stratum == kStrata[k]; }));
                if (c < natural(dealt + 1)) {
                    EXPECT_TRUE(left[k].empty());
                }
            }
        }
    }
    EXPECT_GE(checked, 6);
}

// The generator restarts for each length, so a length's sample does not depend on the others;
// another seed gives another sample.
TEST(Audit, TheSampleIsTheSeedsAlone)
{
    space::plan_space s;
    const std::vector<std::uint64_t> train = prereg::lengths_in(900, 5000, prereg::split::train);
    ASSERT_GE(train.size(), 2u);
    const std::uint64_t n = train[0];
    prereg::require_non_test(n);
    prereg::require_non_test(train[1]);
    const std::vector<audit_plan> a = seeded(s, n, false);
    (void)seeded(s, train[1], false);
    const std::vector<audit_plan> b = seeded(s, n, false);
    const std::vector<audit_plan> c = seeded(s, n, false, kAuditSeed + 1);
    ASSERT_EQ(a.size(), b.size());
    std::size_t same = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        EXPECT_EQ(a[i].rank, b[i].rank);
        same += a[i].rank == c[i].rank ? 1 : 0;
    }
    EXPECT_LT(same, a.size());
}

// The test lengths, as one aggregate that prints nothing per length: every one has a sample of 64
// plans (or all its plans, if it has fewer) that passes the same checks, out of place. How many
// have a plan is not looked at here.
TEST(Audit, EveryTestLengthHasASample)
{
    space::plan_space s;
    std::size_t lengths = 0;
    std::size_t bad = 0;
    for (const std::uint64_t n : prereg::test_lengths()) {
        ++lengths;
        try {
            const std::vector<audit_plan> a = seeded(s, n, false);
            std::set<natural> ranks;
            const natural total = s.count(n, false);
            bool ok =
                total < natural(kAuditPlans) ? natural(a.size()) == total : a.size() == kAuditPlans;
            for (const audit_plan &p : a) {
                ok = ok && stratum_of(p.t) == p.stratum && s.rank(p.t, false) == p.rank;
                ranks.insert(p.rank);
            }
            bad += ok && ranks.size() == a.size() ? 0 : 1;
        } catch (const std::exception &) {
            ++bad;
        }
    }
    EXPECT_EQ(lengths, 238u);
    EXPECT_EQ(bad, 0u) << "test lengths whose sample fails a check (none named)";
}

} // namespace
} // namespace fcp::planner::audit
