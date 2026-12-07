#include "linalg.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace fcp::model {

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();

// Column j of a, each scaled by 1/norm (norm 0 leaves the column 0).
matrix unit_columns(const matrix &a, std::vector<double> &norms)
{
    matrix u(a.rows(), a.cols());
    norms.assign(a.cols(), 0.0);
    for (std::size_t j = 0; j < a.cols(); ++j) {
        norms[j] = norm(a.col(j));
        for (std::size_t i = 0; i < a.rows(); ++i) {
            u(i, j) = norms[j] > 0 ? a(i, j) / norms[j] : 0.0;
        }
    }
    return u;
}

// The columns of a listed in cols, in that order.
matrix columns(const matrix &a, std::span<const std::size_t> cols)
{
    matrix s(a.rows(), cols.size());
    for (std::size_t i = 0; i < a.rows(); ++i) {
        for (std::size_t k = 0; k < cols.size(); ++k) {
            s(i, k) = a(i, cols[k]);
        }
    }
    return s;
}

// Solves R z = c for the upper triangle of r's first p rows and columns; a pivot below 1e-13 of
// the largest gives 0.
std::vector<double> back_substitute(const matrix &r, std::span<const double> c)
{
    const std::size_t p = r.cols();
    double big = 0;
    for (std::size_t k = 0; k < p && k < r.rows(); ++k) {
        big = std::max(big, std::abs(r(k, k)));
    }
    std::vector<double> z(p, 0.0);
    for (std::size_t k = p; k-- > 0;) {
        if (k >= r.rows() || std::abs(r(k, k)) <= 1e-13 * big || big == 0) {
            continue;
        }
        double s = c[k];
        for (std::size_t j = k + 1; j < p; ++j) {
            s -= r(k, j) * z[j];
        }
        z[k] = s / r(k, k);
    }
    return z;
}

} // namespace

std::vector<double> matrix::col(std::size_t j) const
{
    std::vector<double> v(rows_);
    for (std::size_t i = 0; i < rows_; ++i) {
        v[i] = (*this)(i, j);
    }
    return v;
}

double dot(std::span<const double> a, std::span<const double> b)
{
    double s = 0;
    for (std::size_t i = 0; i < a.size(); ++i) {
        s += a[i] * b[i];
    }
    return s;
}

double norm(std::span<const double> a)
{
    // Scaled, so that no square overflows or underflows.
    double big = 0;
    for (double v : a) {
        big = std::max(big, std::abs(v));
    }
    if (big == 0) {
        return 0;
    }
    double s = 0;
    for (double v : a) {
        s += (v / big) * (v / big);
    }
    return big * std::sqrt(s);
}

std::vector<double> times(const matrix &a, std::span<const double> x)
{
    std::vector<double> y(a.rows(), 0.0);
    for (std::size_t i = 0; i < a.rows(); ++i) {
        for (std::size_t j = 0; j < a.cols(); ++j) {
            y[i] += a(i, j) * x[j];
        }
    }
    return y;
}

reduced reduce(const matrix &a, std::span<const double> b)
{
    if (b.size() != a.rows()) {
        throw std::invalid_argument("reduce: b has the wrong length");
    }
    const std::size_t m = a.rows();
    const std::size_t n = a.cols();
    matrix w = a;
    std::vector<double> y(b.begin(), b.end());
    std::vector<double> v(m);
    for (std::size_t k = 0; k < std::min(m, n); ++k) {
        double len = 0;
        {
            std::vector<double> x(m - k);
            for (std::size_t i = k; i < m; ++i) {
                x[i - k] = w(i, k);
            }
            len = norm(x);
        }
        if (len == 0) {
            continue;
        }
        const double alpha = w(k, k) > 0 ? -len : len;
        for (std::size_t i = k; i < m; ++i) {
            v[i] = w(i, k);
        }
        v[k] -= alpha;
        double vv = 0;
        for (std::size_t i = k; i < m; ++i) {
            vv += v[i] * v[i];
        }
        if (vv == 0) {
            continue;
        }
        for (std::size_t j = k; j < n; ++j) {
            double s = 0;
            for (std::size_t i = k; i < m; ++i) {
                s += v[i] * w(i, j);
            }
            const double f = 2 * s / vv;
            for (std::size_t i = k; i < m; ++i) {
                w(i, j) -= f * v[i];
            }
        }
        double s = 0;
        for (std::size_t i = k; i < m; ++i) {
            s += v[i] * y[i];
        }
        const double f = 2 * s / vv;
        for (std::size_t i = k; i < m; ++i) {
            y[i] -= f * v[i];
        }
        // The column below the diagonal is now 0 up to rounding; make it exactly so.
        w(k, k) = alpha;
        for (std::size_t i = k + 1; i < m; ++i) {
            w(i, k) = 0;
        }
    }
    reduced out;
    out.r = matrix(n, n);
    out.c.assign(n, 0.0);
    for (std::size_t i = 0; i < std::min(m, n); ++i) {
        for (std::size_t j = i; j < n; ++j) {
            out.r(i, j) = w(i, j);
        }
        out.c[i] = y[i];
    }
    for (std::size_t i = n; i < m; ++i) {
        out.rest += y[i] * y[i];
    }
    return out;
}

std::vector<double> least_squares(const matrix &a, std::span<const double> b,
                                  std::span<const std::size_t> cols)
{
    const reduced q = reduce(columns(a, cols), b);
    const std::vector<double> z = back_substitute(q.r, q.c);
    std::vector<double> x(a.cols(), 0.0);
    for (std::size_t k = 0; k < cols.size(); ++k) {
        x[cols[k]] = z[k];
    }
    return x;
}

nnls_result nnls(const matrix &a, std::span<const double> b)
{
    const std::size_t n = a.cols();
    std::vector<double> scale;
    const matrix u = unit_columns(a, scale);
    // The same objective on n rows: Lawson and Hanson's loop then costs nothing in A's rows.
    const reduced q = reduce(u, b);
    const matrix &r = q.r;
    const std::vector<double> &c = q.c;

    nnls_result out;
    std::vector<double> x(n, 0.0);
    std::vector<bool> passive(n, false);
    std::vector<bool> rejected(n, false);
    const double tol = 1e-10 * std::max(norm(c), std::numeric_limits<double>::min());

    auto gradient = [&] {
        std::vector<double> res = times(r, x);
        for (std::size_t i = 0; i < n; ++i) {
            res[i] = c[i] - res[i];
        }
        std::vector<double> w(n, 0.0);
        for (std::size_t j = 0; j < n; ++j) {
            for (std::size_t i = 0; i < n; ++i) {
                w[j] += r(i, j) * res[i];
            }
        }
        return w;
    };
    auto passive_list = [&] {
        std::vector<std::size_t> p;
        for (std::size_t j = 0; j < n; ++j) {
            if (passive[j]) {
                p.push_back(j);
            }
        }
        return p;
    };

    const std::size_t cap = 3 * n + 30;
    std::vector<double> w = gradient();
    for (;;) {
        // The free coefficient whose gradient points most into x > 0.
        std::size_t t = n;
        for (std::size_t j = 0; j < n; ++j) {
            if (!passive[j] && !rejected[j] && scale[j] > 0 && w[j] > tol &&
                (t == n || w[j] > w[t])) {
                t = j;
            }
        }
        if (t == n) {
            break;
        }
        if (++out.iterations > cap) {
            out.converged = false;
            break;
        }
        passive[t] = true;
        bool moved = false;
        for (std::size_t inner = 0; inner <= n; ++inner) {
            const std::vector<std::size_t> p = passive_list();
            const std::vector<double> z = least_squares(r, c, p);
            if (!moved && z[t] <= 0) {
                // Rounding: t cannot enter after all. Lawson and Hanson's rule: set it aside
                // until x moves, and try the next.
                passive[t] = false;
                rejected[t] = true;
                break;
            }
            bool feasible = true;
            for (std::size_t j : p) {
                feasible = feasible && z[j] > 0;
            }
            if (feasible) {
                x = z;
                moved = true;
                break;
            }
            // Step from x toward z as far as x stays >= 0, and drop what reaches 0.
            double alpha = 1;
            std::size_t stop = n;
            for (std::size_t j : p) {
                if (z[j] <= 0) {
                    const double s = x[j] / (x[j] - z[j]);
                    if (stop == n || s < alpha) {
                        alpha = s;
                        stop = j;
                    }
                }
            }
            for (std::size_t j : p) {
                x[j] += alpha * (z[j] - x[j]);
            }
            x[stop] = 0;
            for (std::size_t j : p) {
                if (x[j] <= 0) {
                    x[j] = 0;
                    passive[j] = false;
                }
            }
            moved = true;
        }
        if (moved) {
            std::fill(rejected.begin(), rejected.end(), false);
        }
        w = gradient();
    }
    out.x.assign(n, 0.0);
    for (std::size_t j = 0; j < n; ++j) {
        out.x[j] = scale[j] > 0 ? x[j] / scale[j] : 0.0;
    }
    return out;
}

std::vector<double> singular_values(const matrix &a)
{
    const std::size_t n = a.cols();
    const reduced q = reduce(a, std::vector<double>(a.rows(), 0.0));
    // Columns of R, rotated in pairs until every pair is orthogonal (Hestenes).
    std::vector<std::vector<double>> cols(n);
    for (std::size_t j = 0; j < n; ++j) {
        cols[j] = q.r.col(j);
    }
    const double eps = std::numeric_limits<double>::epsilon();
    for (int sweep = 0; sweep < 80; ++sweep) {
        bool rotated = false;
        for (std::size_t i = 0; i + 1 < n; ++i) {
            for (std::size_t j = i + 1; j < n; ++j) {
                const double alpha = dot(cols[i], cols[i]);
                const double beta = dot(cols[j], cols[j]);
                const double gamma = dot(cols[i], cols[j]);
                if (gamma == 0 || std::abs(gamma) <= eps * std::sqrt(alpha * beta)) {
                    continue;
                }
                rotated = true;
                const double zeta = (beta - alpha) / (2 * gamma);
                const double t =
                    (zeta >= 0 ? 1.0 : -1.0) / (std::abs(zeta) + std::hypot(1.0, zeta));
                const double cs = 1 / std::hypot(1.0, t);
                const double sn = cs * t;
                for (std::size_t k = 0; k < n; ++k) {
                    const double xi = cols[i][k];
                    const double xj = cols[j][k];
                    cols[i][k] = cs * xi - sn * xj;
                    cols[j][k] = sn * xi + cs * xj;
                }
            }
        }
        if (!rotated) {
            break;
        }
    }
    std::vector<double> s(n);
    for (std::size_t j = 0; j < n; ++j) {
        s[j] = norm(cols[j]);
    }
    std::sort(s.begin(), s.end(), std::greater<>());
    return s;
}

double condition_number(const matrix &a)
{
    if (a.cols() == 0) {
        throw std::invalid_argument("condition_number: no column");
    }
    std::vector<double> scale;
    const matrix u = unit_columns(a, scale);
    for (double s : scale) {
        if (s == 0) {
            return kInf;
        }
    }
    const std::vector<double> s = singular_values(u);
    return s.back() > 0 ? s.front() / s.back() : kInf;
}

std::vector<double> vifs(const matrix &a)
{
    const std::size_t n = a.cols();
    std::vector<double> scale;
    const matrix u = unit_columns(a, scale);
    const reduced q = reduce(u, std::vector<double>(u.rows(), 0.0));
    std::vector<double> out(n, kInf);
    for (std::size_t j = 0; j < n; ++j) {
        if (scale[j] == 0) {
            continue;
        }
        if (n == 1) {
            out[j] = 1;
            continue;
        }
        std::vector<std::size_t> others;
        for (std::size_t k = 0; k < n; ++k) {
            if (k != j) {
                others.push_back(k);
            }
        }
        // The squared distance of column j to the others' span: R keeps every column's geometry.
        const double rest = reduce(columns(q.r, others), q.r.col(j)).rest;
        const double len = dot(q.r.col(j), q.r.col(j));
        out[j] = rest > 0 ? len / rest : kInf;
    }
    return out;
}

} // namespace fcp::model
