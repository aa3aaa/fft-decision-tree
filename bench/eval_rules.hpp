// Eval mode's rules for starting a slot (docs/eval.md; docs/prereg.md §2, Eval mode and the
// launcher, and §3, Slots and Attempts), as functions of what GitHub and the Mac say. They read,
// run and time nothing; bench/eval_world.hpp reads what they judge.
#pragma once

#include "launch.hpp"
#include "slot.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace fcp::bench::launch::eval {

// The slots in the order in which they are run, whatever the gate's result (§3, Slots).
inline constexpr std::array<slot::slot_id, 11> kOrder = {
    slot::slot_id::s1, slot::slot_id::s2, slot::slot_id::s3, slot::slot_id::e0,
    slot::slot_id::e1, slot::slot_id::e2, slot::slot_id::e3, slot::slot_id::t0,
    slot::slot_id::t1, slot::slot_id::t2, slot::slot_id::t3};

// §3, Ledger: an attempt is pushed within 24 hours of its end.
inline constexpr long long kPushWithinS = 24LL * 3600;

// ---- builds.tsv ---------------------------------------------------------------------------------

// results/prereg/builds.tsv: the headline binaries (§2, the model freeze, step 3).
struct build_row {
    int build = 0; // 1 or 2
    std::string sha256, clang, sdk;
};
std::string builds_header();
// Throws std::invalid_argument unless it lists exactly builds 1 and 2, once each, with different
// SHA-256.
std::vector<build_row> parse_builds(const std::string &text);
// "" when sha256 is the binary listed for slot s's build, else why not.
std::string build_refusal(const std::vector<build_row> &builds, slot::slot_id s,
                          const std::string &sha256);

// ---- Tags ---------------------------------------------------------------------------------------

// The commits of the tags that eval mode goes by, as GitHub has them; "" for a tag not there.
struct tags {
    std::string model_v1, eval_v1, analysis_frozen, freeze_end;
};
// The output of `git ls-remote --tags`: an annotated tag's commit is its "^{}" line. Throws
// std::invalid_argument for a line that is not one.
tags parse_tags(const std::string &ls_remote);

// ---- The slots ----------------------------------------------------------------------------------

// An attempt on record under results/raw/.
struct attempt {
    judged result;
    long long ended = 0;     // its end (unix time): end.tsv's, or launch.tsv's without one
    long long pushed = 0;    // when GitHub received its last files, a settlement (settle.hpp) left
                             // out; 0 when that is not known
    std::string commit = ""; // the last commit that changed its files, a settlement's among them
};
bool late(const attempt &a);

struct world {
    tags on_github;
    std::vector<attempt> attempts;                      // of every slot
    std::vector<std::uint64_t> test_a, test_b;          // E0's and T0's parts: their lengths
    long long boot = 0;                                 // when the Mac started
    std::function<std::string(long long t)> local_date; // "YYYY-MM-DD" on the Mac
};

enum class progress : std::uint8_t {
    untouched, // no attempt
    open,      // it may have another attempt
    blocked,   // an attempt must be settled first: unresolved, or its push time unknown
    session,   // it has its session
    ended,     // it ended with no session
};
struct state {
    progress what = progress::untouched;
    std::string why; // for blocked and ended
};
state state_of(slot::slot_id s, const world &w);

// Whether E0 or T0 ended early: a part stopped other than under (d), or was pushed late. Then every
// outcome that uses best_N, B3m, B4 or planning time is "not computed" (§3, Slots). E0 can also end
// with no valid part and not early: each length had its 3 attempts.
bool ended_early(slot::slot_id part_slot, const world &w);

// "" when slot s may start an attempt, else why not: a tag that is missing, an earlier slot that
// is not finished, the restart before S3, E3 or T3, or the slot's own state.
std::string start_refusal(slot::slot_id s, const world &w);

// "" when a person or a program may read slot s's times, else why not (§3, Blind): S1 to S3, E1 to
// E3 and T1 to T3 each as a whole once the third slot has finished, E0 and T0 each once it has.
std::string blind_refusal(slot::slot_id s, const world &w);

} // namespace fcp::bench::launch::eval
