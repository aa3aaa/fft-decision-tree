// Eval mode's view of GitHub (docs/eval.md §4): the tags, builds.tsv as model-v1 has it, every
// attempt on the raw/<slot> branches and when GitHub received it, as the world that
// bench/eval_rules.hpp judges. It only reads: it starts no slot and pushes nothing.
#pragma once

#include "eval_rules.hpp"
#include "launch_git.hpp"
#include "lengths.hpp"

#include <functional>
#include <string>
#include <vector>

namespace fcp::bench::launch::eval {

// ---- When GitHub received a push ----------------------------------------------------------------

// One line of GitHub's activity list for a branch (GET /repos/<repo>/activity), as kActivityJq
// prints it: what it was ("push", "branch_creation", ...), the branch's commit after it, and when.
struct push_event {
    std::string type, ref, after;
    long long time = 0;
};
inline constexpr const char *kActivityJq = ".[]|[.activity_type,.ref,.after,.timestamp]|@tsv";
// Throws std::invalid_argument for a line that is not one.
std::vector<push_event> parse_activity(const std::string &text);

// "" when ref's history only grew, from one creation by pushes; else the event that says not.
std::string rewritten(const std::string &ref, const std::vector<push_event> &events);

// When GitHub received commit: the earliest event that left the branch at it or at a descendant
// of it. 0 when there is none.
long long
push_time(const std::string &commit, const std::vector<push_event> &events,
          const std::function<bool(const std::string &old, const std::string &of)> &is_ancestor);

// "owner/name" of a GitHub remote's URL (https or ssh); "" for any other.
std::string github_repo(const std::string &url);

// ---- The records --------------------------------------------------------------------------------

// When an attempt ended: its end record's time. Without one, when its files were last written, if
// its launcher was lost with it (rule-d.tsv), else launch.tsv's end. 0 when none of them says.
long long ended_at(const record_dir &r);

// The attempts as the rules need them. pushed gives each record's push time (0: not known).
// Throws std::invalid_argument for records that cannot all be eval mode's: a start record of
// another mode, slot or attempt, a branch that is not the slot's, a part whose length is not one of
// its slot's, or attempt numbers that are not 1, 2, ... over all slots, each once.
std::vector<attempt> attempts_of(const std::vector<record_dir> &records, const world &w,
                                 const std::function<long long(const record_dir &)> &pushed);

// ---- All of it ----------------------------------------------------------------------------------

struct sources {
    git_store git; // repo and remote set; read_world sets the rest
    // GitHub's activity list for a ref of repo ("owner/name"), as kActivityJq prints it.
    std::function<bool(const std::string &repo, const std::string &ref, std::string &out,
                       std::string &why)>
        activity;
    std::function<std::string(const std::string &url)> repo_of = github_repo;
    std::function<long long()> boot;                      // when the Mac started
    const length_table *table = &length_table::builtin(); // E0's and T0's lengths; tests give one
};
// The activity list through GitHub's own command line, gh.
bool gh_activity(const std::string &repo, const std::string &ref, std::string &out,
                 std::string &why);

struct view {
    world w;
    std::vector<build_row> builds; // empty while there is no model-v1
};
// false, with why, when anything cannot be read or does not fit: nothing is guessed.
bool read_world(const sources &from, view &out, std::string &why);

// --eval --status: the tags, the builds, and each slot's state, its attempts and whether it may
// start. Outcomes and counts only, never a time from an attempt (§3, Blind).
std::vector<std::string> status_lines(const view &v);

} // namespace fcp::bench::launch::eval
