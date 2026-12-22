// The outcomes of docs/prereg.md section 6 (analysis/outcomes.hpp, docs/outcomes.md) on made-up
// tables. No case touches a test length: most use 10^7 + k, outside the pre-registered range, and
// the cases that need size bands (N in [8, 2^20]) use lengths that results/prereg/lengths.tsv does
// not list.
#include "outcomes.hpp"

#include "prereg_lengths.hpp"
#include "rng.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::analysis::outcomes {
namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

// The first `count` lengths in [lo, hi] that lengths.tsv does not list.
std::vector<std::uint64_t> unlisted(std::uint64_t lo, std::uint64_t hi, std::size_t count)
{
    std::vector<std::uint64_t> out = prereg::lengths_in(lo, hi, prereg::split::unlisted);
    if (out.size() < count) {
        throw std::logic_error("not enough unlisted lengths");
    }
    out.resize(count);
    for (const std::uint64_t n : out) {
        prereg::require_non_test(n);
    }
    return out;
}

// Tables built in code. Each plan gets its own key and order; a cell's rounds are given in ln.
struct builder {
    std::vector<plan_row> plans;
    std::vector<time_row> times;
    std::map<std::uint64_t, int> next_order;

    // role -> key, with the key's order the next free one at n.
    void plan(std::uint64_t n, const std::string &cls, const std::string &role,
              const std::string &key, double predicted = kNaN)
    {
        int order = -1;
        for (const plan_row &r : plans) {
            if (r.n == n && r.key == key) {
                order = r.order;
            }
        }
        if (order < 0 && key != "-") {
            order = next_order[n]++;
        }
        plans.push_back({n, cls, role, key, key == "-" ? -1 : order, predicted});
    }
    // The cell of key in session s with every round at exp(lt), or the rounds given.
    void time(std::uint64_t n, int s, const std::string &key, double lt, char set = 'E')
    {
        time_row t;
        t.n = n;
        t.set = set;
        t.session = s;
        t.key = key;
        t.t.fill(std::exp(lt));
        times.push_back(t);
    }
    void rounds(std::uint64_t n, int s, const std::string &key,
                const std::array<double, kRounds> &t, char set = 'E')
    {
        time_row r;
        r.n = n;
        r.set = set;
        r.session = s;
        r.key = key;
        r.t = t;
        times.push_back(r);
    }
    dataset data() const
    {
        return dataset_of(plans, times);
    }
};

// One length where B1′-fit_f is slower than B2_f by `slow` and an audit plan is faster than B2_f by
// `fast`, in every session; every planner without its own entry shares B2_1's plan; the twin is
// B2_1 plus `twin` (alternating in sign by session).
void planted(builder &b, std::uint64_t n, const std::string &cls, double base, double slow,
             double fast, double twin, char set = 'E')
{
    for (std::size_t p = 0; p < kPlanners; ++p) {
        const std::string role(kPlannerNames[p]);
        const bool fitted = p == b1fit_1 || p == b1fit_2 || p == b1fit_3;
        b.plan(n, cls, role, fitted ? "fit" + role.substr(6) : "b2", p == b2_1 ? 1.0 : kNaN);
    }
    b.plan(n, cls, "audit_00", "fast", 1.0);
    for (int s = 0; s < 3; ++s) {
        for (int f = 1; f <= 3; ++f) {
            b.time(n, s, "fit" + std::to_string(f), base + slow, set);
        }
        b.time(n, s, "b2", base, set);
        b.time(n, s, "fast", base - fast, set);
        b.time(n, s, "twin", base + (s % 2 ? twin : -twin), set);
    }
}

TEST(Outcomes, SignTestHolmAndBinomial)
{
    EXPECT_EQ(sign_test_p(0, 0), 1.0);
    EXPECT_EQ(sign_test_p(1, 0), 1.0);
    EXPECT_EQ(sign_test_p(31, 0), std::ldexp(1.0, -30));
    // 2 P(X <= 9), X ~ Bin(31, 1/2), from the binomial coefficients written out.
    double c = 1, sum = 0;
    for (int i = 0; i <= 9; ++i) {
        sum += c;
        c = c * (31 - i) / (i + 1);
    }
    EXPECT_EQ(sign_test_p(9, 22), 2 * sum / std::ldexp(1.0, 31));
    EXPECT_EQ(sign_test_p(22, 9), sign_test_p(9, 22));
    EXPECT_LT(sign_test_p(9, 22), 0.05);
    EXPECT_GT(sign_test_p(10, 21), 0.05);
    // The prereg's number: 0.0294 for 31 rounds.
    EXPECT_NEAR(fire_probability(31), 0.0294, 5e-5);
    EXPECT_EQ(fire_probability(31), 2 * sum / std::ldexp(1.0, 31));
    EXPECT_EQ(fire_probability(5), 0.0);        // the smallest p is 1/16
    EXPECT_EQ(fire_probability(6), 2.0 / 64.0); // only 0 or 6 positive
    EXPECT_EQ(fire_probability(0), 0.0);

    const std::vector<double> adj = holm({0.01, 0.04, 0.03, 0.005});
    ASSERT_EQ(adj.size(), 4u);
    EXPECT_DOUBLE_EQ(adj[0], 0.03);
    EXPECT_DOUBLE_EQ(adj[1], 0.06);
    EXPECT_DOUBLE_EQ(adj[2], 0.06);
    EXPECT_DOUBLE_EQ(adj[3], 0.02);
    const std::vector<double> tied = holm({0.02, 0.02, 0.5});
    EXPECT_EQ(tied[0], tied[1]) << "tied p-values get one adjusted value";
    EXPECT_DOUBLE_EQ(tied[0], 0.06);
    EXPECT_EQ(holm({0.9, 0.8})[0], 1.0);

    for (int n : {1, 10, 40}) {
        for (double p : {0.0294, 0.3}) {
            for (int x = 0; x <= n + 1; ++x) {
                double want = 0, coef = 1;
                for (int k = 0; k <= n; ++k) {
                    if (k >= x) {
                        want += coef * std::pow(p, k) * std::pow(1 - p, n - k);
                    }
                    coef = coef * (n - k) / (k + 1);
                }
                EXPECT_NEAR(binomial_tail(n, p, x), want, 1e-12) << n << ' ' << p << ' ' << x;
            }
        }
    }
    EXPECT_EQ(binomial_tail(0, 0.03, 0), 1.0);
}

TEST(Outcomes, KendallRanksBandsAndPrimes)
{
    EXPECT_DOUBLE_EQ(tau_b({1, 2, 3, 4}, {10, 20, 30, 40}), 1.0);
    EXPECT_DOUBLE_EQ(tau_b({1, 2, 3, 4}, {4, 3, 2, 1}), -1.0);
    // Four concordant pairs, one tie in each: 4 / sqrt(5 * 5).
    EXPECT_DOUBLE_EQ(tau_b({1, 2, 2, 3}, {1, 2, 3, 3}), 0.8);
    EXPECT_TRUE(std::isnan(tau_b({1, 1, 1}, {1, 2, 3})));
    EXPECT_TRUE(std::isnan(tau_b({1}, {1})));
    EXPECT_THROW(tau_b({1, 2}, {1}), std::invalid_argument);

    std::vector<double> v;
    for (int i = 1; i <= 158; ++i) {
        v.push_back(159 - i);
    }
    EXPECT_EQ(rank_value(v, 95), 151.0); // ⌈150.1⌉
    std::vector<double> w(20);
    for (int i = 0; i < 20; ++i) {
        w[static_cast<std::size_t>(i)] = i + 1;
    }
    EXPECT_EQ(rank_value(w, 95), 19.0);
    EXPECT_EQ(rank_value(w, 25), 5.0);
    EXPECT_EQ(rank_value(w, 75), 15.0);
    std::vector<double> odd(31);
    for (int i = 0; i < 31; ++i) {
        odd[static_cast<std::size_t>(i)] = 31 - i;
    }
    EXPECT_EQ(rank_value(odd, 50), 16.0);
    std::vector<double> none;
    EXPECT_TRUE(std::isnan(rank_value(none, 50)));

    EXPECT_EQ(size_band(8), 0);
    EXPECT_EQ(size_band(255), 0);
    EXPECT_EQ(size_band(256), 1);
    EXPECT_EQ(size_band(4095), 1);
    EXPECT_EQ(size_band(4096), 2);
    EXPECT_EQ(size_band(65535), 2);
    EXPECT_EQ(size_band(65536), 3);
    EXPECT_EQ(size_band(1u << 20), 3);
    EXPECT_THROW(size_band(7), std::invalid_argument);
    EXPECT_THROW(size_band((1u << 20) + 1), std::invalid_argument);
    EXPECT_EQ(largest_prime_factor(1024), 2u);
    EXPECT_EQ(largest_prime_factor(12), 3u);
    EXPECT_EQ(largest_prime_factor(1031), 1031u);
    EXPECT_EQ(largest_prime_factor(2 * 67), 67u);
    EXPECT_EQ(largest_prime_factor(1), 1u);
    EXPECT_EQ(breakdown_groups().size(), 13u);
}

TEST(Outcomes, TheHeldOutBestUsesTheOtherSessionsAndBreaksTiesByBytes)
{
    builder b;
    const std::uint64_t n = 10000001;
    b.plan(n, "smooth", "b2_1", "x");
    b.plan(n, "smooth", "b0", "y");
    b.plan(n, "smooth", "audit_00", "z");
    b.plan(n, "smooth", "audit_01", "w");
    // x is best in E1 only, y in E2 and E3: for E1 the others say y; for E2, x and y tie on E1 and
    // E3's mean, and x has the smaller order.
    const double lt[4][3] = {{1.0, 3.0, 2.0}, {3.0, 2.0, 1.0}, {5, 5, 5}, {6, 6, 6}};
    const char *keys[4] = {"x", "y", "z", "w"};
    for (int k = 0; k < 4; ++k) {
        for (int s = 0; s < 3; ++s) {
            b.time(n, s, keys[k], lt[k][s]);
        }
    }
    b.time(n, 0, "twin", kNaN); // listed, missing
    const dataset d = b.data();
    ASSERT_EQ(d.lengths.size(), 1u);
    const length_data &l = d.lengths[0];
    EXPECT_FALSE(l.present(0, "twin"));
    EXPECT_EQ(held_out_best(l, 0), "y"); // E2, E3: x 2.5, y 1.5
    EXPECT_EQ(held_out_best(l, 1), "x"); // E1, E3: x 1.5, y 2.0
    EXPECT_EQ(held_out_best(l, 2), "x"); // E1, E2: x 2.0, y 2.5
    // A tie: equal means, the smaller order (x was given first) wins.
    builder t;
    t.plan(n, "smooth", "b2_1", "x");
    t.plan(n, "smooth", "audit_00", "y");
    for (int s = 0; s < 3; ++s) {
        t.time(n, s, "x", 1.0);
        t.time(n, s, "y", 1.0);
    }
    EXPECT_EQ(held_out_best(t.data().lengths[0], 0), "x");
    // A candidate missing in one session is never best.
    builder m;
    m.plan(n, "smooth", "b2_1", "x");
    m.plan(n, "smooth", "audit_00", "y");
    for (int s = 0; s < 3; ++s) {
        m.time(n, s, "x", 1.0);
        if (s != 2) {
            m.time(n, s, "y", 0.5);
        }
    }
    EXPECT_EQ(held_out_best(m.data().lengths[0], 0), "x");
}

TEST(Outcomes, GOnAPlantedGap)
{
    builder b;
    for (std::uint64_t k = 0; k < 60; ++k) {
        planted(b, 10000000 + k, std::string(kClasses[k % 6]), 5.0 + 0.01 * static_cast<double>(k),
                0.1, 0.1, 0.002);
    }
    const dataset d = b.data();
    for (int f = 1; f <= 3; ++f) {
        const gap_stats g = gap(d, f, kBootstrapSeed, 400);
        EXPECT_EQ(g.lengths, 60u);
        EXPECT_NEAR(g.G, 0.5, 1e-12) << "0.1 of a 0.2 gap closed";
        EXPECT_NEAR(g.G_q.two_lo, 0.5, 1e-12);
        EXPECT_NEAR(g.G_q.two_hi, 0.5, 1e-12);
        EXPECT_NEAR(g.guard, 0.2 - 0.002 / 3, 1e-12);
        EXPECT_TRUE(g.reported);
        for (std::size_t s = 0; s < kSets; ++s) {
            EXPECT_NEAR(g.G_s[s], 0.5, 1e-12);
        }
        EXPECT_EQ(g.replicates.size(), 400u);
    }
    // Only B2_1's twin counts: with B2_1 missing in one session no N is in 𝒩_G of any fit.
    builder m = b;
    for (time_row &t : m.times) {
        if (t.key == "b2" && t.session == 1) {
            t.t.fill(kNaN);
        }
    }
    EXPECT_EQ(gap(m.data(), 2, kBootstrapSeed, 40).lengths, 0u);
    EXPECT_FALSE(gap(m.data(), 2, kBootstrapSeed, 40).reported);
}

TEST(Outcomes, NoGapToClose)
{
    // B1′-fit is the best plan everywhere: the denominator is 0, so G is -inf (the numerator is
    // below 0, B1′-fit being faster than B2), and the guard fails.
    builder b;
    for (std::uint64_t k = 0; k < 12; ++k) {
        planted(b, 10000000 + k, std::string(kClasses[k % 6]), 5.0, -0.1, 0.0, 0.002);
    }
    const gap_stats g = gap(b.data(), 1, kBootstrapSeed, 40);
    EXPECT_EQ(g.den, 0.0);
    EXPECT_EQ(g.G, -kInf);
    EXPECT_FALSE(g.reported);
    EXPECT_EQ(ratio(1, 0), kInf);
    EXPECT_EQ(ratio(0, 0), -kInf);
    EXPECT_EQ(ratio(-1, -2), -kInf);
    EXPECT_EQ(ratio(1, 2), 0.5);

    // A small gap that the twin's noise swamps: G is positive, but the guard fails.
    builder c;
    for (std::uint64_t k = 0; k < 12; ++k) {
        planted(c, 10000000 + k, std::string(kClasses[k % 6]), 5.0, 0.01, 0.0, 0.05);
    }
    const gap_stats h = gap(c.data(), 1, kBootstrapSeed, 40);
    EXPECT_GT(h.den, 0);
    EXPECT_NEAR(h.G, 1.0, 1e-12);
    EXPECT_LT(h.guard_q.lower, 0);
    EXPECT_FALSE(h.reported);
}

// The bootstrap written out again for 40 replicates: the class strata, the seed, one resample for
// every statistic, and the ±inf rule.
TEST(Outcomes, GsBootstrapWrittenOutAgain)
{
    ref::SplitMix64 noise(7);
    auto u = [&noise] { return static_cast<double>(noise.next() >> 11) * 0x1p-53 - 0.5; };
    builder b;
    struct row {
        std::uint64_t n;
        std::size_t c;
        std::array<double, 3> x, y;
        double abar;
    };
    std::vector<row> rows;
    for (std::uint64_t k = 0; k < 17; ++k) {
        const std::uint64_t n = 10000100 - 3 * k;
        const std::size_t c = k % 4 == 0 ? 0 : k % 4 == 1 ? 3 : 5;
        const std::string cls(kClasses[c]);
        b.plan(n, cls, "b1fit_1", "f");
        b.plan(n, cls, "b2_1", "g");
        b.plan(n, cls, "audit_00", "h");
        row r{n, c, {}, {}, 0};
        std::array<double, 3> lf{}, lg{}, lh{}, lw{};
        for (int s = 0; s < 3; ++s) {
            const auto si = static_cast<std::size_t>(s);
            lf[si] = 3 + 0.3 * u();
            lg[si] = 3 + 0.3 * u();
            lh[si] = 3 + 0.3 * u();
            lw[si] = lg[si] + 0.01 * u();
            b.time(n, s, "f", lf[si]);
            b.time(n, s, "g", lg[si]);
            b.time(n, s, "h", lh[si]);
            b.time(n, s, "twin", lw[si]);
        }
        rows.push_back(r);
    }
    const dataset d = b.data();
    const gap_stats g = gap(d, 1, kBootstrapSeed, 40);
    ASSERT_EQ(g.lengths, 17u);

    // x, y and ā from the dataset's own ln T (the times went through exp and back).
    std::array<std::vector<const row *>, kClasses.size()> by_class;
    for (row &r : rows) {
        const length_data &l = *std::find_if(d.lengths.begin(), d.lengths.end(),
                                             [&](const length_data &x) { return x.n == r.n; });
        std::array<double, 3> a{};
        for (std::size_t s = 0; s < 3; ++s) {
            r.x[s] = l.ln_T(s, "f") - l.ln_T(s, "g");
            r.y[s] = l.ln_T(s, "f") - l.ln_T(s, held_out_best(l, s));
            a[s] = l.ln_T(s, "twin") - l.ln_T(s, "g");
        }
        r.abar = (a[0] + a[1] + a[2]) / 3.0;
    }
    for (const row &r : rows) {
        by_class[r.c].push_back(&r);
    }
    for (auto &m : by_class) {
        std::sort(m.begin(), m.end(), [](const row *p, const row *q) { return p->n < q->n; });
    }
    ref::SplitMix64 rng(kBootstrapSeed);
    std::vector<double> want_g, want_guard;
    for (int rep = 0; rep < 40; ++rep) {
        std::vector<const row *> sample;
        resample(rng, by_class, sample);
        double num = 0, den = 0, abs_a = 0;
        for (const row *r : sample) {
            num += (r->x[0] + r->x[1] + r->x[2]) / 3.0;
            den += (r->y[0] + r->y[1] + r->y[2]) / 3.0;
            abs_a += std::abs(r->abar);
        }
        want_g.push_back(den > 0 ? num / den : num > 0 ? kInf : -kInf);
        want_guard.push_back(den / 17.0 - abs_a / 17.0);
    }
    EXPECT_EQ(g.replicates, want_g);
    const quantiles q = quantiles_of(want_g);
    EXPECT_EQ(g.G_q.two_lo, q.two_lo);
    EXPECT_EQ(g.G_q.two_hi, q.two_hi);
    EXPECT_EQ(g.guard_q.lower, quantiles_of(want_guard).lower);
}

TEST(Outcomes, TestBConfirmsTestA)
{
    gap_stats a, b;
    a.reported = b.reported = true;
    for (int i = 0; i < 40; ++i) {
        a.replicates.push_back(0.5 + 0.001 * i);
        b.replicates.push_back(0.52 - 0.001 * i);
    }
    a.replicates[3] = kInf;
    b.replicates[3] = kInf; // same sign: 0
    a.replicates[5] = -kInf;
    b.replicates[5] = kInf; // +inf
    gap_stats own;          // test-B's own G: its guard counts, its replicates do not
    own.reported = true;
    confirmation c = confirm(a, own, b);
    EXPECT_TRUE(c.verdict);
    EXPECT_TRUE(c.confirmed);
    EXPECT_EQ(c.diff.two_hi, kInf);
    own.reported = false;
    b.reported = true;
    EXPECT_FALSE(confirm(a, own, b).confirmed);
    a.reported = false;
    EXPECT_FALSE(confirm(a, own, b).verdict) << "test-A's G not reported: no verdict";
    for (double &v : b.replicates) {
        v += 1;
    }
    a.reported = own.reported = true;
    a.replicates[3] = 0.503; // so no difference is 0
    EXPECT_FALSE(confirm(a, own, b).confirmed) << "test-B's G one higher";
    b.replicates.pop_back();
    EXPECT_THROW(confirm(a, own, b), std::invalid_argument);
}

// The same numbers as E1 to E3 and as T1 to T3 give the same G, interval and guard (section 5's
// bootstrap); only the difference takes 'FCPBSTR2'.
TEST(Outcomes, TestBsOwnBootstrapIsTestAs)
{
    const std::vector<std::uint64_t> ns = unlisted(70000, 1u << 20, 24);
    builder a, b;
    for (std::uint64_t k = 0; k < 24; ++k) {
        const std::string cls(kClasses[k % 6]);
        const double slow = 0.05 + 0.01 * static_cast<double>(k % 7);
        planted(a, ns[k], cls, 5.0, slow, 0.1, 0.002);
        planted(b, ns[k], cls, 5.0, slow, 0.1, 0.002, 'T');
    }
    const dataset da = a.data(), db = b.data();
    const std::string ra = report(da, 400), rb = report(db, 400, &da);
    const auto line = [](const std::string &rep, const std::string &head) {
        const std::size_t i = rep.find("\n" + head) + 1;
        return rep.substr(i, rep.find('\n', i) - i);
    };
    for (const std::string head :
         {"G\tall\tfit 1\t", "G\tall\tfit 3\t", "G\tclass pow2\tfit 1\t"}) {
        EXPECT_EQ(line(ra, head), line(rb, head));
        EXPECT_NE(line(ra, head).find("reported"), std::string::npos) << line(ra, head);
    }
    const gap_stats first = gap(da, 1, kBootstrapSeed, 400),
                    second = gap(db, 1, kBootstrapSeedB, 400);
    EXPECT_NE(first.replicates, second.replicates);
    const confirmation c = confirm(first, gap(db, 1, kBootstrapSeed, 400), second);
    EXPECT_NE(c.diff.two_lo, 0); // not test-A's bootstrap against itself
    EXPECT_EQ(line(rb, "confirm_G"),
              "confirm_G\t" + g6(c.diff.two_lo) + "\t" + g6(c.diff.two_hi) + "\tconfirmed");
}

TEST(Outcomes, BreakEvenCallsAtTheEdges)
{
    EXPECT_EQ(break_even(10, 5, 10, 5), 0); // the same in both
    EXPECT_EQ(break_even(9, 5, 10, 6), 0);
    EXPECT_EQ(break_even(110, 5, 10, 15), 10); // 110 + 10 * 5 == 10 + 10 * 15
    EXPECT_EQ(break_even(111, 5, 10, 15), 11);
    EXPECT_EQ(break_even(11, 5, 10, 5), kInf);   // dearer and no faster
    EXPECT_EQ(break_even(11, 6, 10, 5), kInf);   // dearer and slower
    EXPECT_EQ(break_even(10, 15, 110, 5), kInf); // cheaper to plan, so ahead for the first 10 calls
    // An hour's planning against a near tie: past every integer type, still a number.
    const double k = break_even(3.6e12, 5.0, 1.0, std::nextafter(5.0, 6.0));
    EXPECT_GT(k, 1e26);
    EXPECT_FALSE(std::isinf(k));
    // The least k of the definition, by its words, on whole numbers.
    for (int cx = 0; cx < 12; ++cx) {
        for (int tx = 1; tx < 6; ++tx) {
            for (int ty = 1; ty < 6; ++ty) {
                const int cy = 4;
                double want = kInf;
                for (int from = 40; from >= 0; --from) { // 40 and above stand for "every j"
                    if (cx + from * tx > cy + from * ty) {
                        break;
                    }
                    want = from;
                }
                EXPECT_EQ(break_even(cx, tx, cy, ty), want) << cx << " " << tx << " " << ty;
            }
        }
    }
}

TEST(Outcomes, PlanningTimeAndBreakEvenOverTheGapSet)
{
    // Four lengths of the gap set. b1fit_1 is 1.1 times as slow a call as b2_1; the rest share its
    // plan, but b3m, whose plan is the fast one.
    const std::vector<std::uint64_t> ns = unlisted(70000, 1u << 20, 5);
    const double base = 5.0, T = std::exp(base);
    builder b;
    for (std::size_t k = 0; k < 4; ++k) {
        planted(b, ns[k], "pow2", base, std::log(1.1), std::log(2.0), 0.0);
        for (plan_row &p : b.plans) {
            if (p.n == ns[k] && p.role == "b3m") {
                p.key = "fast";
                p.order = 4;
            }
        }
        for (plan_row &p : b.plans) {
            if (p.n == ns[k] && p.key == "fast") {
                p.order = 4;
            }
        }
    }
    const dataset d = b.data();
    const auto text = [&](const std::string &b2_last) {
        std::ostringstream o;
        o << "n\tclass\trole\tsha256\tmeasured_ns\tspins\tless_spins_ns\twait_ms\tless_waits_"
             "ns\tnote\n";
        for (std::size_t k = 0; k < 4; ++k) {
            const std::string at = std::to_string(ns[k]) + "\tpow2\t";
            // b2_1: 10 calls' gain dearer, cheaper, 100.5 calls' gain dearer, then the last.
            const std::array<double, 3> c{1000 + T, 900, 1000 + 10.05 * T};
            o << at << "b1fit_1\tfit1\t1000\t0\t1000\t0\t1000\t-\n";
            o << at << "b2_1\tb2\t" << (k < 3 ? g17(c[k]) : b2_last) << "\t0\t"
              << (k < 3 ? g17(c[k]) : b2_last) << "\t0\t" << (k < 3 ? g17(c[k]) : b2_last)
              << "\t-\n";
            o << at << "b1\tb2\t7\t0\t7\t0\t7\t-\n";
            // Two spins, and a wait of 199 ms.
            o << at << "b3m\tfast\t" << g17(5000 + 2e8) << "\t2\t5000\t199\t1005000\t-\n";
        }
        return o.str();
    };
    const auto table = [&](const std::string &s) {
        std::istringstream in(s);
        return planning_of(parse_planning(in), d);
    };
    const planning_table t = table(text("NA"));
    const break_even_stats fit =
        break_even_of(d, t, "b2_1", "b1fit_1", planning_clock::measured, false);
    EXPECT_EQ(fit.lengths, 3u);
    EXPECT_EQ(fit.no_time, 1u);
    EXPECT_EQ(fit.zero, 1u);
    EXPECT_EQ(fit.finite, 2u);
    EXPECT_EQ(fit.never, 0u);
    EXPECT_NEAR(fit.median, 10, 1); // 10 or 11: T is exp of a mean of logs
    EXPECT_EQ(fit.hi, 101);
    EXPECT_EQ(fit.lo, 0);
    // Equal plans: a dearer planning never pays, a cheaper one at once; or they are left out.
    const break_even_stats same =
                               break_even_of(d, t, "b2_1", "b1", planning_clock::measured, false),
                           back =
                               break_even_of(d, t, "b1", "b2_1", planning_clock::measured, false),
                           differ =
                               break_even_of(d, t, "b2_1", "b1", planning_clock::measured, true);
    EXPECT_EQ(same.never, 3u);
    EXPECT_EQ(same.lengths, 3u);
    EXPECT_EQ(same.no_time, 1u);
    EXPECT_TRUE(std::isinf(same.median));
    EXPECT_EQ(back.zero, 3u);
    EXPECT_EQ(differ.lengths + differ.no_time, 0u);
    EXPECT_TRUE(std::isnan(differ.median));
    EXPECT_EQ(break_even_of(d, t, "b2_1", "b1fit_1", planning_clock::measured, true).lengths, 3u);
    // B3m's spins and waits count as measured, and each is left out in a report of its own.
    const break_even_stats spun =
                               break_even_of(d, t, "b3m", "b2_1", planning_clock::measured, false),
                           less = break_even_of(d, t, "b3m", "b2_1", planning_clock::less_spins,
                                                false),
                           waited = break_even_of(d, t, "b3m", "b2_1", planning_clock::less_waits,
                                                  false);
    EXPECT_GT(spun.median, 1e6);
    EXPECT_LT(less.median, 100);
    EXPECT_GT(waited.median, 1e3);
    EXPECT_LT(waited.median, 1e5);
    // Where b2_1 is much dearer at the last length: 1 of 4 is finite and large, none is never.
    const break_even_stats all =
        break_even_of(d, table(text("1e15")), "b2_1", "b1fit_1", planning_clock::measured, false);
    EXPECT_EQ(all.lengths, 4u);
    EXPECT_GT(all.p95, 1e12);

    const std::vector<planning_stats> p = planning_times(d, t, planning_clock::less_spins);
    ASSERT_EQ(p.size(), std::size_t{kPlanners} + 2);
    EXPECT_EQ(p[b2_1].planner, "b2_1");
    EXPECT_EQ(p[b2_1].lengths, 3u);
    EXPECT_EQ(p[b2_1].lo, 900);
    EXPECT_EQ(p[b3m].median, 5000);
    EXPECT_EQ(p[b0].lengths, 0u);

    const std::string rep = report(d, 40, nullptr, &t);
    EXPECT_NE(
        rep.find(
            "break_even\tmeasured\tb2_1 over b1\tall\t3\t0\t0\t3\t1\tnever\tnever\tnever\tnever\n"
            "break_even\tmeasured\tb2_1 over b1\tdiffer\t0\t0\t0\t0\t0\tNA\tNA\tNA\tNA\n"),
        std::string::npos)
        << rep;
    EXPECT_NE(rep.find("planning\tless_spins\tb3m\t4\t5000\t5000\t5000\t5000\n"),
              std::string::npos);
    EXPECT_NE(rep.find("planning\tless_waits\tb3m\t4\t1.005e+06\t"), std::string::npos) << rep;
    EXPECT_NE(report(d, 40).find("break_even\tnot computed: no planning table\n"),
              std::string::npos);

    const auto refused = [&](const std::string &row) {
        EXPECT_THROW(table(text("NA") + std::to_string(ns[0]) + "\tpow2\t" + row + "\n"),
                     std::invalid_argument)
            << row;
    };
    refused("b1\tb2\t7\t0\t7\t0\t7\t-");    // twice
    refused("b5\tb2\t7\t0\t7\t0\t7\t-");    // no such planner
    refused("b0\tother\t7\t0\t7\t0\t7\t-"); // not the plan timed
    refused("b0\tb2\t-7\t0\t7\t0\t7\t-");
    refused("b0\tb2\t7\t0\tNA\t0\t7\t-");
    refused("b0\tb2\t7\t0\t7\t0\tNA\t-");
    refused("b0\tb2\t7\t0\t7\t0\t-1\t-");
    EXPECT_NO_THROW(
        table(text("NA") + std::to_string(ns[4]) + "\tpow2\tb4_own\tx\t7\t0\t7\t0\t7\t-\n"));
}

TEST(Outcomes, RegretTauAndPredictionError)
{
    builder b;
    for (std::uint64_t k = 0; k < 6; ++k) {
        const std::uint64_t n = 10000000 + k;
        const std::string cls(kClasses[k]);
        b.plan(n, cls, "b1fit_1", "f");
        b.plan(n, cls, "b2_1", "g", std::exp(4.0));
        b.plan(n, cls, "b0", "slow");
        // Five audit plans whose predicted order is their timed order, and one missing in E2.
        for (int a = 0; a < 6; ++a) {
            b.plan(n, cls, "audit_0" + std::to_string(a), "a" + std::to_string(a),
                   std::exp(4.0 + 0.1 * a));
        }
        for (int s = 0; s < 3; ++s) {
            b.time(n, s, "f", 4.0);
            b.time(n, s, "g", 4.0);
            b.time(n, s, "twin", 4.0);
            b.time(n, s, "slow", 4.0 + std::log(1.1));
            b.time(n, s, "vdsp", 4.0 + std::log(1.3));
            for (int a = 0; a < 6; ++a) {
                if (a != 5 || s != 1) {
                    b.time(n, s, "a" + std::to_string(a), a == 0 ? 4.15 : 4.0 + 0.1 * a);
                }
            }
        }
    }
    const dataset d = b.data();
    const std::vector<regret_stats> r = regrets(d);
    ASSERT_EQ(r.size(), kPlanners + 1u);
    EXPECT_EQ(r[b0].lengths, 6u);
    EXPECT_NEAR(r[b0].geo, 0.1, 1e-12);
    EXPECT_NEAR(r[b0].p95, 0.1, 1e-12);
    EXPECT_NEAR(r[b2_1].geo, 0.0, 1e-12) << "B2_1 is the best";
    EXPECT_EQ(r[b3m].lengths, 0u) << "no plan";
    EXPECT_TRUE(std::isnan(r[b3m].geo));
    EXPECT_EQ(r[kPlanners].planner, "vdsp");
    EXPECT_NEAR(r[kPlanners].geo, 0.3, 1e-12);

    const tau_stats t = kendall(d);
    EXPECT_EQ(t.lengths, 6u);
    EXPECT_EQ(t.skipped, 0u);
    EXPECT_NEAR(t.median, 0.8, 1e-12) << "a0 timed between a1 and a2: 1 of 10 pairs discordant";
    EXPECT_DOUBLE_EQ(t.ref_median, 1.0);

    const error_stats e = prediction_error(d);
    EXPECT_EQ(e.count, 6u * 6u * 3u); // B2_1 and five audit plans, three sessions
    EXPECT_NEAR(e.median, 0.0, 1e-12);
    EXPECT_NEAR(e.p95, 0.15, 1e-12) << "a0 is 0.15 off in 18 of 108";
}

// Rounds that alternate around a level, so the sign test sees `pos` of 31 above.
std::array<double, kRounds> rounds_with(double lt, int pos, double step)
{
    std::array<double, kRounds> t{};
    for (int r = 0; r < kRounds; ++r) {
        t[static_cast<std::size_t>(r)] = std::exp(lt + (r < pos ? step : -step));
    }
    return t;
}

TEST(Outcomes, ClaimsAndTheirCalibration)
{
    // Unlisted lengths in band 0 ([8, 256)) and band 1 ([256, 4096)).
    const std::vector<std::uint64_t> band0 = unlisted(8, 255, 6);
    const std::vector<std::uint64_t> band1 = unlisted(256, 4095, 6);
    builder b;
    std::array<double, kRounds> flat{};
    flat.fill(std::exp(3.0));
    for (const std::uint64_t n : band0) {
        b.plan(n, "smooth", "b2_1", "g");
        b.plan(n, "smooth", "b1fit_1", "f");
        b.plan(n, "smooth", "b2minus", "g");
        for (int s = 0; s < 3; ++s) {
            b.rounds(n, s, "g", flat);
            b.rounds(n, s, "f", rounds_with(3.0, 31, 0.01)); // slower in every round
            b.rounds(n, s, "twin", flat);                    // never fires
            b.time(n, s, "vdsp", 2.0);                       // faster
        }
    }
    for (const std::uint64_t n : band1) {
        b.plan(n, "smooth", "b2_1", "g");
        b.plan(n, "smooth", "b1fit_1", "f");
        for (int s = 0; s < 3; ++s) {
            b.rounds(n, s, "g", flat);
            b.rounds(n, s, "f", rounds_with(3.0, 31, 0.01));
            b.rounds(n, s, "twin", rounds_with(3.0, 30, 0.01)); // fires in every pair
        }
    }
    const dataset d = b.data();
    const std::array<band_check, kBands> cal = calibrate(d);
    EXPECT_EQ(cal[0].pairs, 18u);
    EXPECT_EQ(cal[0].fired, 0u);
    EXPECT_EQ(cal[0].p0, 0.0) << "flat twins: no non-zero rounds, p = 1";
    EXPECT_TRUE(cal[0].claims);
    EXPECT_EQ(cal[1].pairs, 18u);
    EXPECT_EQ(cal[1].fired, 18u);
    EXPECT_DOUBLE_EQ(cal[1].p0, fire_probability(31));
    EXPECT_FALSE(cal[1].claims);
    EXPECT_EQ(cal[2].pairs, 0u);
    EXPECT_TRUE(cal[2].claims);

    const std::vector<claim_row> fit = claims(d, "b1fit_1", cal);
    ASSERT_EQ(fit.size(), 12u);
    for (const claim_row &c : fit) {
        EXPECT_EQ(c.slower, 1) << c.n;
        EXPECT_EQ(c.allowed, c.n < 256) << c.n;
        EXPECT_NEAR(c.median[0], 0.01, 1e-12);
        EXPECT_DOUBLE_EQ(c.p_holm[0], 12 * std::ldexp(1.0, -30));
    }
    const std::vector<claim_row> minus = claims(d, "b2minus", cal);
    ASSERT_EQ(minus.size(), 6u) << "B2⁻ has no plan in band 1";
    for (const claim_row &c : minus) {
        EXPECT_EQ(c.slower, 0) << "the same plan as B2_1: d = 0, p = 1";
        EXPECT_EQ(c.p[0], 1.0);
    }
    const std::vector<claim_row> v = claims(d, "vdsp", cal);
    ASSERT_EQ(v.size(), 6u);
    EXPECT_EQ(v[0].slower, -1) << "vDSP faster in every round: B2_1 is the slower";
    EXPECT_THROW(claims(d, "b5", cal), std::invalid_argument);
}

TEST(Outcomes, NothingThatNeedsE0OnceItEndedEarly)
{
    const std::vector<std::uint64_t> ns = unlisted(70000, 1u << 20, 12);
    const auto built = [&](char set) {
        builder b;
        for (std::size_t k = 0; k < ns.size(); ++k) {
            planted(b, ns[k], std::string(kClasses[k % 6]), 5.0, 0.1, 0.1, 0.002, set);
        }
        return b;
    };
    const auto unknown = [](builder b) {
        for (plan_row &p : b.plans) {
            if (p.role == "b3m" || p.role == "b4") {
                p.key = "NA";
                p.order = -1;
            }
        }
        return b;
    };
    const dataset whole = built('E').data(), d = unknown(built('E')).data(),
                  t = unknown(built('T')).data();
    EXPECT_FALSE(whole.no_choices);
    EXPECT_TRUE(d.no_choices);
    const std::string rep = report(d, 40), all = report(whole, 40);
    const std::string none = "\tnot computed: E0 ended early\n";
    for (const std::string line :
         {"G\tall\tfit 1", "G\tall\tfit 2", "G\tall\tfit 3", "regret", "planning", "break_even",
          "claims\tb3m vs b2_1", "G\tclass pow2\tfit 1", "regret\tclass pow2"}) {
        EXPECT_NE(rep.find("\n" + line + none), std::string::npos) << line << "\n" << rep;
        EXPECT_EQ(all.find(line + none), std::string::npos) << line;
    }
    EXPECT_EQ(rep.find("G_session"), std::string::npos);
    EXPECT_EQ(rep.find("regret\tb2_1"), std::string::npos);
    // What uses neither best_N nor B3m, B4 or planning time is as it was.
    const auto lines = [](const std::string &text, const std::string &head) {
        std::string out, line;
        std::istringstream in(text);
        while (std::getline(in, line)) {
            out += line.rfind(head, 0) == 0 ? line + "\n" : "";
        }
        return out;
    };
    for (const std::string head : {"tau_b", "prediction_error", "calibration", "claims\tb1fit_1",
                                   "claims\tb2minus", "claims\tvdsp"}) {
        EXPECT_FALSE(lines(rep, head).empty()) << head;
        EXPECT_EQ(lines(rep, head), lines(all, head)) << head;
    }
    // Test-B's confirmation needs both.
    EXPECT_NE(report(built('T').data(), 40, &d).find("confirm_G\tnot computed: E0 ended early\n"),
              std::string::npos);
    const std::string b = report(t, 40, &whole);
    EXPECT_NE(b.find("confirm_G\tnot computed: T0 ended early\n"), std::string::npos);
    EXPECT_NE(b.find("G\tall\tfit 1\tnot computed: T0 ended early\n"), std::string::npos);

    const planning_table some;
    EXPECT_THROW(report(d, 40, nullptr, &some), std::invalid_argument);
    EXPECT_NO_THROW(report(whole, 40, nullptr, &some));
    const auto refused = [&](const std::function<void(builder &)> &change) {
        builder x = unknown(built('E'));
        change(x);
        EXPECT_THROW(x.data(), std::invalid_argument);
    };
    refused([](builder &x) { // one length has its choices
        for (plan_row &p : x.plans) {
            if (p.n == x.plans[0].n && p.key == "NA") {
                p.key = "-";
            }
        }
    });
    refused([](builder &x) { // B4's are known
        for (plan_row &p : x.plans) {
            p.key = p.role == "b4" ? "-" : p.key;
        }
    });
    builder b0 = unknown(built('E')); // B0 has no such thing
    ASSERT_EQ(b0.plans[0].role, "b0");
    b0.plans[0].key = "NA";
    b0.plans[0].order = -1;
    try {
        b0.data();
        ADD_FAILURE() << "read";
    } catch (const std::invalid_argument &e) {
        EXPECT_NE(std::string(e.what()).find("b0 has the key NA"), std::string::npos) << e.what();
    }
    refused([](builder &x) {
        for (plan_row &p : x.plans) {
            p.order = p.role == "b3m" ? 9 : p.order;
        }
    });
}

TEST(Outcomes, TheLengthsLeftOutOfTheGapSetAndThoseTestBIsGivenWithout)
{
    const std::vector<std::uint64_t> ns = unlisted(70000, 1u << 20, 5);
    builder b;
    for (const std::uint64_t n : ns) {
        planted(b, n, "smooth", 5.0, 0.25, 0.1, 0.002, 'T');
    }
    // B2_1 is missing in T2 at the second length, the twin in T1 at the third, and B1'-fit_1 has no
    // plan at the fourth.
    std::erase_if(b.times, [&](const time_row &t) {
        return (t.n == ns[1] && t.session == 1 && t.key == "b2") ||
               (t.n == ns[2] && t.session == 0 && t.key == "twin") ||
               (t.n == ns[3] && t.key == "fit1");
    });
    for (plan_row &p : b.plans) {
        if (p.n == ns[3] && p.role == "b1fit_1") {
            p.key = "-";
            p.order = -1;
        }
    }
    const dataset d = b.data();
    const std::string rep = report(d, 40);
    const auto line = [&](std::size_t k, const std::string &rest) {
        return "\nleft_out\t" + std::to_string(ns[k]) + "\tsmooth\t" + rest + "\n";
    };
    EXPECT_NE(rep.find(line(1, "missing in T2\t0.25\tNA\t0.25")), std::string::npos) << rep;
    EXPECT_NE(rep.find(line(2, "missing in T1\t0.25\t0.25\t0.25")), std::string::npos) << rep;
    EXPECT_NE(rep.find(line(3, "no plan: b1fit_1\tNA\tNA\tNA")), std::string::npos) << rep;
    EXPECT_EQ(rep.find("left_out\t" + std::to_string(ns[0]) + "\t"), std::string::npos);
    EXPECT_EQ(rep.find("left_out\t" + std::to_string(ns[4]) + "\t"), std::string::npos);

    // Without some lengths: as if their rows were not there.
    builder less = b;
    std::erase_if(less.plans, [&](const plan_row &p) { return p.n == ns[0] || p.n == ns[1]; });
    std::erase_if(less.times, [&](const time_row &t) { return t.n == ns[0] || t.n == ns[1]; });
    EXPECT_EQ(report(without(d, {ns[0], 8, ns[1]}), 40), report(less.data(), 40));
    EXPECT_NE(report(without(d, {ns[0]}), 40), rep);

    // The two sets the plan names are test-B lengths, and 18 of them are deviation 10's.
    const std::vector<std::uint64_t> root = fcp::analysis::left_out_of_b("root18");
    EXPECT_EQ(fcp::analysis::left_out_of_b("n8"), std::vector<std::uint64_t>{8});
    EXPECT_EQ(root.size(), 18u);
    for (const std::uint64_t n : root) {
        EXPECT_EQ(prereg::split_of(n), prereg::split::test_b) << n;
    }
    EXPECT_EQ(prereg::split_of(8), prereg::split::test_b);
    EXPECT_THROW(fcp::analysis::left_out_of_b("n9"), std::invalid_argument);
}

TEST(Outcomes, TablesAndReport)
{
    builder b;
    const std::vector<std::uint64_t> ns = unlisted(70000, 1u << 20, 12); // band 3
    for (std::uint64_t k = 0; k < 12; ++k) {
        planted(b, ns[k], std::string(kClasses[k % 6]), 5.0, 0.1, 0.1, 0.002);
    }
    // The tables as text, read back.
    std::ostringstream p, t;
    p << "# made up\nn\tclass\trole\tkey\torder\tpredicted\n";
    for (const plan_row &r : b.plans) {
        p << r.n << '\t' << r.cls << '\t' << r.role << '\t' << r.key << '\t'
          << (r.order < 0 ? "NA" : std::to_string(r.order)) << '\t'
          << (std::isnan(r.predicted) ? "NA" : g17(r.predicted)) << '\n';
    }
    t << "n\tsession\tkey";
    for (int r = 1; r <= kRounds; ++r) {
        t << (r < 10 ? "\tt0" : "\tt") << r;
    }
    t << '\n';
    for (const time_row &r : b.times) {
        t << r.n << "\tE" << r.session + 1 << '\t' << r.key;
        for (double v : r.t) {
            t << '\t' << g17(v);
        }
        t << '\n';
    }
    std::istringstream pin(p.str()), tin(t.str());
    const dataset d = dataset_of(parse_plans(pin), parse_times(tin));
    EXPECT_EQ(d.set, 'E');
    EXPECT_EQ(d.lengths.size(), 12u);
    EXPECT_EQ(d.lengths[0].audit, std::vector<std::string>{"fast"});
    const std::string rep = report(d, 40);
    EXPECT_NE(rep.find("G\tall\tfit 1\t12\t"), std::string::npos) << rep;
    EXPECT_NE(rep.find("reported"), std::string::npos);
    // The planted twin is off by a constant, so every one of its 36 pairs fires: no claims in
    // band 3.
    EXPECT_NE(rep.find("calibration\t3\t36\t36\t"), std::string::npos) << rep;
    EXPECT_NE(rep.find("withheld"), std::string::npos);
    EXPECT_NE(rep.find("calibration\t0\t0\t0\t"), std::string::npos);

    // Refusals.
    auto refused = [](builder x) { EXPECT_THROW(x.data(), std::invalid_argument); };
    builder role = b;
    role.plans[0].role = "b5";
    refused(role);
    builder twice = b;
    twice.plans.push_back(twice.plans[0]);
    refused(twice);
    builder orders = b;
    orders.plans[1].order = 7; // b1 shares "b2" with b0, at another order
    refused(orders);
    builder same = b;
    same.plans[3].order = 0; // fit1's key at b2's order
    refused(same);
    builder unknown = b;
    unknown.times[0].key = "nope";
    refused(unknown);
    builder partial = b;
    partial.times[0].t[4] = kNaN;
    refused(partial);
    builder sets = b;
    sets.times[1].set = 'T';
    refused(sets);
    builder cls = b;
    cls.plans[0].cls = "pow3";
    refused(cls);
    builder orphan = b;
    orphan.times[0].n = 5;
    refused(orphan);
    builder dup = b;
    dup.times.push_back(dup.times[0]);
    refused(dup);
    builder reserved = b;
    reserved.plans[0].key = "twin";
    refused(reserved);
    std::istringstream bad("n\tsession\tkey\n");
    EXPECT_THROW(parse_times(bad), std::invalid_argument);
}

} // namespace
} // namespace fcp::analysis::outcomes
