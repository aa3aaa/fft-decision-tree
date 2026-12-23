#include "launch.hpp"

#include "clockdiag.hpp"
#include "settle.hpp"

#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <sstream>

namespace fcp::bench::launch {

namespace {

bool parse_n(const std::string &s, std::uint64_t &out)
{
    if (s.empty() || s.size() > 7 || s.find_first_not_of("0123456789") != std::string::npos) {
        return false;
    }
    out = std::strtoull(s.c_str(), nullptr, 10);
    return out > 0;
}

// fcp_slot's options the launcher passes on: with a value, and the flag.
const std::set<std::string> kPassValue{"--max-load15", "--b2_1",        "--b2_2",    "--b2_3",
                                       "--b1fit_1",    "--b1fit_2",     "--b1fit_3", "--estimate",
                                       "--vdsp",       "--time-limit-s"};
const std::set<std::string> kPartOnly{"--b2_1",         "--b2_2",    "--b2_3",     "--b1fit_1",
                                      "--b1fit_2",      "--b1fit_3", "--estimate", "--vdsp",
                                      "--time-limit-s", "--partial"};
// fcp_slot's options that only the launcher sets.
const std::set<std::string> kLauncherSets{
    "--attempt",         "--out",         "--commit", "--handshake", "--following-part",
    "--launcher-sha256", "--heartbeat-fd"};

} // namespace

command parse_args(const std::vector<std::string> &args, options &o, std::string &why)
{
    bool part_only = false;
    bool watchdog_set = false;
    bool status = false;
    bool check_list = false;
    bool settles = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string &a = args[i];
        auto value = [&](std::string &out) {
            if (i + 1 >= args.size()) {
                why = a + " needs a value";
                return false;
            }
            out = args[++i];
            return true;
        };
        std::string v;
        if (a == "--rehearsal") {
            o.rehearsal = true;
        } else if (a == "--eval") {
            o.eval = true;
        } else if (a == "--status") {
            status = true;
        } else if (a == "--parts") {
            std::uint64_t k = 0;
            if (!value(v)) {
                return command::usage;
            }
            if (!parse_n(v, k) || k < 1 || k > 999) {
                why = "--parts " + v + " is not 1 to 999";
                return command::usage;
            }
            o.parts = static_cast<int>(k);
        } else if (a == "--series") {
            if (!value(o.series)) {
                return command::usage;
            }
        } else if (a == "--slot") {
            if (!value(v)) {
                return command::usage;
            }
            if (!slot::parse_slot(v, o.slot)) {
                why = "--slot " + v + " is not S1 to S3, E0 to E3 or T0 to T3";
                return command::usage;
            }
            o.slot_set = true;
        } else if (a == "--list") {
            if (!value(o.list)) {
                return command::usage;
            }
        } else if (a == "--n") {
            if (!value(v)) {
                return command::usage;
            }
            std::stringstream ss(v);
            std::string item;
            while (std::getline(ss, item, ',')) {
                std::uint64_t n = 0;
                if (!parse_n(item, n)) {
                    why = "--n " + v + ": " + item + " is not a length";
                    return command::usage;
                }
                o.lengths.push_back(n);
            }
            if (v.empty() || v.back() == ',') {
                why = "--n " + v + " is not a list of lengths";
                return command::usage;
            }
        } else if (a == "--records") {
            if (!value(o.records)) {
                return command::usage;
            }
        } else if (a == "--remote") {
            if (!value(o.remote)) {
                return command::usage;
            }
        } else if (a == "--fcp-slot") {
            if (!value(o.fcp_slot)) {
                return command::usage;
            }
        } else if (a == "--push-record") {
            if (!value(o.push_record)) {
                return command::usage;
            }
        } else if (a == "--check-list") {
            if (!value(o.check_list)) {
                return command::usage;
            }
            check_list = true;
        } else if (a == "--settle" || a == "--as" || a == "--evidence") {
            std::string &to = a == "--settle" ? o.settle : a == "--as" ? o.settle_as : o.evidence;
            if (!value(to)) {
                return command::usage;
            }
            if (to.empty()) {
                why = a + " is empty";
                return command::usage;
            }
            settles = true;
        } else if (a == "--watchdog-s") {
            if (!value(v)) {
                return command::usage;
            }
            char *end = nullptr;
            const double x = std::strtod(v.c_str(), &end);
            if (v.empty() || end != v.c_str() + v.size() || !(x >= kMinWatchdogS) ||
                !(x <= 86400)) {
                why = "--watchdog-s " + v + " is not a number of seconds from 120 to 86400";
                return command::usage;
            }
            o.watchdog_s = x;
            watchdog_set = true;
        } else if (a == "--smoke") {
            o.smoke = true;
        } else if (a == "--partial") {
            o.pass.push_back(a);
            part_only = true;
        } else if (kPassValue.count(a) != 0) {
            if (!value(v)) {
                return command::usage;
            }
            o.pass.push_back(a);
            o.pass.push_back(v);
            part_only = part_only || kPartOnly.count(a) != 0;
        } else if (kLauncherSets.count(a) != 0) {
            why = a + " is the launcher's to set";
            return command::usage;
        } else {
            why = "unknown argument " + a;
            return command::usage;
        }
    }
    if (o.rehearsal == o.eval) {
        why = "one of --rehearsal and --eval is required";
        return command::usage;
    }
    if ((status || check_list || settles) && !o.eval) {
        why = std::string(status       ? "--status is"
                          : check_list ? "--check-list is"
                                       : "--settle, with --as and --evidence, is") +
              " eval mode's";
        return command::usage;
    }
    if (o.parts != 0 && (!o.eval || !o.slot_set || !slot::is_part(o.slot))) {
        why = "--parts is for E0 and T0 in eval mode";
        return command::usage;
    }
    if (o.remote.empty() || o.remote.find_first_of(" \t\n:/") != std::string::npos ||
        o.remote[0] == '-') {
        why = "--remote " + o.remote + " is not a remote's name";
        return command::usage;
    }
    if (o.eval) {
        // Eval mode's slots take their lists, options and limits from the tagged commits.
        if (!o.series.empty() || !o.list.empty() || !o.lengths.empty() || !o.pass.empty() ||
            o.smoke || watchdog_set) {
            why = "eval mode takes --status, or --slot and --records, or --slot and --check-list, "
                  "or --push-record, or --settle; with --remote, --fcp-slot and --parts, and "
                  "nothing else";
            return command::usage;
        }
        if (settles) {
            if (o.settle.empty() || o.settle_as.empty() != o.evidence.empty() || status ||
                check_list || o.slot_set || !o.records.empty() || !o.fcp_slot.empty() ||
                !o.push_record.empty()) {
                why = "--settle takes an attempt, as S2-4, alone or with both --as and --evidence";
                return command::usage;
            }
            return command::settle;
        }
        if (check_list) {
            if (status || !o.records.empty() || !o.fcp_slot.empty() || !o.push_record.empty() ||
                o.check_list.empty() || !o.slot_set || slot::is_gate(o.slot) ||
                slot::is_part(o.slot)) {
                why = "--check-list takes a file and --slot, E1 to E3 or T1 to T3, alone";
                return command::usage;
            }
            return command::check_list;
        }
        const bool runs = o.slot_set || !o.records.empty() || !o.fcp_slot.empty();
        if (int{status} + int{runs} + int{!o.push_record.empty()} != 1 ||
            (runs && (!o.slot_set || o.records.empty()))) {
            why = "--eval takes one of --status, --slot with --records, and --push-record";
            return command::usage;
        }
        return status ? command::status : runs ? command::run : command::push_record;
    }
    if (!o.series.empty() && !series_ok(o.series)) {
        why = "--series " + o.series + " is not 1 to 16 of a-z, 0-9 and '-', not first '-'";
        return command::usage;
    }
    if (!o.push_record.empty()) {
        if (o.series.empty() || o.slot_set || !o.list.empty() || !o.lengths.empty() ||
            !o.pass.empty() || o.smoke || !o.records.empty() || watchdog_set) {
            why = "--push-record takes --series, and --remote, and nothing else";
            return command::usage;
        }
        return command::push_record;
    }
    if (!o.slot_set || o.records.empty()) {
        why = "--slot and --records are required";
        return command::usage;
    }
    if (o.series.empty() && !o.smoke) {
        why = "--series is required: it names the rehearsal's record branches";
        return command::usage;
    }
    if (slot::is_part(o.slot)) {
        if (o.lengths.empty() || !o.list.empty()) {
            why = slot::name_of(o.slot) + " runs in parts: it takes --n, and no --list";
            return command::usage;
        }
        std::sort(o.lengths.begin(), o.lengths.end());
        if (std::adjacent_find(o.lengths.begin(), o.lengths.end()) != o.lengths.end()) {
            why = "--n names a length twice";
            return command::usage;
        }
    } else if (o.list.empty() || !o.lengths.empty() || part_only) {
        why = slot::name_of(o.slot) + " takes --list, and none of the E0 and T0 parts' options";
        return command::usage;
    }
    if (o.smoke) {
        o.pass.emplace_back("--smoke");
    }
    return command::run;
}

bool series_ok(const std::string &s)
{
    if (s.empty() || s.size() > 16 || s[0] == '-') {
        return false;
    }
    return s.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") == std::string::npos;
}

std::string branch_of(const options &o)
{
    if (o.eval) {
        return std::string(kRawPrefix) + "/" + slot::name_of(o.slot);
    }
    return std::string(kRehearsalPrefix) + "/" + o.series + "/" + slot::name_of(o.slot);
}

std::string repo_dir_of(const std::string &series, slot::slot_id s, int attempt)
{
    return std::string(kRehearsalRoot) + "/" + series + "/" + slot::name_of(s) + "-" +
           std::to_string(attempt);
}

std::string repo_dir_of(const options &o, slot::slot_id s, int attempt)
{
    return o.eval ? std::string(kRawRoot) + "/" + slot::name_of(s) + "-" + std::to_string(attempt)
                  : repo_dir_of(o.series, s, attempt);
}

// ---- Records ---------------------------------------------------------------------------------

std::string name_of(outcome w)
{
    switch (w) {
    case outcome::valid:
        return "valid";
    case outcome::void_d:
        return "void under (d)";
    case outcome::void_bc:
        return "void under (b) or (c)";
    case outcome::stopped:
        return "stopped, not under (d)";
    case outcome::unresolved:
        return "unresolved";
    }
    return "?";
}

std::string value_of(const aa::key_values &kv, const std::string &key)
{
    for (const auto &[k, v] : kv) {
        if (k == key) {
            return v;
        }
    }
    return "";
}

aa::key_values parse_kv(const std::string &text)
{
    aa::key_values kv;
    std::stringstream ss(text);
    std::string line;
    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const std::size_t tab = line.find('\t');
        if (line.empty() || line == "key\tvalue" || tab == std::string::npos) {
            continue;
        }
        kv.emplace_back(line.substr(0, tab), line.substr(tab + 1));
    }
    return kv;
}

namespace {

// An attempt with no end record: the watchdog's stop, SIGINT, an exit with no end record, or the
// verdict of rule (d)'s check, in that order.
void judge_no_end(const record_dir &r, judged &out)
{
    const std::string ended = value_of(r.launch, "fcp_slot_exit");
    if (value_of(r.launch, "watchdog") == "fired") {
        out.what = outcome::void_d;
        out.why = "the watchdog stopped fcp_slot: no batch ended in " +
                  value_of(r.launch, "watchdog_s") + " s (the harness's watchdog)";
        return;
    }
    if (ended == "signal " + std::to_string(SIGINT) ||
        ended == "signal " + std::to_string(SIGQUIT)) {
        // The system never stops a process with SIGINT or SIGQUIT: Ctrl-C or Ctrl-\, or another
        // process, did.
        const bool quit = ended == "signal " + std::to_string(SIGQUIT);
        out.what = outcome::stopped;
        out.why = quit ? "SIGQUIT ended fcp_slot: Ctrl-\\, or another process"
                       : "SIGINT ended fcp_slot: Ctrl-C, or another process";
        return;
    }
    if (!ended.empty() && ended.find_first_not_of("0123456789") == std::string::npos) {
        // fcp_slot writes its end record on every way out after its start record; an exit
        // without one is its own error, with its error log in fcp_slot-output.txt.
        out.what = outcome::void_d;
        out.why = "fcp_slot exited (exit " + ended +
                  ") with no end record: the harness ended on an error (its log: " + kOutputFile +
                  ")";
        return;
    }
    rule_d::verdict_kind v{};
    if (rule_d::parse_verdict(value_of(r.launch, "rule_d"), v)) {
        const std::string why = value_of(r.launch, "rule_d_why");
        switch (v) {
        case rule_d::verdict_kind::d:
            out.what = outcome::void_d;
            out.why = "rule (d)'s check: " + why;
            return;
        case rule_d::verdict_kind::stopped:
            out.what = outcome::stopped;
            out.why = "rule (d)'s check: " + why;
            return;
        case rule_d::verdict_kind::unresolved:
            out.what = outcome::unresolved;
            out.why =
                "rule (d)'s check left it unresolved (" + why + "): a person reads " + kRuleDFile;
            return;
        }
    }
    out.what = outcome::unresolved;
    out.why = r.launch.empty()
                  ? "it has no end record and no launch.tsv: its launcher ended with it; push its "
                    "directory with --push-record, which runs rule (d)'s check"
                  : "it has no end record, and rule (d)'s check has no verdict on it";
}

} // namespace

bool judge(const record_dir &r, judged &out, std::string &why)
{
    if (!slot::parse_slot(r.slot, out.slot)) {
        why = r.slot + " is not a slot";
        return false;
    }
    if (r.start.empty()) {
        why = r.slot + "-" + std::to_string(r.attempt) + " has no start record";
        return false;
    }
    out.attempt = r.attempt;
    const bool part = slot::is_part(out.slot);
    if (part) {
        std::uint64_t n = 0;
        out.n = parse_n(value_of(r.start, "n"), n) ? n : 0;
    }
    const std::string exit = value_of(r.end, "exit");
    if (exit.empty()) {
        judge_no_end(r, out);
        // A settlement counts only for an attempt that is unresolved once its files are pushed.
        std::string not_settled;
        if (out.what == outcome::unresolved && !r.launch.empty() && !r.settled.empty() &&
            !settle(r.settled, out, not_settled)) {
            out.why += "; " + not_settled;
        }
        return true;
    }
    // The harness's own errors (d): exit 3, and exit 4, where the launcher could not push the
    // start record and so released no timing.
    const auto harness_error = [&] {
        out.what = outcome::void_d;
        out.why = exit == "4" ? "exit 4: the start record could not be pushed, so nothing was "
                                "timed (the harness's error)"
                              : "exit 3: the harness stopped on an error";
    };
    if (part) {
        if (value_of(r.voids, "void_d") == "yes") {
            out.what = outcome::void_d;
            out.why = value_of(r.voids, "void_d_reason");
        } else if (exit == "3" || exit == "4") {
            harness_error();
        } else if (value_of(r.end, "done") == "1" && exit == "0") {
            out.what = outcome::valid;
        } else {
            out.what = outcome::stopped;
            out.why = "exit " + exit + ": " + value_of(r.end, "stopped");
        }
        return true;
    }
    if (exit == "0") {
        const std::string bc = value_of(r.voids, "void_b_or_c");
        out.what = bc == "1" ? outcome::void_bc : outcome::valid;
        out.why = bc == "1" ? "void.tsv: void_b_or_c 1" : bc == "0" ? "" : "void not judged";
    } else if (exit == "3" || exit == "4") {
        harness_error();
    } else {
        out.what = outcome::stopped;
        out.why = "exit " + exit;
    }
    return true;
}

int next_attempt(const std::vector<record_dir> &records)
{
    int k = 0;
    for (const record_dir &r : records) {
        k = std::max(k, r.attempt);
    }
    return k + 1;
}

namespace {

std::string at(const judged &j)
{
    std::string s = slot::name_of(j.slot) + "-" + std::to_string(j.attempt);
    if (j.n != 0) {
        s += " (n " + std::to_string(j.n) + ")";
    }
    return s;
}

} // namespace

std::string slot_refusal(slot::slot_id s, const std::vector<judged> &on_branch)
{
    int attempts = 0;
    for (const judged &j : on_branch) {
        if (j.slot != s) {
            continue;
        }
        ++attempts;
        switch (j.what) {
        case outcome::unresolved:
            return at(j) + " " + j.why;
        case outcome::valid:
            return slot::name_of(s) + " has its session: attempt " + at(j);
        case outcome::stopped:
            return slot::name_of(s) + " ended with no session at " + at(j) + " (" + j.why + ")";
        case outcome::void_d:
        case outcome::void_bc:
            break;
        }
    }
    if (attempts >= kMaxAttempts) {
        return slot::name_of(s) + " has had its " + std::to_string(kMaxAttempts) + " attempts";
    }
    return "";
}

part_plan plan_parts(slot::slot_id s, const std::vector<std::uint64_t> &asked,
                     const std::vector<judged> &on_branch)
{
    part_plan p;
    std::map<std::uint64_t, int> attempts;
    std::set<std::uint64_t> valid;
    std::uint64_t last = 0;
    for (const judged &j : on_branch) {
        if (j.slot != s) {
            continue;
        }
        if (j.what == outcome::unresolved) {
            p.refusal = at(j) + " " + j.why;
            return p;
        }
        if (j.what == outcome::stopped) {
            p.refusal = slot::name_of(s) + " ended at " + at(j) + " (" + j.why +
                        "): a part that stops other than under (d) ends it (§3, Slots)";
            return p;
        }
        ++attempts[j.n];
        if (j.what == outcome::valid) {
            valid.insert(j.n);
        }
        last = std::max(last, j.n);
    }
    const std::set<std::uint64_t> want(asked.begin(), asked.end());
    for (const auto &[n, a] : attempts) {
        if (valid.count(n) == 0 && a < kMaxAttempts && want.count(n) == 0) {
            p.refusal = "n " + std::to_string(n) + " has only void parts on record (" +
                        std::to_string(a) + " of " + std::to_string(kMaxAttempts) +
                        " attempts), and a void part is repeated (§3, Slots): list it again";
            return p;
        }
    }
    for (const std::uint64_t n : asked) {
        if (valid.count(n) != 0) {
            p.done.push_back(n);
        } else if (attempts[n] >= kMaxAttempts) {
            p.exhausted.push_back(n);
        } else if (n < last) {
            p.refusal = "n " + std::to_string(n) + " comes before n " + std::to_string(last) +
                        ", which has a part on record: parts run in ascending N (§3, Slots)";
            return p;
        } else {
            p.todo.emplace_back(n, attempts[n]);
        }
    }
    return p;
}

// ---- The run ---------------------------------------------------------------------------------

bool with_retries(const hooks &h, const std::function<void(const std::string &)> &say,
                  const std::function<bool()> &once, const std::string &why)
{
    for (int t = 1; t <= kPushTries; ++t) {
        if (once()) {
            return true;
        }
        say("fcp_launch: push " + std::to_string(t) + " of " + std::to_string(kPushTries) +
            " failed: " + why);
        if (t < kPushTries && h.pause) {
            h.pause(kPushRetryPauseS);
        }
    }
    return false;
}

namespace {

// One attempt as the run sees it.
struct ran {
    int attempt = 0;
    std::uint64_t n = 0;
    std::string dir;
    bool started = false; // fcp_slot wrote its start record: it is an attempt
    bool pushed = false;  // its files were pushed when it ended (in smoke: always)
    judged j;
    std::string why; // when it did not start
};

// Ctrl-C reaches fcp_slot alone while an attempt runs and its files are pushed.
struct held_interrupts {
    const hooks &h;
    explicit held_interrupts(const hooks &hh) : h(hh)
    {
        if (h.hold_interrupts) {
            h.hold_interrupts(true);
        }
    }
    ~held_interrupts()
    {
        if (h.hold_interrupts) {
            h.hold_interrupts(false);
        }
    }
    held_interrupts(const held_interrupts &) = delete;
    held_interrupts &operator=(const held_interrupts &) = delete;
};

std::string seconds(double s)
{
    char b[32];
    std::snprintf(b, sizeof b, "%.3f", s);
    return b;
}

// A push, tried kPushTries times, kPushRetryPauseS apart.
bool push_with_retries(const hooks &h, const std::function<void(const std::string &)> &say,
                       const std::string &branch, const std::string &local, const std::string &repo,
                       const std::string &message, std::string &pushed, std::string &why)
{
    return with_retries(
        h, say, [&] { return h.push(branch, local, repo, message, pushed, why); }, why);
}

// launch.tsv's series: eval mode and smoke have none.
std::string series_in(const options &o)
{
    return o.series.empty() ? "-" : o.series;
}

struct runner {
    const options &o;
    const hooks &h;
    std::string commit;
    std::vector<ran> done;
    eval_plan plan; // eval mode's

    std::string mode() const
    {
        return o.eval ? "eval" : "rehearsal";
    }
    double watchdog_s() const
    {
        return o.eval ? plan.watchdog_s : o.watchdog_s;
    }

    void say(const std::string &s) const
    {
        if (h.say) {
            h.say(clockdiag::redact_home(s, h.home));
        }
    }

    std::string slot_path() const
    {
        if (!o.fcp_slot.empty()) {
            return o.fcp_slot;
        }
        return "fcp_slot";
    }

    // A new local directory for attempt k: <records>/<slot>-<k>, or with .2, .3 ... when an earlier
    // try of the same number left one (a preflight that failed).
    bool local_dir(int k, std::string &dir) const
    {
        const std::string base = o.records + "/" + slot::name_of(o.slot) + "-" + std::to_string(k);
        for (int t = 1; t <= 99; ++t) {
            dir = t == 1 ? base : base + "." + std::to_string(t);
            if (!h.exists(dir)) {
                return h.make_dir(dir);
            }
        }
        return false;
    }

    bool push_with_retries(const std::string &local, const std::string &repo,
                           const std::string &message, std::string &pushed, std::string &why) const
    {
        return launch::push_with_retries(
            h, [this](const std::string &s) { say(s); }, branch_of(o), local, repo, message, pushed,
            why);
    }

    // Runs attempt k (of length n for a part). Returns the launcher's exit code if the run must
    // stop, else -1.
    int attempt(int k, std::uint64_t n, bool following, ran &r)
    {
        r.attempt = k;
        r.n = n;
        if (!local_dir(k, r.dir)) {
            say("fcp_launch: cannot make a new directory for attempt " + std::to_string(k) +
                " under " + o.records);
            return 2;
        }
        const std::string repo = o.smoke ? "-" : repo_dir_of(o, o.slot, k);
        const std::string name = slot::name_of(o.slot) + "-" + std::to_string(k);
        // From here until its files are pushed, Ctrl-C stops fcp_slot and not the launcher.
        const held_interrupts hold{h};
        std::vector<std::string> argv{
            slot_path(), "--" + mode(),     "--slot", slot::name_of(o.slot),
            "--attempt", std::to_string(k), "--out",  r.dir};
        if (slot::is_part(o.slot)) {
            argv.insert(argv.end(), {"--n", std::to_string(n)});
            if (following) {
                argv.emplace_back("--following-part");
            }
        } else if (!o.eval) {
            argv.insert(argv.end(), {"--list", o.list});
        }
        if (!commit.empty()) {
            argv.insert(argv.end(), {"--commit", commit});
        }
        if (!h.launcher_sha256.empty()) {
            argv.insert(argv.end(), {"--launcher-sha256", h.launcher_sha256});
        }
        argv.emplace_back("--handshake");
        argv.insert(argv.end(), {"--heartbeat-fd", std::to_string(kHeartbeatFd), "--watchdog-s",
                                 seconds(watchdog_s())});
        const std::vector<std::string> &more = o.eval ? plan.args : o.pass;
        argv.insert(argv.end(), more.begin(), more.end());

        say("fcp_launch: attempt " + name + (n != 0 ? ", n " + std::to_string(n) : "") +
            (following ? ", a following part" : "") + ": fcp_slot starts");
        std::string start_commit = "no";
        std::string start_why;
        std::string output;
        double start_push_s = -1;
        const std::string started_utc = h.utc_now ? h.utc_now() : "NA";
        const child_end c = h.run(
            argv,
            [&](const std::string &line) {
                output += line + "\n";
                say(line);
            },
            [&]() -> std::string {
                if (o.smoke) {
                    say("fcp_launch: smoke: the start record is not pushed");
                    start_commit = "smoke";
                    return slot::kPushedReply;
                }
                const double t0 = h.clock_s ? h.clock_s() : 0;
                std::string pushed;
                const bool ok = push_with_retries(
                    r.dir, repo, "fcp_launch: " + mode() + " " + name + ", start record", pushed,
                    start_why);
                start_push_s = h.clock_s ? h.clock_s() - t0 : -1;
                if (!ok) {
                    say("fcp_launch: the start record is not pushed, so nothing is timed: the "
                        "attempt is void under (d), the harness's error: " +
                        start_why);
                    return "stop";
                }
                start_commit = pushed;
                say("fcp_launch: start record pushed to " + branch_of(o) + " (" + pushed + ")");
                return slot::kPushedReply;
            },
            watchdog_s());
        const std::string exit_text =
            c.signal != 0 ? "signal " + std::to_string(c.signal) : std::to_string(c.exit);
        if (c.watchdog_fired) {
            say("fcp_launch: the watchdog stopped fcp_slot: no batch ended in " +
                seconds(watchdog_s()) + " s");
        }
        aa::key_values launch{
            {"tool", "fcp_launch"},
            {"mode", o.smoke ? "rehearsal smoke" : mode()},
            {"series", series_in(o)},
            {"branch", o.smoke ? "-" : branch_of(o)},
            {"record_dir", repo},
            {"slot", slot::name_of(o.slot)},
            {"attempt", std::to_string(k)},
            {"n", n != 0 ? std::to_string(n) : "NA"},
            {"following_part", following ? "1" : "0"},
            {"commit", commit.empty() ? "NA (smoke)" : commit},
            {"launcher_sha256", h.launcher_sha256},
            {"fcp_slot", clockdiag::redact_home(slot_path(), h.home)},
            {"handshake_reached", c.ready ? "1" : "0"},
            {"start_pushed", start_commit},
            {"start_push_s", start_push_s >= 0 ? seconds(start_push_s) : "NA"},
            {"fcp_slot_exit", exit_text},
            {"fcp_slot_pid", c.pid > 0 ? std::to_string(c.pid) : "NA"},
            {"watchdog_s", seconds(watchdog_s())},
            {"watchdog", c.watchdog_fired ? "fired" : "no"},
            {"largest_heartbeat_gap_s", c.largest_gap_s >= 0 ? seconds(c.largest_gap_s) : "NA"},
            {"heartbeats", std::to_string(c.beats)},
            {"started_utc", started_utc},
            {"ended_utc", h.utc_now ? h.utc_now() : "NA"}};
        launch.insert(launch.end(), plan.inputs.begin(), plan.inputs.end());
        const aa::key_values end_now = h.read_kv(r.dir + "/end.tsv");
        if (c.ready && c.signal != 0 && c.signal != SIGINT && c.signal != SIGQUIT &&
            !c.watchdog_fired && value_of(end_now, "exit").empty()) {
            // Rule (d): what the system's reports say of a signal that ended fcp_slot.
            say("fcp_launch: fcp_slot ended on signal " + std::to_string(c.signal) +
                " with no end record: rule (d)'s check reads the system's reports");
            rule_d::after_signal e;
            if (h.signal_check) {
                e = h.signal_check(c.pid, c.signal, started_utc);
            }
            e.signal = c.signal;
            e.pid = c.pid;
            const rule_d::verdict v = rule_d::judge_signal(e);
            launch.emplace_back("rule_d", rule_d::name_of(v.what));
            launch.emplace_back("rule_d_why", rule_d::clean(v.why));
            if (!h.write_kv(r.dir + "/" + kRuleDFile, rule_d::lines_of(e, v))) {
                say("fcp_launch: cannot write " + r.dir + "/" + kRuleDFile);
            }
        }
        if (!h.write_kv(r.dir + "/" + kLaunchFile, launch)) {
            say("fcp_launch: cannot write " + r.dir + "/" + kLaunchFile);
        }
        if (!h.write_text(r.dir + "/" + kOutputFile, output)) {
            say("fcp_launch: cannot write " + r.dir + "/" + kOutputFile);
        }
        // An attempt starts at its start record (§3); one that stopped before it is not one.
        r.started = c.ready;
        if (!r.started) {
            r.why = "fcp_slot stopped before its start record (exit " + exit_text +
                    "); its files stay in " + r.dir;
            say("fcp_launch: attempt " + name + " did not start: " + r.why);
            return 1;
        }
        record_dir rd{o.smoke ? "-" : branch_of(o),
                      slot::name_of(o.slot),
                      k,
                      h.read_kv(r.dir + "/start.tsv"),
                      end_now,
                      h.read_kv(r.dir + "/void.tsv"),
                      o.series,
                      launch};
        std::string why;
        if (!judge(rd, r.j, why)) {
            r.j.what = outcome::unresolved;
            r.j.why = why;
        }
        if (o.smoke) {
            r.pushed = true;
        } else {
            std::string pushed;
            if (!push_with_retries(r.dir, repo,
                                   "fcp_launch: " + mode() + " " + name + ", its files", pushed,
                                   why)) {
                say("fcp_launch: the files of attempt " + name +
                    " are not pushed: push them within 24 hours with fcp_launch " +
                    (o.eval ? "--eval" : "--rehearsal --series " + o.series) + " --push-record " +
                    r.dir);
                return 4;
            }
            r.pushed = true;
            say("fcp_launch: the files of attempt " + name + " pushed (" + pushed + ")");
        }
        say("fcp_launch: attempt " + name + ": " + name_of(r.j.what) +
            (r.j.why.empty() ? "" : " (" + r.j.why + ")"));
        if (o.eval && r.j.what == outcome::unresolved) {
            say("fcp_launch: no slot starts until it is settled: fcp_launch --eval --settle " +
                name + " says how");
        }
        if (r.j.what == outcome::stopped || r.j.what == outcome::unresolved) {
            return 3;
        }
        return -1;
    }

    // The rehearsal's report (§2, Rehearsals), once every attempt of the run is pushed.
    void report() const
    {
        if (done.empty()) {
            say("fcp_launch: the run made no attempt");
            return;
        }
        if (o.eval) {
            // Blind (§3): outcomes only. No duration, as it would tell of the plans' speed.
            say("fcp_launch: the run's attempts (their times stay blind, docs/eval.md §3):");
            for (const ran &r : done) {
                say("  " + slot::name_of(o.slot) + "-" + std::to_string(r.attempt) +
                    (r.n != 0 ? " n " + std::to_string(r.n) : "") + ": " +
                    (!r.started  ? "did not start"
                     : !r.pushed ? "its files are not pushed"
                                 : name_of(r.j.what)));
            }
            return;
        }
        say("fcp_launch: the run's attempts (duration, peak memory, largest ledger file, longest "
            "wait for a heartbeat):");
        for (const ran &r : done) {
            const std::string name = slot::name_of(o.slot) + "-" + std::to_string(r.attempt) +
                                     (r.n != 0 ? " n " + std::to_string(r.n) : "");
            if (!r.started || !r.pushed) {
                // Blind (§3): nothing from an attempt is shown before its files are pushed.
                say("  " + name + ": " +
                    (r.started ? "its files are not pushed, so nothing of it is shown"
                               : "did not start"));
                continue;
            }
            const aa::key_values end = h.read_kv(r.dir + "/end.tsv");
            const aa::key_values launch = h.read_kv(r.dir + "/" + kLaunchFile);
            auto shown = [](const std::string &v) { return v.empty() ? std::string("NA") : v; };
            say("  " + name + ": " + name_of(r.j.what) + "; wall_s " +
                shown(value_of(end, "wall_s")) + " (its start push " +
                shown(value_of(launch, "start_push_s")) + " s of it), peak_rss_bytes " +
                shown(value_of(end, "peak_rss_bytes")) + ", largest_ledger_bytes " +
                shown(value_of(end, "largest_ledger_bytes")) + ", largest_heartbeat_gap_s " +
                shown(value_of(launch, "largest_heartbeat_gap_s")));
        }
    }
};

} // namespace

int run_launch(const options &o, const hooks &h)
{
    runner run{o, h, "", {}, {}};
    if (!h.exists(o.records)) {
        run.say("fcp_launch: refusing to start: --records " + o.records + " is not a directory");
        return 2;
    }
    int next = 1;
    std::vector<judged> on_branch;
    if (!o.smoke) {
        std::string why;
        if (!h.checkout(run.commit, why)) {
            run.say("fcp_launch: refusing to start: " + why);
            return 2;
        }
        std::vector<record_dir> records;
        if (o.eval) {
            if (!h.plan_eval || !h.plan_eval(o, run.commit, run.plan, why)) {
                run.say("fcp_launch: refusing to start: " + why);
                return 2;
            }
        } else if (!h.records(records, why)) {
            run.say("fcp_launch: refusing to start: cannot read the records: " + why);
            return 2;
        }
        next = o.eval ? run.plan.next : next_attempt(records);
        const std::string slot_name = slot::name_of(o.slot);
        for (const record_dir &r : records) {
            judged j;
            if (r.series != o.series || r.slot != slot_name) {
                continue;
            }
            if (!judge(r, j, why)) {
                run.say("fcp_launch: refusing to start: " + r.branch + ": " + why);
                return 2;
            }
            on_branch.push_back(j);
        }
        if (o.eval) {
            on_branch = run.plan.on_record;
            run.say("fcp_launch: " + std::to_string(next - 1) + " attempts on record, " +
                    std::to_string(on_branch.size()) + " of them " + slot_name +
                    "'s; the next is " + std::to_string(next));
            run.say("fcp_launch: leave it running: an attempt that a person stops ends " +
                    slot_name + " with no session (docs/prereg.md §3, Attempts)");
        } else {
            run.say("fcp_launch: " + std::to_string(records.size()) +
                    " rehearsal attempts on record, " + std::to_string(on_branch.size()) +
                    " of them " + slot_name + "'s in series " + o.series + "; the next is " +
                    std::to_string(next));
        }
    }

    int stop = -1;
    if (slot::is_part(o.slot)) {
        const part_plan p = plan_parts(o.slot, o.eval ? run.plan.lengths : o.lengths, on_branch);
        if (!p.refusal.empty()) {
            run.say("fcp_launch: refusing to start: " + p.refusal);
            return 2;
        }
        if (o.eval) {
            run.say("fcp_launch: " + std::to_string(p.done.size()) + " of " +
                    std::to_string(run.plan.lengths.size()) + " lengths have their part on record");
        }
        for (const std::uint64_t n : o.eval ? std::vector<std::uint64_t>{} : p.done) {
            run.say("fcp_launch: n " + std::to_string(n) + " has its part on record");
        }
        for (const std::uint64_t n : p.exhausted) {
            run.say("fcp_launch: n " + std::to_string(n) + " has had its " +
                    std::to_string(kMaxAttempts) + " attempts: no B3m or B4 plan there");
        }
        bool following = false;
        int lengths_run = 0;
        for (const auto &[n, before] : p.todo) {
            if (o.parts != 0 && lengths_run++ == o.parts) {
                run.say("fcp_launch: stopping after " + std::to_string(o.parts) +
                        " lengths, as --parts asks");
                break;
            }
            for (int a = before; a < kMaxAttempts && stop < 0; ++a) {
                ran r;
                stop = run.attempt(next, n, following, r);
                run.done.push_back(r);
                if (!r.started) {
                    break;
                }
                ++next;
                following = true;
                if (r.j.what == outcome::valid) {
                    break;
                }
                if (a + 1 == kMaxAttempts) {
                    run.say("fcp_launch: n " + std::to_string(n) + " has had its " +
                            std::to_string(kMaxAttempts) + " attempts: no B3m or B4 plan there");
                }
            }
            if (stop >= 0) {
                break;
            }
        }
    } else {
        const std::string refusal = slot_refusal(o.slot, on_branch);
        if (!refusal.empty()) {
            run.say("fcp_launch: refusing to start: " + refusal);
            return 2;
        }
        ran r;
        stop = run.attempt(next, 0, false, r);
        run.done.push_back(r);
    }
    run.report();
    return stop < 0 ? 0 : stop;
}

int run_push_record(const options &o, const hooks &h)
{
    const std::function<void(const std::string &)> say = [&](const std::string &s) {
        if (h.say) {
            h.say(clockdiag::redact_home(s, h.home));
        }
    };
    const aa::key_values start = h.read_kv(o.push_record + "/start.tsv");
    slot::slot_id s{};
    const std::string attempt_text = value_of(start, "attempt");
    if (start.empty() || !slot::parse_slot(value_of(start, "slot"), s) || attempt_text.empty() ||
        attempt_text.find_first_not_of("0123456789") != std::string::npos ||
        attempt_text.size() > 3) {
        say("fcp_launch: refusing: " + o.push_record +
            " has no start record naming its slot and attempt, so it is not an attempt's (a "
            "failed preflight stays local)");
        return 2;
    }
    const int k = std::atoi(attempt_text.c_str());
    if ((value_of(start, "mode") == "eval") != o.eval) {
        say("fcp_launch: refusing: " + o.push_record + "'s start record is " +
            (o.eval ? "not eval mode's" : "eval mode's: push it with --eval"));
        return 2;
    }
    if (h.running) {
        if (const std::string busy = h.running(start); !busy.empty()) {
            say("fcp_launch: refusing: " + busy);
            return 2;
        }
    }
    options with = o;
    with.slot = s;
    with.slot_set = true;
    const aa::key_values launch = h.read_kv(o.push_record + "/" + kLaunchFile);
    if (!launch.empty()) {
        if (value_of(launch, "mode") != (o.eval ? "eval" : "rehearsal")) {
            say("fcp_launch: refusing: " + o.push_record + " is a " + value_of(launch, "mode") +
                " run's, which this does not push");
            return 2;
        }
        if (value_of(launch, "series") != series_in(o) ||
            value_of(launch, "branch") != branch_of(with)) {
            say("fcp_launch: refusing: " + o.push_record + "'s launch.tsv names series " +
                value_of(launch, "series") + ", not " + series_in(o));
            return 2;
        }
    }
    std::string commit, why;
    if (!h.checkout(commit, why)) {
        say("fcp_launch: refusing: " + why);
        return 2;
    }
    // Read the records again, so that the push builds on the branch as it is now.
    std::vector<record_dir> records;
    if (!h.records(records, why)) {
        say("fcp_launch: refusing: cannot read the records: " + why);
        return 2;
    }
    if (launch.empty()) {
        aa::key_values written{{"tool", "fcp_launch"},
                               {"mode", o.eval ? "eval" : "rehearsal"},
                               {"series", series_in(o)},
                               {"branch", branch_of(with)},
                               {"record_dir", repo_dir_of(with, s, k)},
                               {"slot", slot::name_of(s)},
                               {"attempt", attempt_text},
                               {"pushed_by", "--push-record: the run's launcher did not "
                                             "write this file"},
                               {"ended_utc", h.utc_now ? h.utc_now() : "NA"}};
        if (value_of(h.read_kv(o.push_record + "/end.tsv"), "exit").empty()) {
            // The launcher ended with the attempt: rule (d)'s loss check, from its start on.
            say("fcp_launch: " + o.push_record +
                " has no end record and no launch.tsv: rule (d)'s check reads the system's "
                "reports from its start on");
            const aa::key_values before = h.read_kv(o.push_record + "/" + kRuleDFile);
            rule_d::verdict v;
            if (!before.empty() && rule_d::parse_verdict(value_of(before, "verdict"), v.what)) {
                // An earlier try's check, whose launch.tsv was not written: its verdict stands.
                v.why = value_of(before, "why");
            } else {
                rule_d::after_loss e;
                std::string check_why;
                if (!h.loss_check || !h.loss_check(o.push_record, start, e, check_why)) {
                    say("fcp_launch: refusing: rule (d)'s check cannot be made: " + check_why);
                    return 2;
                }
                v = rule_d::judge_loss(e);
                if (!h.write_kv(o.push_record + "/" + kRuleDFile, rule_d::lines_of(e, v))) {
                    say("fcp_launch: cannot write " + o.push_record + "/" + kRuleDFile);
                    return 4;
                }
            }
            written.emplace_back("rule_d", rule_d::name_of(v.what));
            written.emplace_back("rule_d_why", rule_d::clean(v.why));
            say("fcp_launch: rule (d)'s check: " + rule_d::name_of(v.what) + " (" + v.why + ")");
        }
        if (!h.write_kv(o.push_record + "/" + kLaunchFile, written)) {
            say("fcp_launch: cannot write " + o.push_record + "/" + kLaunchFile);
            return 4;
        }
    }
    std::string pushed;
    if (!push_with_retries(h, say, branch_of(with), o.push_record, repo_dir_of(with, s, k),
                           std::string("fcp_launch: ") + (o.eval ? "eval " : "rehearsal ") +
                               slot::name_of(s) + "-" + attempt_text +
                               ", its files (--push-record)",
                           pushed, why)) {
        say("fcp_launch: the push failed: " + why);
        return 4;
    }
    say("fcp_launch: " + slot::name_of(s) + "-" + attempt_text + " pushed to " + branch_of(with) +
        " (" + pushed + ")");
    return 0;
}

} // namespace fcp::bench::launch
