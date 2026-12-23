// A person's settlement of an attempt that rule (d)'s check left unresolved (docs/eval.md §2): one
// file more in the attempt's directory, settled.tsv, pushed by itself. It names a cause of a fixed
// list, and the cause alone says whether the attempt is void under (d) or stopped (docs/prereg.md
// §3, Void). It never makes an attempt valid, and never changes an outcome the harness found.
#pragma once

#include "launch.hpp"

#include <string>
#include <vector>

namespace fcp::bench::launch {

inline constexpr std::size_t kEvidenceMax = 600; // bytes of --evidence

struct stop_cause {
    const char *name; // --as
    outcome what;     // void_d or stopped
    const char *text;
};
// Rule (d)'s own list, then the two that end the slot.
const std::vector<stop_cause> &stop_causes();

// settled.tsv of an attempt. commit is the record it settles, by the last commit that changed it.
aa::key_values settled_lines(const judged &j, const stop_cause &c, const std::string &evidence,
                             const std::string &commit, const std::string &utc,
                             const std::string &launcher_sha256);
// j, unresolved, as its settled.tsv has it. false, with why, when the file is not one of
// settled_lines's for that slot and attempt: j is left as it is.
bool settle(const aa::key_values &settled, judged &j, std::string &why);

// --settle NAME: without --as, what the record says of the attempt and the causes to choose from;
// with it, settled.tsv is pushed. Eval mode only. Refused (2) unless the attempt's files are on
// GitHub and it is unresolved, so an attempt is settled once. 4: the push failed.
int run_settle(const options &o, const hooks &h);

} // namespace fcp::bench::launch
