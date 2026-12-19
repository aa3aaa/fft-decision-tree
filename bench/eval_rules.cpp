// Eval mode's rules for starting a slot (bench/eval_rules.hpp).
#include "eval_rules.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace fcp::bench::launch::eval {

namespace {

using slot::slot_id;

[[noreturn]] void refuse(const std::string &what)
{
    throw std::invalid_argument(what);
}

bool hex_of(const std::string &s, std::size_t digits)
{
    return s.size() == digits && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}

std::vector<std::string> fields(const std::string &line)
{
    std::vector<std::string> out(1);
    for (const char c : line) {
        if (c == '\t') {
            out.emplace_back();
        } else {
            out.back() += c;
        }
    }
    return out;
}

std::string at(const attempt &a)
{
    return slot::name_of(a.result.slot) + "-" + std::to_string(a.result.attempt) +
           (a.result.n == 0 ? "" : " (n " + std::to_string(a.result.n) + ")");
}

bool finished(const state &s)
{
    return s.what == progress::session || s.what == progress::ended;
}

// The third slot of s's set and the two before it, for S1 to S3, E1 to E3 and T1 to T3.
std::array<slot_id, 3> set_of(slot_id s)
{
    const char c = slot::name_of(s)[0];
    return c == 'S'   ? std::array<slot_id, 3>{slot_id::s1, slot_id::s2, slot_id::s3}
           : c == 'E' ? std::array<slot_id, 3>{slot_id::e1, slot_id::e2, slot_id::e3}
                      : std::array<slot_id, 3>{slot_id::t1, slot_id::t2, slot_id::t3};
}

state parts_state(slot_id s, const std::vector<attempt> &of_s, const world &w)
{
    const std::vector<std::uint64_t> &lengths = s == slot_id::e0 ? w.test_a : w.test_b;
    std::map<std::uint64_t, int> tries;
    std::set<std::uint64_t> valid;
    for (const attempt &a : of_s) {
        if (a.result.what == outcome::stopped) {
            return {progress::ended, at(a) + " stopped other than under (d): " + a.result.why};
        }
        if (late(a)) {
            return {progress::ended, at(a) + " was pushed more than 24 hours after its end"};
        }
        ++tries[a.result.n];
        if (a.result.what == outcome::valid) {
            valid.insert(a.result.n);
        }
    }
    const bool all =
        !lengths.empty() && std::all_of(lengths.begin(), lengths.end(), [&](std::uint64_t n) {
            return valid.count(n) != 0 || tries[n] >= kMaxAttempts;
        });
    if (!all) {
        return {of_s.empty() ? progress::untouched : progress::open, ""};
    }
    return valid.empty() ? state{progress::ended, "no part of it is valid"}
                         : state{progress::session, ""};
}

} // namespace

std::string builds_header()
{
    return "binary\tbuild\tsha256\tclang\tsdk";
}

std::vector<build_row> parse_builds(const std::string &text)
{
    std::istringstream in(text);
    std::string line;
    if (text.empty() || text.back() != '\n' || !std::getline(in, line) || line != builds_header()) {
        refuse("builds.tsv does not open with its header, or is cut off");
    }
    std::vector<build_row> out;
    while (std::getline(in, line)) {
        const std::vector<std::string> f = fields(line);
        if (f.size() != 5 || f[0] != "fcp_slot" || (f[1] != "1" && f[1] != "2") ||
            !hex_of(f[2], 64) || f[3].empty() || f[4].empty()) {
            refuse("builds.tsv: not a row of it: " + line);
        }
        out.push_back({f[1] == "1" ? 1 : 2, f[2], f[3], f[4]});
    }
    if (out.size() != 2 || out[0].build == out[1].build || out[0].sha256 == out[1].sha256) {
        refuse("builds.tsv must list builds 1 and 2, once each, as two different binaries");
    }
    return out;
}

std::string build_refusal(const std::vector<build_row> &builds, slot_id s,
                          const std::string &sha256)
{
    const int want = slot::build_of(s);
    for (const build_row &b : builds) {
        if (b.build == want && b.sha256 == sha256) {
            return "";
        }
    }
    return slot::name_of(s) + " runs build " + std::to_string(want) +
           ", and this binary is not the one builds.tsv lists for it as of model-v1 (SHA-256 " +
           sha256 + ")";
}

tags parse_tags(const std::string &ls_remote)
{
    tags t;
    const std::map<std::string, std::string tags::*> names = {
        {"model-v1", &tags::model_v1},
        {"eval-v1", &tags::eval_v1},
        {"analysis-frozen", &tags::analysis_frozen},
        {"freeze-end", &tags::freeze_end}};
    std::set<std::string> peeled;
    std::istringstream in(ls_remote);
    std::string line;
    while (std::getline(in, line)) {
        const std::vector<std::string> f = fields(line);
        const std::string prefix = "refs/tags/";
        if (f.size() != 2 || !hex_of(f[0], 40) || f[1].rfind(prefix, 0) != 0) {
            refuse("not a line of git ls-remote --tags: " + line);
        }
        std::string name = f[1].substr(prefix.size());
        const bool commit_line = name.size() > 3 && name.substr(name.size() - 3) == "^{}";
        if (commit_line) {
            name.resize(name.size() - 3);
        }
        const auto it = names.find(name);
        // An annotated tag has two lines, its own object's and, with "^{}", its commit's.
        if (it != names.end() && (commit_line || peeled.count(name) == 0)) {
            t.*(it->second) = f[0];
            if (commit_line) {
                peeled.insert(name);
            }
        }
    }
    return t;
}

bool late(const attempt &a)
{
    return a.pushed - a.ended > kPushWithinS;
}

state state_of(slot_id s, const world &w)
{
    std::vector<attempt> of_s;
    for (const attempt &a : w.attempts) {
        if (a.result.slot == s) {
            of_s.push_back(a);
        }
    }
    // Nothing is decided on an attempt that is not settled.
    for (const attempt &a : of_s) {
        if (a.result.what == outcome::unresolved) {
            return {progress::blocked, at(a) + " is unresolved: " + a.result.why};
        }
        if (a.ended <= 0 || a.pushed <= 0) {
            return {progress::blocked, at(a) + " has no end time, or no push time from GitHub"};
        }
    }
    if (slot::is_part(s)) {
        return parts_state(s, of_s, w);
    }
    for (const attempt &a : of_s) {
        if (a.result.what == outcome::valid) {
            return {progress::session, ""};
        }
    }
    for (const attempt &a : of_s) {
        if (a.result.what == outcome::stopped) {
            return {progress::ended, at(a) + " stopped other than under (d): " + a.result.why};
        }
        if (late(a)) {
            return {progress::ended, at(a) + " was pushed more than 24 hours after its end"};
        }
    }
    if (of_s.size() >= static_cast<std::size_t>(kMaxAttempts)) {
        return {progress::ended, "its " + std::to_string(kMaxAttempts) + " attempts are void"};
    }
    return {of_s.empty() ? progress::untouched : progress::open, ""};
}

bool ended_early(slot_id part_slot, const world &w)
{
    return std::any_of(w.attempts.begin(), w.attempts.end(), [&](const attempt &a) {
        return a.result.slot == part_slot && (a.result.what == outcome::stopped || late(a));
    });
}

std::string start_refusal(slot_id s, const world &w)
{
    const std::string name = slot::name_of(s);
    if (w.on_github.model_v1.empty()) {
        return "the tag model-v1 is not on GitHub";
    }
    if (!w.on_github.freeze_end.empty()) {
        return "the tag freeze-end is on GitHub: the slots are over";
    }
    if (name[0] == 'E' && s != slot_id::e0 && w.on_github.eval_v1.empty()) {
        return name + " needs the tag eval-v1, which is not on GitHub";
    }
    if (name[0] == 'T' && w.on_github.analysis_frozen.empty()) {
        return name + " needs the tag analysis-frozen, which is not on GitHub";
    }
    bool before = true;
    for (const slot_id o : kOrder) {
        if (o == s) {
            before = false;
            continue;
        }
        const state st = state_of(o, w);
        if (before && !finished(st)) {
            return name + " comes after " + slot::name_of(o) + ", which " +
                   (st.what == progress::untouched ? "has not run"
                    : st.what == progress::open    ? "has not finished"
                                                   : "is not settled (" + st.why + ")");
        }
        if (!before && st.what != progress::untouched) {
            return name + " comes before " + slot::name_of(o) + ", which has an attempt already";
        }
    }
    const state own = state_of(s, w);
    if (own.what == progress::session) {
        return name + " has its session";
    }
    if (own.what == progress::ended || own.what == progress::blocked) {
        return name + (own.what == progress::ended ? " ended with no session: " : ": ") + own.why;
    }
    if (!slot::is_part(s) && s == set_of(s)[2]) {
        long long last = 0;
        for (const attempt &a : w.attempts) {
            if (a.result.slot == set_of(s)[0] || a.result.slot == set_of(s)[1]) {
                last = std::max(last, a.ended);
            }
        }
        const std::string pair =
            slot::name_of(set_of(s)[0]) + " and " + slot::name_of(set_of(s)[1]);
        if (w.local_date(w.boot) <= w.local_date(last)) {
            return name + " needs a restart of the Mac on a later date than the last attempt of " +
                   pair + " ended (" + w.local_date(last) + "); it last started on " +
                   w.local_date(w.boot);
        }
    }
    return "";
}

std::string blind_refusal(slot_id s, const world &w)
{
    const slot_id last = slot::is_part(s) ? s : set_of(s)[2];
    // Every attempt of the set is settled, so each has ended and is pushed, and the last slot is
    // over. A slot starts only when those before it are.
    for (const slot_id o : slot::is_part(s)
                               ? std::vector<slot_id>{s}
                               : std::vector<slot_id>{set_of(s)[0], set_of(s)[1], last}) {
        const state st = state_of(o, w);
        if (!finished(st)) {
            return slot::name_of(s) + "'s times are blind until " + slot::name_of(last) +
                   " has finished and every attempt is pushed (docs/prereg.md section 3)";
        }
    }
    return "";
}

} // namespace fcp::bench::launch::eval
