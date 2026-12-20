// The model freeze (docs/prereg.md §2; docs/freeze.md): what step 1's commit holds, the files that
// steps 2 and 3 make from it, and the check of a commit before the tag model-v1 goes on it.
// Untimed: it plans, lowers and reads.
//
// Step 1's commit is also the lock on the test lengths: no fitted planner runs on one before it
// (§2, Untimed work on test lengths). read_step1 is the only way here to a list of record, and it
// refuses until results/prereg/eval-args.tsv, with the six fits it names, is on the remote's main.
#pragma once

#include "accuracy_file.hpp"
#include "eval_start.hpp"
#include "launch_git.hpp"
#include "lengths.hpp"
#include "slot.hpp"
#include "slot_list.hpp"

#include <array>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace fcp::bench::freeze {

// Where the files go. What model-v1 freezes is under results/prereg/, which CI compares with the
// tag; what comes later is under results/eval/ (§2).
inline constexpr const char *kFitsDir = "results/prereg/fits";
inline constexpr const char *kAccuracyFile = "results/prereg/accuracy-model-v1.tsv";
inline constexpr const char *kBuildsFile = "results/prereg/builds.tsv";
inline constexpr const char *kSList = "results/prereg/s-slots.tsv";
inline constexpr const char *kEList = "results/eval/e-slots.tsv";
inline constexpr const char *kTList = "results/eval/t-slots.tsv";
inline constexpr const char *kAuditA = "results/prereg/audit-testA.tsv";
inline constexpr const char *kAuditB = "results/prereg/audit-testB.tsv";
inline constexpr const char *kNullTimes = "results/prereg/null-control/gate-times.tsv";

struct step1 {
    std::string commit;
    std::vector<launch::eval::slot_arg> args;
    std::array<planner::model::theta, 3> b2{}, b1fit{};
    slot::vdsp_rule vdsp = slot::vdsp_rule::none;
    std::string accuracy; // the accuracy file's path
    // Each fit as "b2_1 theta <path> sha256 <hash>", for a list's comments.
    std::vector<std::string> fits;
};
// Step 1 from the commit the checkout is at. false, with why, unless
// - the checkout has no changed file, and its commit is on the remote's main;
// - that commit has results/prereg/eval-args.tsv, whole and well formed, in which every slot names
//   the same six fits and the same accuracy file, and E0 and T0 the same vDSP rule;
// - its files are where CI guards them: E's and T's lists under results/eval/, all others under
//   results/prereg/;
// - the six fits are in the commit and parse.
bool read_step1(launch::git_store &g, step1 &out, std::string &why);

// Slot s's list request from step 1: every length of its set and every planner.
slot::list_request request_of(const step1 &f, const length_table &t, slot::slot_id s);

// A slot of record's list from step 1, the accuracy file in its commit, and for an E or T slot the
// choices of E0 or T0: what fcp_slot's own check accepts. Throws std::invalid_argument when the
// commit has no accuracy file that reads, or for choices that do not belong;
// std::logic_error when the planners no longer give the accuracy file's plans, or fcp_slot's check
// refuses the list.
slot::made_list list_of_record(const launch::git_store &g, const step1 &f, const length_table &t,
                               slot::slot_id s, const std::vector<slot::list_row> &choices);

// results/prereg/eval-args.tsv with the paths above, the same limits for every slot. Throws
// std::invalid_argument when parse_args_file refuses it.
struct limits {
    std::string vdsp, time_limit_s, watchdog_s, max_load15; // max_load15 "" for none
};
std::string args_text(const limits &l);

// results/prereg/builds.tsv from the two outputs of tools/check_builds.sh, the presets release
// (build 1) and release-b2 (build 2). Throws std::invalid_argument unless each has fcp_slot's two
// copies, alike, and the two builds differ in nothing but their SHA-256.
std::string builds_text(const std::string &release, const std::string &release_b2);

// What model-v1 must hold (§2, step 3), one line each, from the commit the checkout is at.
struct item {
    bool ok = false;
    std::string what;
};
// The accuracy file comes last: every planner plans every test length again, as the launcher's
// preflight will, which takes most of an hour. say, optional, gets each item as it is known.
std::vector<item> check_freeze(launch::git_store &g, const length_table &t,
                               const std::function<void(const item &)> &say = {});

} // namespace fcp::bench::freeze
