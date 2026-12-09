// The bend-point rule (docs/fit.md section 2): the two memory levels of B2's features, T1
// (feature_params::l2_bytes) and T2 (dram_bytes), from Stage A's bw.copy cases, as docs/plan.md
// section 3 (Memory) has them "fixed from bend points in the bandwidth sweep". The author chose
// this rule on 9 Dec, and it was committed before any Stage A result was read. fcp_prior applies
// it. Nothing here times anything: the times come from cases.tsv.
//
// The rule:
// - Cases. The bw.copy cases the run timed and did not mark missing. A case's footprint is
//   footprint_of its plan's one op (32 bytes per element: IN and OUT); its time is its T; its
//   group is the timing group Stage A timed it in (docs/stage-a.md: up to 24 cases timed together,
//   in a fresh shuffled order each round; bw.copy's 61 cases are 3 groups of 21, 20 and 20).
// - Breaks. A break sits between two neighbouring footprints F < F' of those cases, both of one
//   timing group (between two groups, a step and the groups' scales below are one model); its
//   value is their geometric mean rounded down, ⌊√(F · F')⌋, so every case stays on its side.
//   Each level's break has a value in its window: within two octaves of b2.md's value, but for T1
//   not below 96 KiB. Below that a copy's time is mostly its call, so a change in the call's cost
//   reads as a rise per element. An L1 edge below 76 KiB keeps b2.md's 64 KiB; one from 76 KiB
//   to 90 KiB can be caught at the window's first break, a grid step high. T1's window is
//   [96 KiB, 256 KiB] and T2's [2 MiB, 32 MiB], so T1's break is an L1 edge and T2's an L2 one,
//   as docs/plan.md's "β_level − β_L1" has them, and T1 < T2.
// - Fits. For each choice of T1's break or none, and T2's break or none, that leaves at least
//   kMinSide cases on each side of each break: the cases' own features under l2_bytes and
//   dram_bytes at the two values (a level with no break is above every case), which for a COPY are
//   op, move, bytes.l2 and bytes.dram, with θ ≥ 0, and one scale h for each timing group but the
//   first, whose h is 1, from 1 / kScaleMost to kScaleMost (1.3). The fit minimises the sum over
//   the cases of (model / time − h)², h the case's group's: so with every h at 1 it is the prior's
//   squared relative error, each case weighing the same, and a group timed at another moment, off
//   by a common factor, is put back on the first group's scale. It is exact: one NNLS
//   (model::nnls) for each face of the box of scales (each scale free, or at either bound), the
//   least of those whose free scales lie in the box. The bounds keep a scale from taking up a step
//   that no window holds (one at 512 KiB, say), which would leave op's θ, and so the cases' rise
//   below, wrong. The choice with the least rms of those errors wins; a tie goes to the smaller
//   T1, then the smaller T2, a break before none. A choice without a break fits no better than one
//   with it, so none wins only where a window has no break with enough cases (a missing group of
//   cases, say), and the other level is still found. A step between two groups is taken up by
//   their scales, never by a level.
// - Clear steps. A break is clear when the cost per element rises across it by kMinStep (10%) or
//   more, both in the fit and in the cases themselves:
//   - the fitted step: at T1, bytes.l2's θ times the bytes moved per element over move's θ; at
//     T2, bytes.dram's θ times them over move's θ plus bytes.l2's. With move's θ at 0, none is
//     clear;
//   - the cases' rise: the kRiseSide (3) cases just below the break and the kRiseSide just above
//     it all lie within kNear (two octaves) of its value, and the median of (time · h − op's θ) /
//     elements over those above is at least 10% more than over those below. A median of 3 is
//     one case's own value, so a step must hold for 2 of the 3. When those cases are of two
//     groups and either group's scale is at a bound, the rise is 0: that group may be further
//     apart than the bound, and the rest would read as a rise.
//   The second keeps a level where the cases show one: a gap in the cases (a missing group, say)
//   does not place a level beside it, and one step between the two windows, which the fit can
//   share between them, makes no level at all.
// - Levels. A clear break's value is its level; a level with no break, or whose break is not
//   clear, keeps docs/planners/b2.md's value (kB2T1, kB2T2), whatever feature_params' defaults
//   are.
// H, S_conf and S_page are not set from Stage A: they keep feature_params' defaults.
#pragma once

#include "features.hpp"
#include "lengths.hpp"
#include "prior.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fcp::bench::bends {

// Cases on each side of each break: at least this many (one octave of the q = 4 grid).
inline constexpr std::size_t kMinSide = 4;
// The cases whose rise judges a break lie within this factor of its value (two octaves).
inline constexpr double kNear = 4.0;
// The cases on each side of a break whose median judges its rise: an odd count, so the median is
// one case's own value.
inline constexpr std::size_t kRiseSide = 3;
// The least rise of the cost per element that makes a break clear.
inline constexpr double kMinStep = 0.10;
// The bounds of a timing group's scale in the fit: from 1 / kScaleMost to kScaleMost.
inline constexpr double kScaleMost = 1.3;
// docs/planners/b2.md's values, which a level keeps when its break is not clear.
inline constexpr std::uint64_t kB2T1 = 64 * 1024;
inline constexpr std::uint64_t kB2T2 = 8 * 1024 * 1024;
// The windows of T1's and T2's breaks, in bytes, both ends included.
inline constexpr std::uint64_t kT1Least = 96 * 1024, kT1Most = 256 * 1024;
inline constexpr std::uint64_t kT2Least = 2 * 1024 * 1024, kT2Most = 32 * 1024 * 1024;

// A fitted break: the footprints on its two sides, its value, the rise of the cost per element
// across it, and whether that rise is clear.
struct fitted_break {
    bool present = false; // the winning choice has a break for this level
    std::uint64_t below = 0;
    std::uint64_t above = 0;
    std::uint64_t value = 0;
    double step = 0;    // the fitted rise of the cost per element
    double rise = 0;    // the cases' own rise; 0 when they are not within kNear
    bool clear = false; // both at least kMinStep
};

struct bend_result {
    planner::model::feature_params params; // the constants the rule gives
    std::size_t cases = 0;                 // bw.copy cases of the grid
    std::size_t used = 0;                  // timed and not missing
    std::size_t fits = 0;                  // choices of breaks fitted
    bool fitted = false;                   // at least one
    double theta_op = 0, theta_move = 0, theta_l2 = 0, theta_dram = 0; // the winning fit's θ
    std::vector<double> group_scale; // the winning fit's scale of each timing group, the first 1
    bool scale_at_bound = false;     // one of them at 1 / kScaleMost or kScaleMost
    double rms_relative = 0;         // and its error
    std::uint64_t bytes_per_element = 0; // bytes.l2 over move for a case above T1: 32
    fitted_break lower, upper;           // the winning choice's breaks: T1's and T2's
    bool t1_from_rule = false;           // T1 is a break's value, not b2.md's
    bool t2_from_rule = false;
};

// The rule above on the rows of a run of the grid of t. Throws std::invalid_argument as
// prior::case_times does.
bend_result bend_points(const length_table &t, const std::vector<prior::case_line> &rows);

// The lines fcp_prior prints: the cases, the winning fit, both breaks and the constants.
std::string report(const bend_result &r);

} // namespace fcp::bench::bends
