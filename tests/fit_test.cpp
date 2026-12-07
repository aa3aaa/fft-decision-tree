// The fits' numerics (model/linalg.hpp, model/fit.hpp; docs/fit.md), on synthetic data. Nothing
// here plans or times a length: the rows are made up, and the only lengths read are the train
// lengths' classes, for the folds.
#include "fit.hpp"
#include "linalg.hpp"
#include "rng.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace fcp::model {
namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

double uniform(ref::SplitMix64 &g)
{
    return static_cast<double>(g.next() >> 11) * 0x1p-53;
}

matrix random_matrix(ref::SplitMix64 &g, std::size_t m, std::size_t n, double lo, double hi)
{
    matrix a(m, n);
    for (std::size_t i = 0; i < m; ++i) {
        for (std::size_t j = 0; j < n; ++j) {
            a(i, j) = lo + (hi - lo) * uniform(g);
        }
    }
    return a;
}

double objective(const matrix &a, std::span<const double> b, std::span<const double> x)
{
    const std::vector<double> ax = times(a, x);
    double s = 0;
    for (std::size_t i = 0; i < b.size(); ++i) {
        s += (ax[i] - b[i]) * (ax[i] - b[i]);
    }
    return s;
}

// ---- linalg ---------------------------------------------------------------------------------

TEST(FitLinalg, ReduceKeepsTheObjective)
{
    ref::SplitMix64 g(1);
    for (auto [m, n] : {std::pair<std::size_t, std::size_t>{50, 6}, {6, 6}, {3, 5}, {200, 1}}) {
        const matrix a = random_matrix(g, m, n, -1, 1);
        std::vector<double> b(m);
        for (double &v : b) {
            v = uniform(g) * 2 - 1;
        }
        const reduced q = reduce(a, b);
        ASSERT_EQ(q.r.rows(), n);
        for (std::size_t i = 0; i < n; ++i) {
            for (std::size_t j = 0; j < i; ++j) {
                EXPECT_EQ(q.r(i, j), 0.0);
            }
        }
        for (int trial = 0; trial < 10; ++trial) {
            std::vector<double> x(n);
            for (double &v : x) {
                v = uniform(g) * 4 - 2;
            }
            const double full = objective(a, b, x);
            const double small = objective(q.r, q.c, x) + q.rest;
            EXPECT_NEAR(small, full, 1e-12 * std::max(1.0, full)) << m << "x" << n;
        }
    }
}

// The NNLS optimum is the least objective over the subsets whose unconstrained solution is >= 0.
TEST(FitLinalg, NnlsIsTheBruteForceOptimum)
{
    ref::SplitMix64 g(2);
    for (int problem = 0; problem < 300; ++problem) {
        const std::size_t n = 1 + g.below(6);
        const std::size_t m = n + g.below(12);
        matrix a = random_matrix(g, m, n, -1, 1);
        // Some columns of other units, some repeated, some zero.
        for (std::size_t j = 0; j < n; ++j) {
            const std::uint64_t kind = g.below(8);
            for (std::size_t i = 0; i < m; ++i) {
                if (kind == 0) {
                    a(i, j) *= 1e6;
                } else if (kind == 1) {
                    a(i, j) *= 1e-6;
                } else if (kind == 2) {
                    a(i, j) = 0;
                } else if (kind == 3 && j > 0) {
                    a(i, j) = 2 * a(i, j - 1);
                }
            }
        }
        std::vector<double> b(m);
        for (double &v : b) {
            v = uniform(g) * 2 - 1;
        }
        const nnls_result r = nnls(a, b);
        ASSERT_TRUE(r.converged);
        for (double v : r.x) {
            EXPECT_GE(v, 0.0);
        }
        double best = objective(a, b, std::vector<double>(n, 0.0));
        for (std::uint64_t mask = 1; mask < (1u << n); ++mask) {
            std::vector<std::size_t> cols;
            for (std::size_t j = 0; j < n; ++j) {
                if (mask >> j & 1u) {
                    cols.push_back(j);
                }
            }
            const std::vector<double> z = least_squares(a, b, cols);
            if (std::all_of(z.begin(), z.end(), [](double v) { return v >= 0; })) {
                best = std::min(best, objective(a, b, z));
            }
        }
        const double got = objective(a, b, r.x);
        EXPECT_LE(got, best + 1e-9 * std::max(1.0, best)) << "problem " << problem;
        EXPECT_GE(got, best - 1e-9 * std::max(1.0, best)) << "problem " << problem;
    }
}

TEST(FitLinalg, NnlsMeetsTheOptimalityConditions)
{
    ref::SplitMix64 g(3);
    for (int problem = 0; problem < 100; ++problem) {
        const std::size_t n = 5 + g.below(36);
        const std::size_t m = n + 10 + g.below(200);
        const matrix a = random_matrix(g, m, n, 0, 1);
        std::vector<double> b(m);
        for (double &v : b) {
            v = uniform(g) * 2 - 0.5;
        }
        const nnls_result r = nnls(a, b);
        ASSERT_TRUE(r.converged);
        std::vector<double> res = times(a, r.x);
        for (std::size_t i = 0; i < m; ++i) {
            res[i] = b[i] - res[i];
        }
        for (std::size_t j = 0; j < n; ++j) {
            const std::vector<double> col = a.col(j);
            const double w = dot(col, res) / norm(col);
            const double tol = 1e-8 * norm(b);
            EXPECT_GE(r.x[j], 0.0);
            if (r.x[j] > 0) {
                EXPECT_NEAR(w, 0.0, tol) << "problem " << problem << " column " << j;
            } else {
                EXPECT_LE(w, tol) << "problem " << problem << " column " << j;
            }
        }
    }
}

TEST(FitLinalg, NnlsRecoversAnExactSolution)
{
    ref::SplitMix64 g(4);
    for (int problem = 0; problem < 50; ++problem) {
        const std::size_t n = 2 + g.below(20);
        const std::size_t m = 3 * n;
        const matrix a = random_matrix(g, m, n, 0, 1);
        std::vector<double> x(n);
        for (double &v : x) {
            v = g.below(3) == 0 ? 0.0 : uniform(g) * 10;
        }
        const nnls_result r = nnls(a, times(a, x));
        for (std::size_t j = 0; j < n; ++j) {
            EXPECT_NEAR(r.x[j], x[j], 1e-9 * (1 + x[j]));
        }
    }
}

TEST(FitLinalg, SingularValuesConditionAndVifs)
{
    matrix d(4, 3);
    d(0, 0) = 3;
    d(1, 1) = -5;
    d(2, 2) = 0.5;
    const std::vector<double> s = singular_values(d);
    ASSERT_EQ(s.size(), 3u);
    EXPECT_NEAR(s[0], 5, 1e-14);
    EXPECT_NEAR(s[1], 3, 1e-14);
    EXPECT_NEAR(s[2], 0.5, 1e-14);
    // Unit columns of a diagonal matrix: perfectly conditioned, no inflation.
    EXPECT_NEAR(condition_number(d), 1, 1e-14);
    for (double v : vifs(d)) {
        EXPECT_NEAR(v, 1, 1e-14);
    }

    // Two unit columns at cosine c: singular values sqrt(1 + c) and sqrt(1 - c), VIF 1 / (1 - c^2).
    const double c = 0.9;
    matrix two(2, 2);
    two(0, 0) = 1;
    two(0, 1) = c;
    two(1, 1) = std::sqrt(1 - c * c);
    EXPECT_NEAR(condition_number(two), std::sqrt((1 + c) / (1 - c)), 1e-12);
    for (double v : vifs(two)) {
        EXPECT_NEAR(v, 1 / (1 - c * c), 1e-10);
    }

    // The sum of squares of the singular values is the Frobenius norm's square.
    ref::SplitMix64 g(5);
    const matrix a = random_matrix(g, 30, 7, -1, 1);
    double frob = 0;
    for (std::size_t i = 0; i < 30; ++i) {
        for (std::size_t j = 0; j < 7; ++j) {
            frob += a(i, j) * a(i, j);
        }
    }
    double sum = 0;
    for (double v : singular_values(a)) {
        sum += v * v;
    }
    EXPECT_NEAR(sum, frob, 1e-12 * frob);

    // A column in the others' span: every member of the dependence is inflated without bound, the
    // independent column is not.
    matrix dep(20, 4);
    for (std::size_t i = 0; i < 20; ++i) {
        dep(i, 0) = uniform(g);
        dep(i, 1) = uniform(g);
        dep(i, 2) = dep(i, 0) + 3 * dep(i, 1);
        dep(i, 3) = uniform(g);
    }
    const std::vector<double> v = vifs(dep);
    EXPECT_GT(v[0], 1e12);
    EXPECT_GT(v[1], 1e12);
    EXPECT_GT(v[2], 1e12);
    EXPECT_LT(v[3], 10);
    EXPECT_GT(condition_number(dep), 1e12);

    matrix zero(3, 2);
    zero(0, 0) = 1;
    EXPECT_EQ(condition_number(zero), kInf);
    EXPECT_EQ(vifs(zero)[1], kInf);
}

// ---- the fit ------------------------------------------------------------------------------

TEST(Fit, LambdaGrid)
{
    const std::vector<double> l = lambda_grid();
    ASSERT_EQ(l.size(), 18u);
    EXPECT_EQ(l[0], 0.0);
    EXPECT_DOUBLE_EQ(l[1], 1e-6);
    EXPECT_DOUBLE_EQ(l[13], 1.0);
    EXPECT_DOUBLE_EQ(l[17], 100.0);
    EXPECT_TRUE(std::is_sorted(l.begin(), l.end()));
}

std::vector<classed_length> train()
{
    std::ifstream in(FCP_LENGTHS_TSV);
    return train_lengths(in);
}

TEST(Fit, FoldsOfTheTrainLengths)
{
    const std::vector<classed_length> t = train();
    ASSERT_EQ(t.size(), 160u);
    std::map<std::uint64_t, std::string> cls;
    for (const classed_length &l : t) {
        cls[l.n] = l.cls;
    }
    for (std::uint64_t seed :
         {0x4643504649543031ULL, 0x4643504649543032ULL, 0x4643504649543033ULL}) {
        const std::map<std::uint64_t, unsigned> f = folds_of(t, seed);
        ASSERT_EQ(f.size(), 160u);
        std::map<unsigned, std::size_t> size;
        std::map<unsigned, std::set<std::string>> classes;
        for (const auto &[n, fold] : f) {
            ASSERT_LT(fold, kFolds);
            ++size[fold];
            classes[fold].insert(cls[n]);
        }
        for (unsigned k = 0; k < kFolds; ++k) {
            EXPECT_EQ(size[k], 32u);
            EXPECT_EQ(classes[k].size(), 6u) << "every fold has every class";
        }
        // The same seed gives the same folds; the order of the input does not matter.
        std::vector<classed_length> reversed(t.rbegin(), t.rend());
        EXPECT_EQ(folds_of(reversed, seed), f);
    }
    EXPECT_NE(folds_of(t, 0x4643504649543031ULL), folds_of(t, 0x4643504649543032ULL));
}

TEST(Fit, FoldsAreTheShuffleOfGenLengths)
{
    // Five pow2 lengths, two folds: the members ascending, then Fisher-Yates from the top with
    // below(i + 1), dealt in turn; the turn goes on into the next class.
    const std::vector<classed_length> l{{64, "pow2"}, {8, "pow2"},   {16, "pow2"},
                                        {32, "pow2"}, {128, "pow2"}, {9, "smooth"}};
    ref::SplitMix64 g(77);
    std::vector<std::uint64_t> m{8, 16, 32, 64, 128};
    for (std::size_t i = m.size(); i-- > 1;) {
        std::swap(m[i], m[g.below(i + 1)]);
    }
    const std::map<std::uint64_t, unsigned> f = folds_of(l, 77, 2);
    for (std::size_t k = 0; k < m.size(); ++k) {
        EXPECT_EQ(f.at(m[k]), k % 2);
    }
    EXPECT_EQ(f.at(9), 1u);
    EXPECT_THROW(folds_of(l, 1, 0), std::invalid_argument);
    const std::vector<classed_length> bad{{8, "pow3"}};
    EXPECT_THROW(folds_of(bad, 1), std::invalid_argument);
    const std::vector<classed_length> twice{{8, "pow2"}, {8, "pow2"}};
    EXPECT_THROW(folds_of(twice, 1), std::invalid_argument);
    std::istringstream nohead("8\tpow2\ttrain\t3\n");
    EXPECT_THROW(train_lengths(nohead), std::invalid_argument);
}

// Synthetic plans: `lengths` lengths with `per` rows each, p features of integer counts with
// different scales, times phi · θ* with a relative noise of up to `noise`.
struct synthetic {
    fit_input in;
    std::vector<double> truth;
    std::map<std::uint64_t, unsigned> folds;
};

synthetic make(std::uint64_t seed, std::size_t lengths, std::size_t per, std::size_t p,
               double noise)
{
    ref::SplitMix64 g(seed);
    synthetic s;
    s.truth.resize(p);
    // Features in different units (counts up to 100 · 10^e), each carrying a like share of the
    // time (θ* near 10^-e), so that every coefficient is within the data's reach.
    std::vector<double> unit(p);
    for (std::size_t f = 0; f < p; ++f) {
        unit[f] = std::pow(10.0, static_cast<double>((f * 7) % 5));
        s.truth[f] = (0.5 + uniform(g)) / unit[f];
        s.in.names.push_back("f" + std::to_string(f));
    }
    s.in.prior = s.truth;
    s.in.free.assign(p, true);
    s.in.phi = matrix(lengths * per, p);
    for (std::size_t n = 0; n < lengths; ++n) {
        for (std::size_t r = 0; r < per; ++r) {
            const std::size_t i = n * per + r;
            double t = 0;
            for (std::size_t f = 0; f < p; ++f) {
                s.in.phi(i, f) = std::floor(uniform(g) * 100 * unit[f]);
                t += s.in.phi(i, f) * s.truth[f];
            }
            s.in.length.push_back(1000 + n);
            s.in.time.push_back(std::max(t, 1e-9) * (1 + noise * (2 * uniform(g) - 1)));
        }
        s.folds[1000 + n] = static_cast<unsigned>(n % kFolds);
    }
    return s;
}

TEST(Fit, RecoversTheCoefficientsOfExactData)
{
    synthetic s = make(10, 40, 8, 6, 0);
    for (double &v : s.in.prior) {
        v *= 3; // a wrong prior: with λ = 0 it must not matter
    }
    const std::vector<double> zero{0.0};
    const fit_result r = fit(s.in, s.folds, zero);
    ASSERT_EQ(r.theta.size(), 6u);
    for (std::size_t f = 0; f < 6; ++f) {
        EXPECT_NEAR(r.theta[f], s.truth[f], 1e-9 * s.truth[f]) << f;
    }
    EXPECT_LT(r.rms_relative, 1e-12);
    EXPECT_TRUE(r.merges.empty());
    EXPECT_EQ(r.lengths, 40u);
}

TEST(Fit, RecoversTheCoefficientsOfNoisyData)
{
    synthetic s = make(11, 160, 32, 8, 0.02);
    for (std::size_t f = 0; f < s.in.prior.size(); ++f) {
        s.in.prior[f] *= f % 2 == 0 ? 2.0 : 0.5;
    }
    const fit_result r = fit(s.in, s.folds, lambda_grid());
    for (std::size_t f = 0; f < 8; ++f) {
        EXPECT_NEAR(r.theta[f], s.truth[f], 0.05 * s.truth[f]) << f;
    }
    EXPECT_LT(r.rms_relative, 0.02);
    EXPECT_EQ(r.cv_error.size(), 18u);
}

TEST(Fit, TheRidgePullsTowardThePrior)
{
    synthetic s = make(12, 30, 8, 5, 0.01);
    for (std::size_t f = 0; f < 5; ++f) {
        s.in.prior[f] = s.truth[f] * (1.5 + 0.1 * static_cast<double>(f));
    }
    const std::vector<double> huge{1e8};
    const fit_result r = fit(s.in, s.folds, huge);
    for (std::size_t f = 0; f < 5; ++f) {
        EXPECT_NEAR(r.theta[f], s.in.prior[f], 1e-4 * s.in.prior[f]) << f;
    }
    // With the prior right and noisy data, cross-validation takes some of the prior; with the
    // prior far off and clean data, it takes almost none.
    synthetic good = make(13, 60, 8, 5, 0.3);
    EXPECT_GT(fit(good.in, good.folds, lambda_grid()).lambda, 0.0);
    synthetic bad = make(14, 60, 8, 5, 0.001);
    for (double &v : bad.in.prior) {
        v *= 50;
    }
    EXPECT_LE(fit(bad.in, bad.folds, lambda_grid()).lambda, 1e-4);
}

TEST(Fit, EachLengthWeighsTheSame)
{
    // Repeating every row of one length k times changes nothing: its rows' weights divide by k.
    synthetic s = make(15, 25, 6, 4, 0.05);
    const fit_result base = fit(s.in, s.folds, lambda_grid());
    fit_input more = s.in;
    std::vector<std::size_t> rows;
    for (std::size_t i = 0; i < s.in.length.size(); ++i) {
        rows.push_back(i);
        if (s.in.length[i] == 1003) {
            rows.push_back(i);
            rows.push_back(i);
        }
    }
    more.phi = matrix(rows.size(), 4);
    more.length.clear();
    more.time.clear();
    for (std::size_t k = 0; k < rows.size(); ++k) {
        for (std::size_t f = 0; f < 4; ++f) {
            more.phi(k, f) = s.in.phi(rows[k], f);
        }
        more.length.push_back(s.in.length[rows[k]]);
        more.time.push_back(s.in.time[rows[k]]);
    }
    const fit_result r = fit(more, s.folds, lambda_grid());
    EXPECT_EQ(r.lambda, base.lambda);
    for (std::size_t f = 0; f < 4; ++f) {
        EXPECT_NEAR(r.theta[f], base.theta[f], 1e-9 * base.theta[f]);
    }
}

TEST(Fit, ScalingTheUnitScalesTheFit)
{
    synthetic s = make(16, 30, 8, 5, 0.05);
    const fit_result base = fit(s.in, s.folds, lambda_grid());
    fit_input doubled = s.in;
    for (double &t : doubled.time) {
        t *= 2;
    }
    for (double &v : doubled.prior) {
        v *= 2;
    }
    const fit_result r = fit(doubled, s.folds, lambda_grid());
    EXPECT_EQ(r.lambda, base.lambda);
    for (std::size_t f = 0; f < 5; ++f) {
        EXPECT_NEAR(r.theta[f], 2 * base.theta[f], 1e-9 * base.theta[f]);
    }
}

TEST(Fit, FixedAndUnseenCoefficients)
{
    synthetic s = make(17, 30, 8, 6, 0);
    // Coefficient 4 is not fitted (as B1′-fit has the coefficients it does not keep): it is 0
    // whatever its prior and data. Coefficient 5 appears in no row: it keeps its prior.
    s.in.free[4] = false;
    for (std::size_t i = 0; i < s.in.phi.rows(); ++i) {
        s.in.phi(i, 5) = 0;
    }
    s.in.prior[5] = 7.5;
    const fit_result r = fit(s.in, s.folds, lambda_grid());
    EXPECT_EQ(r.theta[4], 0.0);
    EXPECT_EQ(r.theta[5], 7.5);
    ASSERT_EQ(r.no_data.size(), 1u);
    EXPECT_EQ(r.no_data[0], 5u);
    EXPECT_TRUE(std::isnan(r.vif_before[4]));
    EXPECT_TRUE(std::isnan(r.vif_before[5]));
    for (const merged &g : r.groups) {
        for (std::size_t f : g.members) {
            EXPECT_NE(f, 4u);
            EXPECT_NE(f, 5u);
        }
    }
}

TEST(Fit, CollinearCoefficientsAreMerged)
{
    // Feature 1 is twice feature 0 in every row: the data fix only θ0 + 2 θ1.
    synthetic s = make(18, 40, 8, 4, 0.01);
    double combined = s.truth[0] + 2 * s.truth[1];
    fit_input in = s.in;
    for (std::size_t i = 0; i < in.phi.rows(); ++i) {
        in.phi(i, 1) = 2 * in.phi(i, 0);
        double t = 0;
        for (std::size_t f = 0; f < 4; ++f) {
            t += in.phi(i, f) * s.truth[f];
        }
        in.time[i] = t;
    }
    in.prior = {3.0, 1.0, s.truth[2], s.truth[3]};
    const fit_result r = fit(in, s.folds, lambda_grid());
    ASSERT_EQ(r.merges.size(), 1u);
    EXPECT_GT(r.merges[0].vif, kVifLimit);
    EXPECT_NEAR(r.merges[0].cosine, 1.0, 1e-12);
    EXPECT_GT(r.vif_before[0], 1e10);
    ASSERT_EQ(r.groups.size(), 3u);
    EXPECT_EQ(r.groups[0].members, (std::vector<std::size_t>{0, 1}));
    EXPECT_EQ(r.groups[0].ratio, (std::vector<double>{3.0, 1.0}));
    for (double v : r.vif_after) {
        EXPECT_LE(v, kVifLimit);
    }
    // The priors' ratio stands, and the data's combination is met.
    EXPECT_NEAR(r.theta[0] / r.theta[1], 3.0, 1e-12);
    EXPECT_NEAR(r.theta[0] + 2 * r.theta[1], combined, 1e-6 * combined);
    EXPECT_GT(r.condition_before, 1e10);
    EXPECT_LT(r.condition_after, 1e3);

    // A member whose prior is 0 stays 0, and the other carries the combination.
    in.prior[1] = 0;
    const fit_result z = fit(in, s.folds, lambda_grid());
    ASSERT_EQ(z.merges.size(), 1u);
    EXPECT_EQ(z.groups[0].ratio, (std::vector<double>{3.0, 0.0}));
    EXPECT_EQ(z.theta[1], 0.0);
    EXPECT_NEAR(z.theta[0], combined, 1e-6 * combined);
    // Both priors 0: the merged coefficients are equal.
    in.prior[0] = 0;
    const fit_result e = fit(in, s.folds, lambda_grid());
    ASSERT_EQ(e.merges.size(), 1u);
    EXPECT_EQ(e.groups[0].ratio, (std::vector<double>{1.0, 1.0}));
    EXPECT_NEAR(e.theta[0], e.theta[1], 1e-12 * e.theta[0]);
    EXPECT_NEAR(3 * e.theta[0], combined, 1e-6 * combined);

    // No merge with an infinite limit; a limit below 1 is refused.
    const fit_result none =
        fit(in, s.folds, lambda_grid(), std::numeric_limits<double>::infinity());
    EXPECT_TRUE(none.merges.empty());
    EXPECT_THROW(fit(in, s.folds, lambda_grid(), 0.5), std::invalid_argument);
}

// The partner of a merge is the group that carries the worst one's column, not merely the one at
// the smallest angle to it. The shape of Stage A's twiddle count: t is spread over six block-sparse
// columns x0..x5 (each row has one of them, as each codelet case has one radix), t = sum (k+1) x_k
// plus a little noise, and s is a dense column in no relation to t. Every x_k is at a large angle
// to t, s at a smaller one; the regression puts the largest share on x5.
TEST(Fit, TheMergePartnerCarriesTheCollinearity)
{
    ref::SplitMix64 g(20);
    fit_input in;
    in.names = {"x0", "x1", "x2", "x3", "x4", "x5", "t", "s"};
    in.prior.assign(8, 1.0);
    in.free.assign(8, true);
    const std::size_t per = 40;
    in.phi = matrix(6 * per, 8);
    for (std::size_t k = 0; k < 6; ++k) {
        for (std::size_t r = 0; r < per; ++r) {
            const std::size_t i = k * per + r;
            const double x = 1 + 100 * uniform(g);
            in.phi(i, k) = x;
            in.phi(i, 6) = static_cast<double>(k + 1) * x * (1 + 0.001 * (uniform(g) - 0.5));
            in.phi(i, 7) = 1 + 100 * uniform(g);
            in.length.push_back(i);
            in.time.push_back(in.phi(i, k) + in.phi(i, 6) + in.phi(i, 7));
        }
    }
    const std::vector<double> zero{0.0};
    const fit_result r = fit(in, {}, zero);
    ASSERT_EQ(r.merges.size(), 1u);
    EXPECT_EQ(r.merges[0].worst, 6u);
    EXPECT_EQ(r.merges[0].partner, 5u);
    // The angle rule would have taken s.
    const std::vector<double> t = in.phi.col(6);
    const std::vector<double> x5 = in.phi.col(5);
    const std::vector<double> sc = in.phi.col(7);
    EXPECT_GT(dot(t, sc) / (norm(t) * norm(sc)), dot(t, x5) / (norm(t) * norm(x5)));
    for (double v : r.vif_after) {
        EXPECT_LE(v, kVifLimit);
    }
}

TEST(Fit, Refusals)
{
    synthetic s = make(19, 10, 4, 3, 0);
    const std::vector<double> grid = lambda_grid();
    {
        fit_input in = s.in;
        in.time[3] = 0;
        EXPECT_THROW(fit(in, s.folds, grid), std::invalid_argument);
    }
    {
        fit_input in = s.in;
        in.prior[0] = -1;
        EXPECT_THROW(fit(in, s.folds, grid), std::invalid_argument);
    }
    {
        fit_input in = s.in;
        in.phi(0, 0) = -1;
        EXPECT_THROW(fit(in, s.folds, grid), std::invalid_argument);
    }
    {
        fit_input in = s.in;
        in.free.pop_back();
        EXPECT_THROW(fit(in, s.folds, grid), std::invalid_argument);
    }
    {
        std::map<std::uint64_t, unsigned> folds = s.folds;
        folds.erase(1002);
        EXPECT_THROW(fit(s.in, folds, grid), std::invalid_argument);
        const std::vector<double> one{0.0};
        EXPECT_NO_THROW(fit(s.in, folds, one)) << "one λ needs no folds";
    }
    const std::vector<double> negative{-1.0, 0.0};
    EXPECT_THROW(fit(s.in, s.folds, negative), std::invalid_argument);
    EXPECT_THROW(fit(s.in, s.folds, std::vector<double>{}), std::invalid_argument);
}

} // namespace
} // namespace fcp::model
