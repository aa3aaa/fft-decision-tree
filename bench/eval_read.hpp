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
// S, E and T: tables_of's, from each slot's session, with what the accuracy file leaves out.
// E0 and T0: part_tables's, from every valid part, and parts.tsv, which names each length of the
// slot and its part, or why it has none.
//
// false, with why, when:
// - the set's times are still blind (blind_refusal), or GitHub cannot be read;
// - a slot of S, E or T ended without a session: the report says so in place of a table;
// - the three sessions did not run on one plan list, or a start record names another list, θ,
//   accuracy file or binary than the tags do;
// - an attempt's files do not agree with its ledger.
bool read_set(const launch::eval::sources &from, const std::string &set, eval_reading &out,
              std::string &why);

} // namespace fcp::bench::reader
