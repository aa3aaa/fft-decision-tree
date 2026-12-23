#include "settle.hpp"

#include "clockdiag.hpp"

#include <algorithm>

namespace fcp::bench::launch {

const std::vector<stop_cause> &stop_causes()
{
    static const std::vector<stop_cause> all{
        {"panic", outcome::void_d, "a kernel panic"},
        {"power", outcome::void_d, "a power shutdown"},
        {"battery", outcome::void_d, "a battery shutdown"},
        {"thermal", outcome::void_d, "a thermal shutdown"},
        {"update", outcome::void_d, "a restart for an update"},
        {"memory", outcome::void_d, "a memory kill"},
        {"harness", outcome::void_d, "the harness's own error, or its watchdog"},
        {"person", outcome::stopped, "a person or another process stopped it"},
        {"unknown", outcome::stopped, "nothing shows that the system or the harness stopped it"}};
    return all;
}

namespace {

const stop_cause *cause_of(const std::string &name)
{
    for (const stop_cause &c : stop_causes()) {
        if (name == c.name) {
            return &c;
        }
    }
    return nullptr;
}

std::string name_of(const judged &j)
{
    return slot::name_of(j.slot) + "-" + std::to_string(j.attempt);
}

} // namespace

aa::key_values settled_lines(const judged &j, const stop_cause &c, const std::string &evidence,
                             const std::string &commit, const std::string &utc,
                             const std::string &launcher_sha256)
{
    return {{"tool", "fcp_launch"},
            {"launcher_sha256", launcher_sha256},
            {"slot", slot::name_of(j.slot)},
            {"attempt", std::to_string(j.attempt)},
            {"record_commit", commit},
            {"cause", c.name},
            {"outcome", name_of(c.what)},
            {"evidence", evidence},
            {"settled_utc", utc}};
}

bool settle(const aa::key_values &settled, judged &j, std::string &why)
{
    const std::string file = name_of(j) + "'s " + kSettledFile;
    if (value_of(settled, "slot") != slot::name_of(j.slot) ||
        value_of(settled, "attempt") != std::to_string(j.attempt)) {
        why = file + " is not that attempt's";
        return false;
    }
    const stop_cause *c = cause_of(value_of(settled, "cause"));
    if (c == nullptr || value_of(settled, "outcome") != name_of(c->what)) {
        why = file + " does not give one of the causes with its outcome";
        return false;
    }
    const std::string evidence = value_of(settled, "evidence");
    if (evidence.empty()) {
        why = file + " gives no evidence";
        return false;
    }
    j.what = c->what;
    j.why = std::string("settled by the author: ") + c->text + " (" + evidence + ")";
    return true;
}

int run_settle(const options &o, const hooks &h)
{
    const auto say = [&](const std::string &s) {
        if (h.say) {
            h.say(clockdiag::redact_home(s, h.home));
        }
    };
    const auto refuse = [&](const std::string &s) {
        say("fcp_launch: refusing: " + s);
        return 2;
    };
    std::string commit, why;
    if (!h.checkout(commit, why)) {
        return refuse(why);
    }
    std::vector<record_dir> records;
    if (!h.records(records, why)) {
        return refuse("cannot read the records: " + why);
    }
    const auto it = std::find_if(records.begin(), records.end(), [&](const record_dir &r) {
        return r.slot + "-" + std::to_string(r.attempt) == o.settle;
    });
    if (it == records.end()) {
        return refuse(o.settle + " is not on record");
    }
    const record_dir &r = *it;
    judged j;
    if (!judge(r, j, why)) {
        return refuse(why);
    }
    if (j.what != outcome::unresolved) {
        return refuse(o.settle + " is " + name_of(j.what) + (j.why.empty() ? "" : ", " + j.why) +
                      ": only an unresolved attempt is settled, and only once");
    }
    if (r.launch.empty()) {
        return refuse(o.settle + ": " + j.why);
    }
    if (!r.settled.empty()) {
        return refuse(j.why);
    }
    if (o.settle_as.empty()) {
        say(o.settle + " is unresolved: " + j.why);
        for (const auto &[key, value] : r.rule_d) {
            say("  " + key + "\t" + value);
        }
        say("Settle it once, for good, with fcp_launch --eval --settle " + o.settle +
            " --as CAUSE --evidence TEXT:");
        for (const stop_cause &c : stop_causes()) {
            say(std::string("  ") + c.name + "\t" + name_of(c.what) + "\t" + c.text);
        }
        return 0;
    }
    const stop_cause *c = cause_of(o.settle_as);
    if (c == nullptr) {
        return refuse("--as " + o.settle_as + " is not one of the causes");
    }
    const std::string evidence = clockdiag::redact_home(o.evidence, h.home);
    if (evidence.find_first_not_of(' ') == std::string::npos || evidence.size() > kEvidenceMax ||
        rule_d::clean(evidence) != evidence) {
        return refuse("--evidence is one line of 1 to " + std::to_string(kEvidenceMax) + " bytes");
    }
    const aa::key_values settled =
        settled_lines(j, *c, evidence, r.commit, h.utc_now ? h.utc_now() : "NA", h.launcher_sha256);
    judged after = j;
    if (!settle(settled, after, why)) {
        return refuse(why);
    }
    options with = o;
    with.slot = j.slot;
    with.slot_set = true;
    std::string pushed;
    const auto once = [&] {
        return h.push_settled(branch_of(with), repo_dir_of(with, j.slot, j.attempt), settled,
                              "fcp_launch: eval " + o.settle + ", settled", pushed, why);
    };
    if (!with_retries(h, say, once, why)) {
        say("fcp_launch: the push failed: " + why);
        return 4;
    }
    say("fcp_launch: " + o.settle + " is " + name_of(after.what) + ", " + after.why +
        "; pushed to " + branch_of(with) + " (" + pushed + ")");
    say("fcp_launch: fcp_launch --eval --status says what may start");
    return 0;
}

} // namespace fcp::bench::launch
