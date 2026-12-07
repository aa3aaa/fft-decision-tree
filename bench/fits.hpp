// The fits of B2 and B1′-fit (docs/prereg.md section 5, docs/fit.md section 3) from Stage B's
// timings: fcp_fit (bench/fits_main.cpp) reads fcp_stageb's cells.tsv, one seed's training plans
// and the Stage A prior, and writes B2_f's and B1′-fit_f's coefficients as θ files. It times
// nothing: the features come from the plans, the times from the file. Every length is a train
// length.
//
// For seed f (1 to 3):
//   - the rows are seed f's training plans (a plan list in fcp_stageb's format) that cells.tsv has
//     timed; a plan cells.tsv has as missing or not run is left out;
//   - a row's features are those of its plan (stageb::plan_of: forward, out of place, then
//     features_of with the feature constants in force), its length its n, its time its T;
//   - B2_f is model::fit with the prior θ0, every coefficient free, the folds of
//     'FCPFIT0f' (model::folds_of over the train lengths) and model::lambda_grid();
//   - B1′-fit_f is the same fit on the same rows, weights, folds and grid, with only the
//     coefficients B1′-fit keeps free and their prior θ0; every other is 0.
#pragma once

#include "features.hpp"
#include "fit.hpp"
#include "lengths.hpp"
#include "stageb.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <istream>
#include <string>
#include <vector>

namespace fcp::bench::fits {

// The fits' seeds, 'FCPFIT01' to 'FCPFIT03' (docs/prereg.md section 5).
inline constexpr std::array<std::uint64_t, 3> kFitSeeds{
    0x4643504649543031ULL, 0x4643504649543032ULL, 0x4643504649543033ULL};

// A row of cells.tsv as the fits read it.
struct cell_line {
    std::uint64_t n = 0;
    std::string id;
    std::string t_ns;   // the T column as written (NA when missing)
    std::string status; // timed, missing or not_run
    std::string tree;
};

// The rows of a cells.tsv text. Throws std::invalid_argument unless its first line is
// stageb::cell_row::header() and every other line has that many columns, with a decimal n.
std::vector<cell_line> parse_cells(std::istream &in);

struct fit_pair {
    planner::model::theta b2{};
    planner::model::theta b1fit{};
    model::fit_result b2_fit;
    model::fit_result b1fit_fit;
    int seed = 1;
    std::size_t listed = 0;            // seed f's training plans
    std::size_t used = 0;              // timed, the rows of both fits
    std::size_t lengths = 0;           // distinct lengths among the rows
    std::vector<std::string> left_out; // "n id" of each plan missing or not run, in list order
    bool incomplete = false;           // more than stageb::kIncompleteShare of the plans left out
};

// The two fits of seed f. Throws std::invalid_argument for f outside 1 to 3; a list that
// stageb::check_plans refuses, or that has a vDSP line; a cells.tsv row given twice; a plan of the
// list that cells.tsv does not have, or has with another tree; a timed row whose T is not a number
// above 0; and what model::fit throws.
fit_pair fit_seed(const length_table &t, int f, const std::vector<stageb::plan_spec> &plans,
                  const std::vector<cell_line> &cells, const planner::model::theta &prior,
                  const planner::model::feature_params &params = {});

// The report fcp_fit prints: the plans used and left out, then for each fit λ, the merges, the
// condition numbers, the error, and each coefficient with its prior, value and VIF.
std::string report(const fit_pair &r, const planner::model::theta &prior);

} // namespace fcp::bench::fits
