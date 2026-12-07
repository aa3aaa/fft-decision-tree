// The fits (docs/fit.md, docs/plan.md section 3, docs/prereg.md section 5): coefficients θ >= 0
// from timed plans, by weighted NNLS with a ridge pull toward a prior, after VIF merges, with the
// ridge strength λ chosen by cross-validation over folds of lengths. B2's fits and B1′-fit's use
// this one procedure; B1′-fit fixes every coefficient it does not keep at 0 (fit_input::free).
// Stage A's prior (bench/prior.hpp) is the same procedure with no prior, λ = 0 and no merges.
//
// Nothing here reads a length's class or value beyond grouping rows by length: the data come in,
// θ goes out. Which plans are timed, and on which lengths, is decided elsewhere (docs/fit.md).
#pragma once

#include "linalg.hpp"

#include <cstdint>
#include <istream>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace fcp::model {

// The number of folds, and the VIF above which a coefficient is merged (docs/plan.md section 3).
inline constexpr unsigned kFolds = 5;
inline constexpr double kVifLimit = 10;

// The λ grid: 0, then 10^(k/2) for k = -12 to 4 (1e-6 to 100), ascending: 18 values.
std::vector<double> lambda_grid();

// A length and its class, as results/prereg/lengths.tsv gives them.
struct classed_length {
    std::uint64_t n = 0;
    std::string cls;
};

// The train lengths of results/prereg/lengths.tsv's text, with their classes, in file order.
// Throws std::invalid_argument unless the text has the header "n, class, split, octave" and every
// other line is a comment, blank, or four fields with a decimal n.
std::vector<classed_length> train_lengths(std::istream &tsv);

// The cross-validation folds: each length to a fold 0 to k - 1. For each class in the order of
// docs/prereg.md section 5's bootstrap (pow2, smooth, coprime, prime_smooth, prime_rough,
// large_pf), its lengths, ascending, are shuffled with SplitMix64(seed) as tools/gen_lengths.py
// shuffles, and dealt to the folds in turn, the turn carried from class to class. So every fold
// has every class and the folds' sizes differ by at most 1. Throws std::invalid_argument for
// another class, a repeated length or k = 0.
std::map<std::uint64_t, unsigned> folds_of(std::span<const classed_length> lengths,
                                           std::uint64_t seed, unsigned k = kFolds);

// The data of one fit: rows of timed plans.
struct fit_input {
    std::vector<std::string> names;    // the coefficients, in order
    std::vector<double> prior;         // the prior θ0 of each, finite and >= 0
    std::vector<bool> free;            // whether it is fitted; one that is not is 0
    std::vector<std::uint64_t> length; // per row, the plan's length
    matrix phi;                        // per row, the plan's features: rows x coefficients, >= 0
    std::vector<double> time;          // per row, the plan's measured time, finite and > 0
};

// Coefficients fitted as one: θ_f = c · ratio_f for each member f, c the fitted value.
struct merged {
    std::vector<std::size_t> members; // ascending
    std::vector<double> ratio;        // one per member
};

// One merge, as the VIF rule made it: the group with the largest VIF and its partner, the group
// with the largest coefficient (in absolute value) when the worst group's column, at unit length,
// is regressed on the others' at unit length: the one that carries most of it. Each is named by
// its first member; cosine is between their two columns.
struct merge_step {
    std::size_t worst = 0;
    std::size_t partner = 0;
    double vif = 0;
    double cosine = 0;
};

struct fit_result {
    std::vector<double> theta;        // one per coefficient
    double lambda = 0;                // the λ cross-validation chose
    std::vector<double> lambdas;      // the grid
    std::vector<double> cv_error;     // per λ: the held-out error summed over folds
    std::vector<merged> groups;       // what was fitted, after the merges
    std::vector<merge_step> merges;   // in order
    std::vector<std::size_t> no_data; // free coefficients no row has: they keep their prior
    double condition_before = 0;      // of the weighted design, unit columns, before merges
    double condition_after = 0;       // and after
    std::vector<double> vif_before;   // per coefficient; NaN for one not fitted or with no data
    std::vector<double> vif_after;    // per group
    double rms_relative = 0;          // sqrt of the weighted mean squared relative error
    std::size_t lengths = 0;          // distinct lengths in the rows
};

// The fit of docs/fit.md:
// - row i of length N has weight 1 / (c_N · t_i^2), c_N the rows of N: the squared relative error,
//   each length weighing the same;
// - free coefficients that no row has keep their prior; the others are fitted;
// - merges: while the largest VIF of the fitted groups' weighted columns is above vif_limit, that
//   group and its partner (merge_step) become one, with the members' priors as ratios (so a
//   member whose prior is 0 stays 0), or equal when every member's prior is 0. An infinite limit
//   merges nothing;
// - for each λ of lambdas, the held-out error of each fold: fit on the other folds' rows by NNLS of
//   the weighted rows plus ridge rows sqrt(λ) · D_f · (θ_f - θ0_f) (D_f the length of feature f's
//   weighted column over the fitting rows), then the weighted squared error of the fold's rows;
// - λ is the one with the least summed error (a tie to the larger λ), and θ the fit on every row.
// folds must give a fold for every row's length when there is more than one λ. Throws
// std::invalid_argument for inputs that do not fit together or break the bounds above.
fit_result fit(const fit_input &in, const std::map<std::uint64_t, unsigned> &folds,
               std::span<const double> lambdas, double vif_limit = kVifLimit);

// The weighted relative error of θ on the rows: sqrt(sum_i w_i (t_i - phi_i θ)^2 / lengths).
double rms_relative(const fit_input &in, std::span<const double> theta);

} // namespace fcp::model
