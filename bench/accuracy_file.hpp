// results/prereg/accuracy-model-v1.tsv as the preflight of an eval attempt reads it, and the check
// it makes with it (docs/prereg.md §3, Attempts; docs/accuracy.md §5). Step 2 of the model freeze
// writes the file: fcp_accuracy's verdict on every model-v1 planner's plan and every audit plan at
// every test length. It alone decides which lengths are dropped for which planner (§4).
#pragma once

#include "lengths.hpp"
#include "slot.hpp"
#include "slot_list.hpp"

#include <cstdint>
#include <functional>
#include <istream>
#include <string>
#include <vector>

namespace fcp::bench::slot {

// The file's first line: §4 checks the forward direction, and every session times out of place.
inline constexpr const char *kAccuracyHead =
    "# fcp_accuracy (docs/prereg.md section 4): forward, out of place";

struct accuracy_line {
    std::uint64_t n = 0;
    std::string role;    // one of planner_roles(), or audit_00 to audit_63
    std::string sha256;  // of the plan's bytes; "-" when there is no plan
    std::string verdict; // pass, fail, "no plan: ..." or "rejected: ..."
};

// The ten model-v1 planners that have plan bytes, in a list's role order: b0, b1, b1prime,
// b1fit_1..3, b2_1..3, b2minus. vDSP has none; B3m's and B4's plans are checked in E0 and T0.
const std::vector<std::string> &planner_roles();

// Reads the file. Throws std::invalid_argument, naming the line, unless:
// - its first line is kAccuracyHead and its header is fcp_accuracy's;
// - the lines are in ascending n, each (n, role) once, with no other role than the above;
// - the SHA-256 is "-" exactly when the verdict is "no plan: ...";
// - a pass has its error at most its bound, as printed, and a fail does not have it below;
// - equal plans at one n have the same verdict.
std::vector<accuracy_line> read_accuracy(std::istream &in);

// The lengths slot s times in eval mode: every test-A length for S and E slots, test-B for T.
std::vector<std::uint64_t> eval_lengths(const length_table &t, slot_id s);

// "" when the plans are the model freeze's, else the first that is not:
// - the file has every one of `lengths` with all ten planners and all 64 audit places;
// - each planner, run again at each length, gives the plan the file lists, or no plan where it
//   lists none;
// - every line of `rows` but b3m's, b4's and vDSP's is one that passed, with the same SHA-256.
// `planners` are planners_of's for an E slot, all ten: §3 asks it of S slots too. drops gets the
// file's lines at those lengths that did not pass. It plans and lowers; it times nothing. alive,
// optional, is called as each length's planning ends: it takes minutes, and the launcher's watchdog
// runs from the tool's start.
std::string accuracy_refusal(const std::vector<std::uint64_t> &lengths,
                             const std::vector<accuracy_line> &file,
                             const std::vector<list_row> &rows,
                             const std::vector<named_planner> &planners, drop_set &drops,
                             const std::function<void()> &alive = {});

} // namespace fcp::bench::slot
