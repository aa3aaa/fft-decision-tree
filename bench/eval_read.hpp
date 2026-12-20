// fcp_read in eval mode (docs/reader.md §5): a set's sessions as GitHub has them, once its times
// may be read (docs/prereg.md §3, Blind), turned into bench/reader.hpp's tables. Which attempts,
// and the plan lists, θ files and accuracy-model-v1.tsv they ran on, come from the record branches
// and the tags, never from the command line or the checkout. Nothing here times anything.
#pragma once

#include "eval_world.hpp"

#include <map>
#include <string>
#include <vector>

namespace fcp::bench::reader {

struct eval_reading {
    std::map<std::string, std::string> tables; // by file name
    std::vector<std::string> said;             // counts and verdicts, never a time
};

// The tables of one set: "S" (S1 to S3), "E" (E1 to E3), "T" (T1 to T3), "E0" or "T0".
//
// S, E and T: tables_of's, from each slot's session, with what the accuracy file leaves out. A set
// with a slot that ended without one has none of these, and `said` says why.
// E0 and T0: part_tables's, from every valid part, and parts.tsv, which names each length of the
// slot and its part, or why it has none.
// Every set: attempts.tsv, each attempt with its outcome and reason (§3, Attempts). For S, E and T,
// beside_tables's for each void or stopped attempt, and for each session of a set without tables of
// its own, with the attempt before the file's name: "S2-4.gate-times.tsv".
//
// false, with why, when:
// - the set's times are still blind (blind_refusal), or GitHub cannot be read;
// - the three slots do not have one plan list, or a session's start record names another list, θ,
//   accuracy file or binary than the tags do;
// - a session's files do not agree with its ledger. A void or stopped attempt with either fault is
//   reported so, and the rest is read.
bool read_set(const launch::eval::sources &from, const std::string &set, eval_reading &out,
              std::string &why);

} // namespace fcp::bench::reader
