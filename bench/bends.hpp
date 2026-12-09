// The bend-point rule (docs/fit.md section 2): the two memory levels of B2's features, T1
// (feature_params::l2_bytes) and T2 (dram_bytes), from Stage A's bw.copy cases, as docs/plan.md
// section 3 (Memory) has them "fixed from bend points in the bandwidth sweep". The author chose
// this rule on 9 Dec, and it was committed before any Stage A result was read. fcp_prior applies
// it. Nothing here times anything: the times come from cases.tsv.
//
// The rule:
// - Cases. The bw.copy cases the run timed and did not mark missing. A case's footprint is
//   footprint_of its plan's one op (32 bytes per element: IN and OUT); its time is its T.
// - Fits. For every two footprints F1 < F2 of those cases that leave at least kMinSide cases at
//   or below F1, above F1 and at or below F2, and above F2: the cases' own features under
//   l2_bytes = F1 and dram_bytes = F2, which for a COPY are op, move, bytes.l2 and bytes.dram,
//   fitted as the prior is (model::fit: NNLS, squared relative error, each case weighing the same,
//   no prior, λ = 0, no merge). The pair with the least rms_relative wins; a tie goes to the
//   smaller F1, then the smaller F2.
// - Steps. A break is clear when the fitted cost per element rises across it by kMinStep (10%) or
//   more: at F1, bytes.l2's θ times the bytes moved per element over move's θ; at F2, bytes.dram's
//   θ times them over move's θ plus bytes.l2's. With move's θ at 0, no break is clear.
// - Values. A break's value is the geometric mean of the footprints on its two sides, rounded
//   down: ⌊√(F · F')⌋, F' the next footprint among the cases.
// - Levels. Both breaks clear: T1 is the lower's value and T2 the upper's. One clear: its value is
//   T1 when below √(64 KiB · 8 MiB) = 2^19.5 bytes, and T2 otherwise; the other level keeps
//   docs/planners/b2.md's value. None clear, or no pair to fit: both keep b2.md's values (64 KiB
//   and 8 MiB). So T1 < T2 always.
// H, S_conf and S_page are not set from Stage A: they keep b2.md's values.
#pragma once

#include "features.hpp"
#include "lengths.hpp"
#include "prior.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fcp::bench::bends {

// Cases at or below the lower break, between the breaks and above the upper one: at least this
// many on each side (one octave of the q = 4 grid).
inline constexpr std::size_t kMinSide = 4;
// The least rise of the cost per element that makes a break clear.
inline constexpr double kMinStep = 0.10;

// A fitted break: the footprints on its two sides, its value, the rise of the cost per element
// across it, and whether that rise is clear.
struct fitted_break {
    std::uint64_t below = 0;
    std::uint64_t above = 0;
    std::uint64_t value = 0;
    double step = 0;
    bool clear = false;
};

struct bend_result {
    planner::model::feature_params params; // the constants the rule gives
    std::size_t cases = 0;                 // bw.copy cases of the grid
    std::size_t used = 0;                  // timed and not missing
    std::size_t pairs = 0;                 // pairs of footprints fitted
    bool fitted = false;                   // at least one pair
    double theta_op = 0, theta_move = 0, theta_l2 = 0, theta_dram = 0; // the winning fit's θ
    double rms_relative = 0;                                           // and its error
    std::uint64_t bytes_per_element = 0; // bytes.l2 over move for a case above T1: 32
    fitted_break lower, upper;           // the winning pair's breaks
    bool t1_from_rule = false;           // T1 is a break's value, not b2.md's
    bool t2_from_rule = false;
};

// The rule above on the rows of a run of the grid of t. Throws std::invalid_argument as
// prior::case_times does.
bend_result bend_points(const length_table &t, const std::vector<prior::case_line> &rows);

// The lines fcp_prior prints: the cases, the winning fit, both breaks and the constants.
std::string report(const bend_result &r);

} // namespace fcp::bench::bends
