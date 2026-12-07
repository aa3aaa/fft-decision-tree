// The linear algebra of the fits (docs/fit.md): Householder QR, Lawson and Hanson's non-negative
// least squares, singular values and variance inflation factors. Dense and plain: a fit has at
// most 41 coefficients and some ten thousand rows, so every problem is first reduced to a square
// one (reduce), and everything after that is cubic in the coefficients only.
#pragma once

#include <cstddef>
#include <span>
#include <vector>

namespace fcp::model {

// A dense matrix of doubles, row-major.
class matrix {
  public:
    matrix() = default;
    matrix(std::size_t rows, std::size_t cols) : rows_(rows), cols_(cols), a_(rows * cols, 0.0) {}

    std::size_t rows() const
    {
        return rows_;
    }
    std::size_t cols() const
    {
        return cols_;
    }
    double &operator()(std::size_t i, std::size_t j)
    {
        return a_[i * cols_ + j];
    }
    double operator()(std::size_t i, std::size_t j) const
    {
        return a_[i * cols_ + j];
    }
    // Column j as a vector.
    std::vector<double> col(std::size_t j) const;

  private:
    std::size_t rows_ = 0;
    std::size_t cols_ = 0;
    std::vector<double> a_;
};

double dot(std::span<const double> a, std::span<const double> b);
double norm(std::span<const double> a);

// A x.
std::vector<double> times(const matrix &a, std::span<const double> x);

// The problem min ||A x - b|| reduced to n = A.cols() rows by Householder QR: R (n x n, upper
// triangular, zero rows where A has fewer than n rows) and c, with
// ||A x - b||^2 = ||R x - c||^2 + rest for every x. b.size() must be A.rows().
struct reduced {
    matrix r;
    std::vector<double> c;
    double rest = 0;
};
reduced reduce(const matrix &a, std::span<const double> b);

// min ||A x - b|| over x >= 0, by Lawson and Hanson's NNLS (Solving Least Squares Problems, 1974,
// chapter 23). Columns are scaled to unit length inside, so the result does not depend on their
// units; a zero column gets 0. The loop stops after 3n + 30 passes at most (converged false then,
// which no test has seen).
struct nnls_result {
    std::vector<double> x;
    std::size_t iterations = 0;
    bool converged = true;
};
nnls_result nnls(const matrix &a, std::span<const double> b);

// The unconstrained least-squares solution over the columns listed in cols (the others 0), by QR;
// a column whose QR pivot is below 1e-13 of the largest gets 0. For the tests and the VIFs.
std::vector<double> least_squares(const matrix &a, std::span<const double> b,
                                  std::span<const std::size_t> cols);

// The singular values of A, descending, by one-sided Jacobi rotations on R from reduce().
std::vector<double> singular_values(const matrix &a);

// The condition number of A with every column scaled to unit length: the largest singular value
// over the smallest. Infinity when A has a zero column or is rank deficient. A must have at least
// one column.
double condition_number(const matrix &a);

// The variance inflation factor of each column, 1 / (1 - R_j^2) with R_j^2 the uncentred
// coefficient of determination of column j on the others (the model has no intercept): its squared
// length over its squared distance to the span of the other columns. Infinity for a column in that
// span; a zero column gets infinity too. With one column, 1.
std::vector<double> vifs(const matrix &a);

} // namespace fcp::model
