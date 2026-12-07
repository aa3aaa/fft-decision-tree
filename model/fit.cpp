#include "fit.hpp"

#include "rng.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>
#include <string_view>

namespace fcp::model {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

constexpr std::array<std::string_view, 6> kClasses{"pow2",         "smooth",      "coprime",
                                                   "prime_smooth", "prime_rough", "large_pf"};

void refuse(const char *what)
{
    throw std::invalid_argument(std::string("fit: ") + what);
}

void check(const fit_input &in)
{
    const std::size_t p = in.names.size();
    if (in.prior.size() != p || in.free.size() != p || in.phi.cols() != p) {
        refuse("names, prior, free and phi's columns differ in number");
    }
    if (in.length.size() != in.phi.rows() || in.time.size() != in.phi.rows()) {
        refuse("length, phi's rows and time differ in number");
    }
    for (double v : in.prior) {
        if (!std::isfinite(v) || v < 0) {
            refuse("a prior is negative or not finite");
        }
    }
    for (double v : in.time) {
        if (!std::isfinite(v) || v <= 0) {
            refuse("a time is not finite and above 0");
        }
    }
    for (std::size_t i = 0; i < in.phi.rows(); ++i) {
        for (std::size_t j = 0; j < p; ++j) {
            if (!std::isfinite(in.phi(i, j)) || in.phi(i, j) < 0) {
                refuse("a feature is negative or not finite");
            }
        }
    }
}

// The fitted groups' columns: G(i, g) = sum over members f of ratio_f · A(i, f).
matrix group_columns(const matrix &a, const std::vector<merged> &groups)
{
    matrix g(a.rows(), groups.size());
    for (std::size_t i = 0; i < a.rows(); ++i) {
        for (std::size_t k = 0; k < groups.size(); ++k) {
            double s = 0;
            for (std::size_t m = 0; m < groups[k].members.size(); ++m) {
                s += groups[k].ratio[m] * a(i, groups[k].members[m]);
            }
            g(i, k) = s;
        }
    }
    return g;
}

// The value of c that best matches the members' priors: sum ratio·prior / sum ratio^2.
double prior_value(const merged &g, const std::vector<double> &prior)
{
    double num = 0;
    double den = 0;
    for (std::size_t m = 0; m < g.members.size(); ++m) {
        num += g.ratio[m] * prior[g.members[m]];
        den += g.ratio[m] * g.ratio[m];
    }
    return den > 0 ? num / den : 0.0;
}

// The fit on some rows, reduced once for every λ: the groups whose column is not 0 on those rows
// (live), their data part as reduce() gives it, and each member's D_f. A group whose column is 0
// there takes its prior value.
struct prepared {
    std::vector<std::size_t> live;
    reduced q;
    std::vector<std::vector<double>> d; // per live group, per member
    std::vector<double> fixed;          // per group: the prior value (used where not live)
};

prepared prepare(const matrix &a, const std::vector<double> &b, const std::vector<merged> &groups,
                 const std::vector<double> &prior, const std::vector<std::size_t> &rows)
{
    matrix sub(rows.size(), a.cols());
    std::vector<double> rhs(rows.size());
    for (std::size_t k = 0; k < rows.size(); ++k) {
        for (std::size_t j = 0; j < a.cols(); ++j) {
            sub(k, j) = a(rows[k], j);
        }
        rhs[k] = b[rows[k]];
    }
    const matrix g = group_columns(sub, groups);
    prepared pr;
    for (std::size_t k = 0; k < groups.size(); ++k) {
        pr.fixed.push_back(prior_value(groups[k], prior));
        if (norm(g.col(k)) > 0) {
            pr.live.push_back(k);
        }
    }
    matrix gl(g.rows(), pr.live.size());
    for (std::size_t i = 0; i < g.rows(); ++i) {
        for (std::size_t k = 0; k < pr.live.size(); ++k) {
            gl(i, k) = g(i, pr.live[k]);
        }
    }
    pr.q = reduce(gl, rhs);
    for (std::size_t k : pr.live) {
        std::vector<double> dk;
        for (std::size_t f : groups[k].members) {
            dk.push_back(norm(sub.col(f)));
        }
        pr.d.push_back(dk);
    }
    return pr;
}

// The fitted values c of the groups: NNLS of the reduced data rows and one ridge row per member,
// sqrt(λ) · D_f · (c · ratio_f - θ0_f).
std::vector<double> solve(const prepared &pr, const std::vector<merged> &groups,
                          const std::vector<double> &prior, double lambda)
{
    std::vector<double> c = pr.fixed;
    const std::size_t nl = pr.live.size();
    if (nl == 0) {
        return c;
    }
    std::size_t ridge_rows = 0;
    for (std::size_t k : pr.live) {
        ridge_rows += groups[k].members.size();
    }
    matrix sys(nl + ridge_rows, nl);
    std::vector<double> y(sys.rows(), 0.0);
    for (std::size_t i = 0; i < nl; ++i) {
        for (std::size_t k = 0; k < nl; ++k) {
            sys(i, k) = pr.q.r(i, k);
        }
        y[i] = pr.q.c[i];
    }
    const double s = std::sqrt(lambda);
    std::size_t row = nl;
    for (std::size_t k = 0; k < nl; ++k) {
        const merged &grp = groups[pr.live[k]];
        for (std::size_t m = 0; m < grp.members.size(); ++m) {
            sys(row, k) = s * pr.d[k][m] * grp.ratio[m];
            y[row] = s * pr.d[k][m] * prior[grp.members[m]];
            ++row;
        }
    }
    const nnls_result r = nnls(sys, y);
    for (std::size_t k = 0; k < nl; ++k) {
        c[pr.live[k]] = r.x[k];
    }
    return c;
}

std::vector<double> theta_of(const fit_input &in, const std::vector<merged> &groups,
                             const std::vector<double> &c)
{
    std::vector<double> theta(in.names.size(), 0.0);
    for (std::size_t f = 0; f < theta.size(); ++f) {
        if (in.free[f]) {
            theta[f] = in.prior[f]; // no data: the prior stands (overwritten below if fitted)
        }
    }
    for (std::size_t k = 0; k < groups.size(); ++k) {
        for (std::size_t m = 0; m < groups[k].members.size(); ++m) {
            theta[groups[k].members[m]] = c[k] * groups[k].ratio[m];
        }
    }
    return theta;
}

// The weighted squared error of θ over the rows listed.
double error_on(const matrix &a, const std::vector<double> &b, std::span<const double> theta,
                const std::vector<std::size_t> &rows)
{
    double e = 0;
    for (std::size_t i : rows) {
        double pred = 0;
        for (std::size_t j = 0; j < a.cols(); ++j) {
            pred += a(i, j) * theta[j];
        }
        e += (b[i] - pred) * (b[i] - pred);
    }
    return e;
}

struct weighted {
    matrix a;              // sqrt(w_i) · phi
    std::vector<double> b; // sqrt(w_i) · t_i
    std::size_t lengths = 0;
};

weighted weigh(const fit_input &in)
{
    std::map<std::uint64_t, std::size_t> per_length;
    for (std::uint64_t n : in.length) {
        ++per_length[n];
    }
    weighted w;
    w.a = matrix(in.phi.rows(), in.phi.cols());
    w.b.resize(in.phi.rows());
    w.lengths = per_length.size();
    for (std::size_t i = 0; i < in.phi.rows(); ++i) {
        const double sw =
            1.0 / (std::sqrt(static_cast<double>(per_length[in.length[i]])) * in.time[i]);
        for (std::size_t j = 0; j < in.phi.cols(); ++j) {
            w.a(i, j) = sw * in.phi(i, j);
        }
        w.b[i] = sw * in.time[i];
    }
    return w;
}

} // namespace

std::vector<double> lambda_grid()
{
    std::vector<double> g{0.0};
    for (int k = -12; k <= 4; ++k) {
        g.push_back(std::pow(10.0, k / 2.0));
    }
    return g;
}

std::vector<classed_length> train_lengths(std::istream &tsv)
{
    std::vector<classed_length> out;
    std::string line;
    bool header = false;
    while (std::getline(tsv, line)) {
        if (line.empty() || line[0] == '#') {
            continue;
        }
        if (!header) {
            if (line != "n\tclass\tsplit\toctave") {
                throw std::invalid_argument("train_lengths: not the lengths table's header");
            }
            header = true;
            continue;
        }
        std::vector<std::string> fields;
        std::size_t at = 0;
        for (;;) {
            const std::size_t tab = line.find('\t', at);
            fields.push_back(
                line.substr(at, tab == std::string::npos ? std::string::npos : tab - at));
            if (tab == std::string::npos) {
                break;
            }
            at = tab + 1;
        }
        if (fields.size() != 4 || fields[0].empty() || fields[0].size() > 19 ||
            fields[0].find_first_not_of("0123456789") != std::string::npos) {
            throw std::invalid_argument("train_lengths: a malformed row");
        }
        if (fields[2] == "train") {
            out.push_back({std::stoull(fields[0]), fields[1]});
        }
    }
    if (!header) {
        throw std::invalid_argument("train_lengths: no header");
    }
    return out;
}

std::map<std::uint64_t, unsigned> folds_of(std::span<const classed_length> lengths,
                                           std::uint64_t seed, unsigned k)
{
    if (k == 0) {
        throw std::invalid_argument("folds_of: no fold");
    }
    std::map<std::string_view, std::vector<std::uint64_t>> by_class;
    std::set<std::uint64_t> seen;
    for (const classed_length &l : lengths) {
        if (std::find(kClasses.begin(), kClasses.end(), l.cls) == kClasses.end()) {
            throw std::invalid_argument("folds_of: unknown class " + l.cls);
        }
        if (!seen.insert(l.n).second) {
            throw std::invalid_argument("folds_of: length " + std::to_string(l.n) + " twice");
        }
        by_class[*std::find(kClasses.begin(), kClasses.end(), l.cls)].push_back(l.n);
    }
    ref::SplitMix64 rng(seed);
    std::map<std::uint64_t, unsigned> folds;
    unsigned turn = 0;
    for (std::string_view cls : kClasses) {
        std::vector<std::uint64_t> members = by_class[cls];
        std::sort(members.begin(), members.end());
        for (std::size_t i = members.size(); i-- > 1;) {
            std::swap(members[i], members[rng.below(i + 1)]);
        }
        for (std::uint64_t n : members) {
            folds[n] = turn;
            turn = (turn + 1) % k;
        }
    }
    return folds;
}

double rms_relative(const fit_input &in, std::span<const double> theta)
{
    check(in);
    const weighted w = weigh(in);
    std::vector<std::size_t> all(in.phi.rows());
    for (std::size_t i = 0; i < all.size(); ++i) {
        all[i] = i;
    }
    return w.lengths == 0
               ? 0.0
               : std::sqrt(error_on(w.a, w.b, theta, all) / static_cast<double>(w.lengths));
}

fit_result fit(const fit_input &in, const std::map<std::uint64_t, unsigned> &folds,
               std::span<const double> lambdas, double vif_limit)
{
    check(in);
    if (lambdas.empty()) {
        refuse("no λ");
    }
    if (std::isnan(vif_limit) || vif_limit < 1) {
        refuse("a VIF limit below 1");
    }
    for (double l : lambdas) {
        if (!std::isfinite(l) || l < 0) {
            refuse("a λ is negative or not finite");
        }
    }
    const bool cross_validate = lambdas.size() > 1;
    if (cross_validate) {
        for (std::uint64_t n : in.length) {
            if (folds.find(n) == folds.end()) {
                refuse("a row's length has no fold");
            }
        }
    }
    const std::size_t p = in.names.size();
    const weighted w = weigh(in);

    fit_result out;
    out.lengths = w.lengths;
    out.lambdas.assign(lambdas.begin(), lambdas.end());
    out.vif_before.assign(p, kNaN);

    // The fitted coefficients, each its own group to begin with.
    std::vector<merged> groups;
    for (std::size_t f = 0; f < p; ++f) {
        if (!in.free[f]) {
            continue;
        }
        if (norm(w.a.col(f)) > 0) {
            groups.push_back({{f}, {1.0}});
        } else {
            out.no_data.push_back(f);
        }
    }

    if (!groups.empty()) {
        const matrix g0 = group_columns(w.a, groups);
        out.condition_before = condition_number(g0);
        const std::vector<double> v0 = vifs(g0);
        for (std::size_t k = 0; k < groups.size(); ++k) {
            out.vif_before[groups[k].members[0]] = v0[k];
        }
        for (;;) {
            const matrix g = group_columns(w.a, groups);
            const std::vector<double> v = vifs(g);
            std::size_t worst = 0;
            for (std::size_t k = 1; k < v.size(); ++k) {
                if (v[k] > v[worst]) {
                    worst = k;
                }
            }
            if (groups.size() == 1 || !(v[worst] > vif_limit)) {
                out.vif_after = v;
                out.condition_after = condition_number(g);
                break;
            }
            // The partner: the group that carries the most of the worst one's column, by the
            // regression of the worst column on the others, every column at unit length.
            std::vector<std::size_t> others;
            for (std::size_t k = 0; k < groups.size(); ++k) {
                if (k != worst) {
                    others.push_back(k);
                }
            }
            matrix unit(g.rows(), groups.size());
            std::vector<double> lens(groups.size());
            for (std::size_t k = 0; k < groups.size(); ++k) {
                lens[k] = norm(g.col(k));
                for (std::size_t i = 0; i < g.rows(); ++i) {
                    unit(i, k) = g(i, k) / lens[k];
                }
            }
            const std::vector<double> beta = least_squares(unit, unit.col(worst), others);
            std::size_t partner = others[0];
            for (std::size_t k : others) {
                if (std::abs(beta[k]) > std::abs(beta[partner])) {
                    partner = k;
                }
            }
            const double best = dot(unit.col(worst), unit.col(partner));
            out.merges.push_back(
                {groups[worst].members[0], groups[partner].members[0], v[worst], best});
            merged joined;
            joined.members = groups[worst].members;
            joined.members.insert(joined.members.end(), groups[partner].members.begin(),
                                  groups[partner].members.end());
            std::sort(joined.members.begin(), joined.members.end());
            // The priors' ratios; a member whose prior is 0 stays 0. With every prior 0, equal.
            bool any_positive = false;
            for (std::size_t f : joined.members) {
                any_positive = any_positive || in.prior[f] > 0;
            }
            for (std::size_t f : joined.members) {
                joined.ratio.push_back(any_positive ? in.prior[f] : 1.0);
            }
            const std::size_t keep = std::min(worst, partner);
            const std::size_t drop = std::max(worst, partner);
            groups[keep] = joined;
            groups.erase(groups.begin() + static_cast<std::ptrdiff_t>(drop));
        }
    }
    out.groups = groups;

    std::vector<std::size_t> all(in.phi.rows());
    for (std::size_t i = 0; i < all.size(); ++i) {
        all[i] = i;
    }

    out.lambda = lambdas[0];
    if (cross_validate) {
        unsigned k = 0;
        for (const auto &[n, fold] : folds) {
            k = std::max(k, fold + 1);
        }
        out.cv_error.assign(lambdas.size(), 0.0);
        for (unsigned fold = 0; fold < k; ++fold) {
            std::vector<std::size_t> fitting;
            std::vector<std::size_t> held;
            for (std::size_t i = 0; i < in.length.size(); ++i) {
                (folds.at(in.length[i]) == fold ? held : fitting).push_back(i);
            }
            if (held.empty()) {
                continue;
            }
            const prepared pr = prepare(w.a, w.b, groups, in.prior, fitting);
            for (std::size_t l = 0; l < lambdas.size(); ++l) {
                const std::vector<double> c = solve(pr, groups, in.prior, lambdas[l]);
                out.cv_error[l] += error_on(w.a, w.b, theta_of(in, groups, c), held);
            }
        }
        std::size_t best = 0;
        for (std::size_t l = 1; l < lambdas.size(); ++l) {
            if (out.cv_error[l] < out.cv_error[best] ||
                (out.cv_error[l] == out.cv_error[best] && lambdas[l] > lambdas[best])) {
                best = l;
            }
        }
        out.lambda = lambdas[best];
    }

    const std::vector<double> c =
        solve(prepare(w.a, w.b, groups, in.prior, all), groups, in.prior, out.lambda);
    out.theta = theta_of(in, groups, c);
    out.rms_relative =
        w.lengths == 0
            ? 0.0
            : std::sqrt(error_on(w.a, w.b, out.theta, all) / static_cast<double>(w.lengths));
    return out;
}

} // namespace fcp::model
