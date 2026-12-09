// The Stage A prior (docs/fit.md section 2): B2's coefficients fitted to Stage A's own plan cases,
// the values every fit's ridge pulls toward (docs/prereg.md section 5). fcp_prior
// (bench/prior_main.cpp) reads a run's cases.tsv and writes them as a θ file.
//
// The rule, fixed before any fit and before Stage A ran: each plan case of the grid that the run
// timed (not missing) is a row; its features are those of its plan (plan_of, then features_of
// with the constants of the bend-point rule, bench/bends.hpp) and its time is its T, ns per call;
// the fit is model::fit with no prior, λ = 0 and no merge, each case weighing the same (relative
// error). Machine loops have no plan and no features, and take no part. Nothing here times
// anything: the times come from the file.
#pragma once

#include "features.hpp"
#include "fit.hpp"
#include "lengths.hpp"
#include "micro.hpp"

#include <array>
#include <cstddef>
#include <istream>
#include <string>
#include <vector>

namespace fcp::bench::prior {

// A row of cases.tsv as the prior reads it.
struct case_line {
    std::string id;
    std::string spec;   // the case's columns, as case_spec::format() writes them
    std::string t_ns;   // the T column as written (NA when missing)
    std::string status; // timed, missing or not_run
};

// The rows of a cases.tsv text. Throws std::invalid_argument unless its first line is
// micro::case_row::header() and every other line has that many columns.
std::vector<case_line> parse_cases(std::istream &in);

// The T of each case of grid, in grid order, from rows: NaN for a case with no row or a row not
// timed (missing or not_run). Throws std::invalid_argument when a row's id is not the grid's or
// repeats, its columns differ from the grid's case of that id, or a timed row's T is not a number
// above 0.
std::vector<double> case_times(const std::vector<micro::case_spec> &grid,
                               const std::vector<case_line> &rows);

struct prior_result {
    planner::model::theta theta{};
    model::fit_result fit;
    std::size_t cases = 0;             // every case of the grid, machine loops included
    std::size_t plan_cases = 0;        // the grid's plan cases
    std::size_t used = 0;              // plan cases timed and not missing
    std::size_t present = 0;           // cases of any kind timed and not missing
    bool incomplete = false;           // more than micro::kIncompleteShare of the cases not present
    std::vector<std::string> left_out; // plan cases not used, by id, in grid order
    std::array<std::size_t, planner::model::kFeatures> cases_with{}; // used cases with φ_f > 0
};

// θ0 by the rule above, from the rows of a run of the grid of t. Throws std::invalid_argument when
// a row's id is not the grid's or repeats, its columns differ from the grid's case of that id (the
// file is of another grid), or a timed row's T is not a number above 0.
prior_result stage_a_prior(const length_table &t, const std::vector<case_line> &rows,
                           const planner::model::feature_params &params = {});

// The report fcp_prior prints: the cases used and left out, the fit's condition number and error,
// and for each coefficient its value, its VIF and how many cases have it.
std::string report(const prior_result &r);

} // namespace fcp::bench::prior
