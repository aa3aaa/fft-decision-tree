// The M4 gate's analysis (analysis/gate.hpp, docs/gate.md) on made-up numbers. The fixtures of
// docs/prereg.md section 5 run as their own ctest tests (tests/CMakeLists.txt).
#include "gate.hpp"

#include "rng.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::analysis {
namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

gate_row row(std::uint64_t n, const std::string &cls, double r, double a)
{
    gate_row g;
    g.n = n;
    g.cls = cls;
    for (std::size_t s = 0; s < kSessions; ++s) {
        g.a[s] = a;
        for (std::size_t f = 0; f < kFits; ++f) {
            g.r[s][f] = r;
        }
    }
    return g;
}

TEST(Gate, ConstantRowsGiveTheirValues)
{
    std::vector<gate_row> rows;
    for (std::uint64_t k = 0; k < 12; ++k) {
        rows.push_back(row(100 + k, std::string(kClasses[k % 6]), 0.05, k % 2 ? 0.01 : -0.01));
    }
    const gate_stats st = gate(rows, 400);
    EXPECT_EQ(st.lengths, 12u);
    EXPECT_EQ(st.per_class.size(), 6u);
    for (std::size_t s = 0; s < kSessions; ++s) {
        EXPECT_NEAR(st.M[s], 0.01, 1e-17);
        for (std::size_t f = 0; f < kFits; ++f) {
            EXPECT_NEAR(st.D[s][f], 0.05, 1e-16);
            EXPECT_NEAR(st.delta[s][f], 0.04, 1e-16);
            EXPECT_NEAR(st.delta_q[s][f].lower, 0.04, 1e-16);
            EXPECT_NEAR(st.delta_q[s][f].two_hi, 0.04, 1e-16);
        }
    }
    EXPECT_TRUE(st.pass);
}

TEST(Gate, EveryConditionMustPass)
{
    std::vector<gate_row> rows;
    for (std::uint64_t k = 0; k < 30; ++k) {
        gate_row g = row(100 + k, std::string(kClasses[k % 6]), 0.05, 0.01);
        g.r[1][2] = 0.01; // fit 3 in S2: D = M, Δ = 0, whose lower bound is not above 0
        rows.push_back(g);
    }
    const gate_stats st = gate(rows, 400);
    EXPECT_FALSE(st.pass);
    EXPECT_EQ(st.conditions, 8); // not none: a null control must ask for 0
    EXPECT_GT(st.delta_q[0][0].lower, 0);
    EXPECT_LE(st.delta_q[1][2].lower, 0);
    EXPECT_FALSE(gate({}, 400).pass) << "an empty gate set does not pass";
}

// The bootstrap written out again for 40 replicates: per replicate, each class in order, its rows
// ascending, n_c draws of below(n_c); Δ on the resample; sorted; the 2nd, 39th, 1st and 40th.
TEST(Gate, TheBootstrapIsStratifiedSeededAndSorted)
{
    ref::SplitMix64 g(9);
    std::vector<gate_row> rows;
    for (std::uint64_t k = 0; k < 11; ++k) {
        gate_row r;
        r.n = 1000 - 7 * k; // not in order: the bootstrap sorts each class by n
        r.cls = k < 4 ? "coprime" : k < 9 ? "pow2" : "large_pf";
        for (std::size_t s = 0; s < kSessions; ++s) {
            r.a[s] = static_cast<double>(g.next() >> 11) * 0x1p-53 - 0.5;
            for (std::size_t f = 0; f < kFits; ++f) {
                r.r[s][f] = static_cast<double>(g.next() >> 11) * 0x1p-53;
            }
        }
        rows.push_back(r);
    }
    const gate_stats st = gate(rows, 40);

    std::vector<std::vector<const gate_row *>> by_class(kClasses.size());
    for (const gate_row &r : rows) {
        const auto c = static_cast<std::size_t>(std::find(kClasses.begin(), kClasses.end(), r.cls) -
                                                kClasses.begin());
        by_class[c].push_back(&r);
    }
    for (auto &m : by_class) {
        std::sort(m.begin(), m.end(), [](auto *x, auto *y) { return x->n < y->n; });
    }
    ref::SplitMix64 rng(kBootstrapSeed);
    std::vector<double> v[kSessions][kFits];
    for (int rep = 0; rep < 40; ++rep) {
        std::vector<const gate_row *> sample;
        for (const auto &m : by_class) {
            for (std::size_t k = 0; k < m.size(); ++k) {
                sample.push_back(m[rng.below(m.size())]);
            }
        }
        for (std::size_t s = 0; s < kSessions; ++s) {
            double sa = 0;
            for (const gate_row *r : sample) {
                sa += std::abs(r->a[s]);
            }
            for (std::size_t f = 0; f < kFits; ++f) {
                double sr = 0;
                for (const gate_row *r : sample) {
                    sr += r->r[s][f];
                }
                v[s][f].push_back(sr / static_cast<double>(sample.size()) -
                                  sa / static_cast<double>(sample.size()));
            }
        }
    }
    for (std::size_t s = 0; s < kSessions; ++s) {
        for (std::size_t f = 0; f < kFits; ++f) {
            std::sort(v[s][f].begin(), v[s][f].end());
            EXPECT_EQ(st.delta_q[s][f].lower, v[s][f][1]);
            EXPECT_EQ(st.delta_q[s][f].upper, v[s][f][38]);
            EXPECT_EQ(st.delta_q[s][f].two_lo, v[s][f][0]);
            EXPECT_EQ(st.delta_q[s][f].two_hi, v[s][f][39]);
        }
    }
    EXPECT_EQ(st.per_class.at("pow2"), 5u);
    EXPECT_EQ(st.per_class.count("smooth"), 0u);

    EXPECT_THROW(gate(rows, 100), std::invalid_argument);
    EXPECT_THROW(gate(rows, 0), std::invalid_argument);
    rows.push_back(rows[0]);
    EXPECT_THROW(gate(rows, 40), std::invalid_argument);
    rows.back().n = 5;
    rows.back().cls = "pow3";
    EXPECT_THROW(gate(rows, 40), std::invalid_argument);
}

time_row times(std::uint64_t n, const std::string &cls, int s, double base)
{
    time_row t;
    t.n = n;
    t.cls = cls;
    t.session = s;
    for (std::size_t k = 0; k < kCandidates; ++k) {
        t.T[k] = base * (1 + 0.01 * static_cast<double>(k));
    }
    return t;
}

TEST(Gate, TheGateSet)
{
    std::vector<time_row> t;
    for (std::uint64_t n : {30ULL, 10ULL, 20ULL, 40ULL}) {
        for (int s = 0; s < kSessions; ++s) {
            t.push_back(times(n, "smooth", s, 100.0 * static_cast<double>(n)));
        }
    }
    t[4].T[twin] = kNaN; // n = 10 misses its twin in S2
    const gate_set set = gate_set_of(t, {{40, "accuracy"}});
    ASSERT_EQ(set.rows.size(), 2u);
    EXPECT_EQ(set.rows[0].n, 20u);
    EXPECT_EQ(set.rows[1].n, 30u);
    const time_row &x = t[0]; // n = 30, S1
    EXPECT_EQ(set.rows[1].r[0][1], std::log(x.T[b1fit_2]) - std::log(x.T[b2_2]));
    EXPECT_EQ(set.rows[1].a[0], std::log(x.T[twin]) - std::log(x.T[b2_1]));
    ASSERT_EQ(set.out.size(), 2u);
    EXPECT_EQ(set.out[0].n, 10u);
    EXPECT_EQ(set.out[0].reason, "missing in S2");
    EXPECT_EQ(set.out[1].reason, "accuracy");
    // The left-out lengths keep ln T(B1′-fit_1) - ln T(B2_1) where both are there.
    EXPECT_EQ(set.out[0].r1[1], std::log(t[4].T[b1fit_1]) - std::log(t[4].T[b2_1]));

    // A length missing a whole session.
    std::vector<time_row> u(t.begin(), t.begin() + 2);
    EXPECT_EQ(gate_set_of(u).out[0].reason, "missing in S3");
    EXPECT_TRUE(std::isnan(gate_set_of(u).out[0].r1[2]));

    std::vector<time_row> twice = t;
    twice.push_back(t[0]);
    EXPECT_THROW(gate_set_of(twice), std::invalid_argument);
    std::vector<time_row> classes = t;
    classes[1].cls = "pow2";
    EXPECT_THROW(gate_set_of(classes), std::invalid_argument);
    std::vector<time_row> zero = t;
    zero[2].T[b2_3] = 0;
    EXPECT_THROW(gate_set_of(zero), std::invalid_argument);

    // On T1 to T3 the same rows give the same gate set, named by their sessions; a table of both
    // sets is refused.
    std::vector<time_row> b = t;
    for (time_row &r : b) {
        r.set = 'T';
    }
    const gate_set on_t = gate_set_of(b, {{40, "accuracy"}});
    EXPECT_EQ(on_t.set, 'T');
    EXPECT_EQ(on_t.out[0].reason, "missing in T2");
    EXPECT_EQ(on_t.rows[1].r, set.rows[1].r);
    const gate_stats st = gate(set.rows, 40);
    const std::string on_s = report(set, st), rep = report(on_t, gate(on_t.rows, 40));
    EXPECT_NE(on_s.find("\nS2\t1\t"), std::string::npos);
    EXPECT_NE(rep.find("\nT2\t1\t"), std::string::npos);
    EXPECT_EQ(rep.substr(rep.find("\tupper_95")).size(),
              on_s.substr(on_s.find("\tupper_95")).size());
    b[3].set = 'S';
    EXPECT_THROW(gate_set_of(b), std::invalid_argument);
    for (time_row &r : b) {
        r.set = 'E';
    }
    EXPECT_THROW(gate_set_of(b), std::invalid_argument);
}

TEST(Gate, TablesAndReport)
{
    std::istringstream good("# a comment\n"
                            "n\tclass\tsession\tb1fit_1\tb1fit_2\tb1fit_3\tb2_1\tb2_2\tb2_3\ttwin\n"
                            "8\tpow2\tS2\t1\t2\t3\t4\t5\t6\tNA\n");
    const std::vector<time_row> t = parse_times(good);
    ASSERT_EQ(t.size(), 1u);
    EXPECT_EQ(t[0].session, 1);
    EXPECT_EQ(t[0].set, 'S');
    EXPECT_EQ(t[0].T[b2_3], 6.0);
    std::istringstream of_t("n\tclass\tsession\tb1fit_1\tb1fit_2\tb1fit_3\tb2_1\tb2_2\tb2_3\ttwin\n"
                            "8\tpow2\tT3\t1\t2\t3\t4\t5\t6\t7\n");
    const time_row last = parse_times(of_t).at(0);
    EXPECT_EQ(last.set, 'T');
    EXPECT_EQ(last.session, 2);
    EXPECT_TRUE(std::isnan(t[0].T[twin]));

    for (const char *bad : {"n\tclass\n",
                            "n\tclass\tsession\tb1fit_1\tb1fit_2\tb1fit_3\tb2_1\tb2_2\tb2_3\ttwin\n"
                            "8\tpow2\tS4\t1\t2\t3\t4\t5\t6\t7\n",
                            "n\tclass\tsession\tb1fit_1\tb1fit_2\tb1fit_3\tb2_1\tb2_2\tb2_3\ttwin\n"
                            "8\tpow2\tS1\t1\t2\t3\tx\t5\t6\t7\n",
                            "n\tclass\tsession\tb1fit_1\tb1fit_2\tb1fit_3\tb2_1\tb2_2\tb2_3\ttwin\n"
                            "-8\tpow2\tS1\t1\t2\t3\t4\t5\t6\t7\n",
                            ""}) {
        std::istringstream in(bad);
        EXPECT_THROW(parse_times(in), std::invalid_argument) << bad;
    }
    std::istringstream ex("n\treason\n7\taccuracy\n9\tno plan\n");
    EXPECT_EQ(parse_excluded(ex).at(9), "no plan");
    std::istringstream ex2("n\treason\n7\taccuracy\n7\tno plan\n");
    EXPECT_THROW(parse_excluded(ex2), std::invalid_argument);

    std::string ra = "n\tclass\ta_S1\ta_S2\ta_S3";
    for (int s = 1; s <= 3; ++s) {
        for (int f = 1; f <= 3; ++f) {
            ra += "\tr_S" + std::to_string(s) + "_" + std::to_string(f);
        }
    }
    ra += "\n5\tsmooth\t0.1\t0.2\t0.3\t1\t2\t3\t4\t5\t6\t7\t8\t9\n";
    std::istringstream rin(ra);
    const std::vector<gate_row> r = parse_ra(rin);
    ASSERT_EQ(r.size(), 1u);
    EXPECT_EQ(r[0].a[2], 0.3);
    EXPECT_EQ(r[0].r[1][0], 4.0);
    EXPECT_EQ(r[0].r[2][2], 9.0);

    std::vector<gate_row> rows;
    for (std::uint64_t k = 0; k < 6; ++k) {
        rows.push_back(row(k + 1, std::string(kClasses[k]), 0.2, 0.1));
    }
    const gate_stats st = gate(rows, 40);
    const std::string rep = report({rows, {}}, st);
    EXPECT_EQ(rep.substr(rep.size() - 10), "gate pass\n");
    EXPECT_EQ(rep.rfind("gate_set\t6\n", 0), 0u);
    const std::string q = quantile_lines(st);
    EXPECT_EQ(std::count(q.begin(), q.end(), '\n'), 9);
    EXPECT_EQ(q.rfind("S1 1 ", 0), 0u);
}

} // namespace
} // namespace fcp::analysis
