// What eval mode runs a slot with (docs/eval.md §5; docs/prereg.md §2): every option of fcp_slot
// from results/prereg/eval-args.tsv as model-v1 has it, and every file the binary reads from a
// tagged commit, written to a new directory. Nothing comes from the working tree or is typed.
#pragma once

#include "eval_world.hpp"

#include <string>
#include <vector>

namespace fcp::bench::launch::eval {

inline constexpr const char *kArgsFile = "results/prereg/eval-args.tsv";

// One row of it: an option of fcp_slot for one slot. A file's value is its path in the repository.
struct slot_arg {
    slot::slot_id slot = slot::slot_id::s1;
    std::string option;
    bool file = false;
    std::string value;
};
std::string args_header();
// Throws std::invalid_argument unless every slot has exactly its options, each once and well
// formed: --watchdog-s, the six fits and --accuracy for all; --list for S, E1 to E3 and T1 to T3;
// and for E0 and T0 --vdsp and --time-limit-s. --max-load15 is optional.
std::vector<slot_arg> parse_args_file(const std::string &text);

// The commit that slot s's plan list is read from (§2): model-v1's for S1 to S3; eval-v1's for E1
// to E3; and for T1 to T3 the first commit on the remote's main that holds path, T0's plan list.
// Every other file is model-v1's. g is checked, and its main fetched. "" with why when there is
// none.
std::string source_commit(const git_store &g, const world &w, slot::slot_id s,
                          const std::string &path, std::string &why);

// Every slot's options, from model-v1's eval-args.tsv. false, with why, when it cannot be read.
bool read_args(const git_store &g, const world &w, std::vector<slot_arg> &out, std::string &why);

// The text of a's file, and the commit it is read from. false, with why, when it is not there.
bool input_of(const git_store &g, const world &w, const slot_arg &a, std::string &commit,
              std::string &text, std::string &why);

// "" when the plan list of slot s, one of E1 to E3 and T1 to T3, has the lines that others decided,
// else why not: B3m's and B4's, those that the valid parts of E0 (T0) chose, each and no other, and
// none when E0 (T0) ended early (§3, Slots); and vDSP's, the entry point of model-v1's rule (§2),
// which args has as E0's (T0's) --vdsp. "" for S1 to S3, whose lists have no such line.
std::string choices_refusal(const git_store &g, const world &w, const std::vector<slot_arg> &args,
                            slot::slot_id s, const std::vector<slot::list_row> &list);

// --check-list, before slot s's list is committed: "" when the text of a list file is one that s,
// one of E1 to E3 and T1 to T3, may start on, else why not. E0 (T0) must have finished, the list
// must parse and pass choices_refusal, and GitHub may not hold another one already: eval-v1 does
// not move, and of T0's lists the first on main counts, so a wrong one can never be put right.
std::string list_refusal(const git_store &g, const world &w, slot::slot_id s,
                         const std::string &text);

// Writes slot s's files into dir, which must not exist, and gives fcp_slot's options, the
// watchdog's time and launch.tsv's lines.
bool write_inputs(const git_store &g, const world &w, slot::slot_id s,
                  const std::vector<slot_arg> &args, const std::string &dir, eval_plan &out,
                  std::string &why);

// The tree the launcher may run from (§2): "model-v1" when commit is its commit, "post-freeze" when
// commit is on GitHub's branch of that name, after model-v1, with results/prereg as model-v1 has it
// (a fix of the launcher, which no headline binary reads). "" with why otherwise.
std::string launcher_tree(const git_store &g, const world &w, const std::string &commit,
                          std::string &why);

// hooks::plan_eval. The checkout must be at a commit that launcher_tree takes; the slot must be
// free to start (start_refusal), fcp_slot's SHA-256 the one builds.tsv lists for its build, and the
// plan list's choices those of E0 or T0 (choices_refusal). An attempt with the next number in
// o.records means that one was never pushed, so it refuses. launch.tsv names the tree
// (launcher_tree).
bool plan_slot(const sources &from, const options &o, const std::string &commit,
               const std::string &fcp_slot_sha256, eval_plan &out, std::string &why);

} // namespace fcp::bench::launch::eval
