// The model freeze (bench/freeze.hpp).
#include "freeze.hpp"

#include "audit.hpp"
#include "digest.hpp"
#include "explain.hpp"
#include "gate.hpp"
#include "plan_space.hpp"
#include "rng.hpp"

#include "fcp/planner/tree.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace fcp::bench::freeze {

namespace {

using namespace fcp::bench::launch;
using slot::list_row;
using slot::slot_id;

const std::array<std::string, 6> kFits{"b2_1", "b2_2", "b2_3", "b1fit_1", "b1fit_2", "b1fit_3"};

// The file at path in commit; false when it is not there.
bool show(const git_store &g, const std::string &commit, const std::string &path, std::string &text)
{
    proc_result r = g.git({"show", commit + ":" + path});
    text = std::move(r.out);
    return r.exit == 0;
}

std::string sha_of_text(const std::string &text)
{
    return sha256_hex({reinterpret_cast<const std::uint8_t *>(text.data()), text.size()});
}

bool on_main(const git_store &g, const std::string &commit, std::string &why)
{
    const std::string main = "refs/fcp/" + g.remote + "/main";
    if (g.git({"fetch", "--quiet", "--no-tags", g.remote, "+refs/heads/main:" + main}).exit != 0) {
        why = "git cannot fetch " + g.remote + "'s main";
        return false;
    }
    if (g.git({"merge-base", "--is-ancestor", commit, main}).exit != 0) {
        why = "the checkout's commit is not on " + g.remote + "'s main";
        return false;
    }
    return true;
}

std::vector<std::string> tabs(const std::string &line)
{
    std::vector<std::string> out;
    std::stringstream ss(line);
    std::string f;
    while (std::getline(ss, f, '\t')) {
        out.push_back(f);
    }
    return out;
}

std::vector<slot::accuracy_line> accuracy_of(const git_store &g, const step1 &f)
{
    std::string text;
    if (!show(g, f.commit, f.accuracy, text)) {
        throw std::invalid_argument("the commit has no " + f.accuracy + " yet: step 2 makes it");
    }
    std::istringstream in(text);
    return slot::read_accuracy(in);
}

} // namespace

bool read_step1(git_store &g, step1 &out, std::string &why)
{
    out = {};
    if (!g.checkout(out.commit, why) || !on_main(g, out.commit, why)) {
        return false;
    }
    const std::string file = eval::kArgsFile;
    std::string text;
    if (!show(g, out.commit, file, text)) {
        why = "step 1 of the model freeze (docs/prereg.md section 2) is not done: the commit has "
              "no " +
              file + ", and until it has, no fitted planner runs on a test length";
        return false;
    }
    std::map<std::string, std::string> one; // the options that every slot must share
    try {
        out.args = eval::parse_args_file(text);
    } catch (const std::invalid_argument &e) {
        why = e.what();
        return false;
    }
    for (const eval::slot_arg &a : out.args) {
        const std::string s = slot::name_of(a.slot);
        const bool later = a.option == "--list" && s[0] != 'S';
        const std::string root = later ? "results/eval/" : "results/prereg/";
        if (a.file && a.value.rfind(root, 0) != 0) {
            why = file + ": " + s + "'s " + a.option + " is not under " + root;
            return false;
        }
        if (a.option != "--vdsp" && (!a.file || a.option == "--list")) {
            continue;
        }
        const auto [it, first] = one.emplace(a.option, a.value);
        if (!first && it->second != a.value) {
            why = file + ": " + s + "'s " + a.option + " is " + a.value + ", and another slot's " +
                  it->second;
            return false;
        }
    }
    out.accuracy = one.at("--accuracy");
    if (!slot::parse_vdsp_rule(one.at("--vdsp"), out.vdsp)) {
        why = file + ": no vDSP rule";
        return false;
    }
    for (std::size_t k = 0; k < kFits.size(); ++k) {
        const std::string path = one.at("--" + kFits[k]);
        if (!show(g, out.commit, path, text)) {
            why = "the commit has no " + path;
            return false;
        }
        try {
            std::istringstream in(text);
            (k < 3 ? out.b2[k] : out.b1fit[k - 3]) = planner::model::parse_theta(in);
        } catch (const std::exception &e) {
            why = path + ": " + e.what();
            return false;
        }
        out.fits.push_back(kFits[k] + " theta " + path + " sha256 " + sha_of_text(text));
    }
    return true;
}

slot::list_request request_of(const step1 &f, const length_table &t, slot_id s)
{
    slot::list_request q;
    q.slot = s;
    q.eval = true;
    q.lengths = slot::eval_lengths(t, s);
    for (std::size_t k = 0; k < 3; ++k) {
        q.b2[k] = f.b2[k];
        q.b1fit[k] = f.b1fit[k];
    }
    if (!slot::is_gate(s)) {
        q.audit = planner::audit::kAuditPlans;
        q.vdsp = f.vdsp;
    }
    return q;
}

slot::made_list list_of_record(const git_store &g, const step1 &f, const length_table &t, slot_id s,
                               const std::vector<list_row> &choices)
{
    // What needs no planner comes first.
    const std::vector<slot::accuracy_line> accuracy = accuracy_of(g, f);
    if (slot::is_gate(s) && !choices.empty()) {
        throw std::invalid_argument(slot::name_of(s) + " times neither B3m nor B4");
    }
    slot::made_list m = slot::make_list(t, request_of(f, t, s));
    slot::drop_set drops;
    slot::drop_failures(m, accuracy, drops);
    slot::add_choices(m, choices);
    if (const std::string no = slot::check_list(t, s, slot::mode::eval, m.rows, drops);
        !no.empty()) {
        throw std::logic_error("fcp_slot's check refuses the list: " + no);
    }
    return m;
}

std::string args_text(const limits &l)
{
    std::string out = eval::args_header() + "\n";
    for (const slot_id s : eval::kOrder) {
        const std::string name = slot::name_of(s);
        const auto row = [&](const std::string &option, const char *kind,
                             const std::string &value) {
            out += name + "\t" + option + "\t" + kind + "\t" + value + "\n";
        };
        if (slot::is_part(s)) {
            row("--vdsp", "value", l.vdsp);
            row("--time-limit-s", "value", l.time_limit_s);
        } else {
            row("--list", "file", name[0] == 'S' ? kSList : name[0] == 'E' ? kEList : kTList);
        }
        for (const std::string &fit : kFits) {
            row("--" + fit, "file", std::string(kFitsDir) + "/" + fit + ".txt");
        }
        row("--accuracy", "file", kAccuracyFile);
        if (!l.max_load15.empty()) {
            row("--max-load15", "value", l.max_load15);
        }
        row("--watchdog-s", "value", l.watchdog_s);
    }
    eval::parse_args_file(out);
    return out;
}

std::string builds_text(const std::string &release, const std::string &release_b2)
{
    std::string out = eval::builds_header() + "\n", compiler;
    int build = 0;
    for (const auto &[text, of_preset] :
         {std::pair<const std::string &, std::string>{release, "release"},
          std::pair<const std::string &, std::string>{release_b2, "release-b2"}}) {
        ++build;
        const std::string &preset = of_preset;
        const auto refuse = [&preset](const std::string &what) {
            throw std::invalid_argument("check_builds.sh's output for " + preset + ": " + what);
        };
        std::istringstream in(text);
        std::string line, first;
        if (!std::getline(in, line) || line != "binary\tpreset\tcopy\tsha256\tclang\tsdk") {
            refuse("it does not open with its header");
        }
        std::set<std::string> copies;
        while (std::getline(in, line)) {
            const std::vector<std::string> f = tabs(line);
            if (f.size() != 6 || f[1] != preset || (f[2] != "1" && f[2] != "2")) {
                refuse("not a row of it: " + line);
            }
            if (f[0] != "fcp_slot") {
                continue;
            }
            const std::string with = f[4] + "\t" + f[5];
            compiler = compiler.empty() ? with : compiler;
            if (with != compiler) {
                refuse("another compiler or SDK: " + line);
            }
            first = first.empty() ? f[3] : first;
            if (f[3] != first || !copies.insert(f[2]).second) {
                refuse("fcp_slot's two copies differ, or one is there twice");
            }
        }
        if (copies.size() != 2) {
            refuse("it has not two copies of fcp_slot");
        }
        out += "fcp_slot\t" + std::to_string(build) + "\t" + first + "\t" + compiler + "\n";
    }
    eval::parse_builds(out);
    return out;
}

// ---- The check ----------------------------------------------------------------------------------

namespace {

item accuracy_item(const git_store &g, const step1 &f, const length_table &t)
{
    const std::vector<slot::accuracy_line> file = accuracy_of(g, f);
    const std::vector<slot::named_planner> planners =
        slot::planners_of(request_of(f, t, slot_id::e1));
    std::vector<std::uint64_t> lengths = slot::eval_lengths(t, slot_id::e1);
    const std::vector<std::uint64_t> b = slot::eval_lengths(t, slot_id::t1);
    lengths.insert(lengths.end(), b.begin(), b.end());
    slot::drop_set drops;
    if (const std::string no = slot::accuracy_refusal(lengths, file, {}, planners, drops);
        !no.empty()) {
        return {false, f.accuracy + ": " + no};
    }
    std::size_t none = 0, failed = 0;
    std::string which;
    for (const slot::accuracy_line &a : file) {
        none += a.verdict != "pass" && a.sha256 == "-" ? 1 : 0;
        if (a.verdict != "pass" && a.sha256 != "-") {
            ++failed;
            which += (which.empty() ? ": " : ", ") + a.role + " at " + std::to_string(a.n);
        }
    }
    return {true, f.accuracy + ": " + std::to_string(file.size()) + " lines at " +
                      std::to_string(lengths.size()) + " lengths, the planners' own plans; " +
                      std::to_string(none) + " have no plan, " + std::to_string(failed) +
                      " failed" + which};
}

item s_lists_item(const git_store &g, const step1 &f, const length_table &t)
{
    const std::vector<slot::accuracy_line> file = accuracy_of(g, f);
    std::string said;
    for (const eval::slot_arg &a : f.args) {
        if (!slot::is_gate(a.slot) || a.option != "--list") {
            continue;
        }
        std::string text;
        if (!show(g, f.commit, a.value, text)) {
            return {false, "the commit has no " + a.value + " (" + slot::name_of(a.slot) + ")"};
        }
        std::istringstream in(text);
        slot::made_list m;
        m.rows = slot::read_list(in);
        const std::size_t lines = m.rows.size();
        slot::drop_set drops;
        slot::drop_failures(m, file, drops);
        std::string no = slot::check_list(t, a.slot, slot::mode::eval, m.rows, drops);
        if (no.empty() && m.rows.size() != lines) {
            no = "it lists a plan that failed the accuracy check";
        }
        if (!no.empty()) {
            return {false, a.value + " (" + slot::name_of(a.slot) + "): " + no};
        }
        said += (said.empty() ? "" : ", ") + slot::name_of(a.slot) + " " + a.value + " (" +
                std::to_string(lines) + " lines)";
    }
    return {true, "plan lists: " + said};
}

item builds_item(const git_store &g, const step1 &f)
{
    std::string text;
    if (!show(g, f.commit, kBuildsFile, text)) {
        return {false, std::string("the commit has no ") + kBuildsFile + " yet: step 3 makes it"};
    }
    const std::vector<eval::build_row> b = eval::parse_builds(text);
    return {b[0].clang == b[1].clang && b[0].sdk == b[1].sdk,
            std::string(kBuildsFile) + ": " + b[0].clang + ", SDK " + b[0].sdk +
                (b[0].clang == b[1].clang && b[0].sdk == b[1].sdk ? "" : "; the builds differ")};
}

// The audit sample as fcp_audit writes it, against a fresh one.
item audit_item(const git_store &g, const step1 &f, const length_table &t)
{
    planner::space::plan_space space;
    std::size_t plans = 0;
    for (const auto &[path, s] :
         {std::pair{kAuditA, slot_id::e1}, std::pair{kAuditB, slot_id::t1}}) {
        std::string text;
        if (!show(g, f.commit, path, text)) {
            return {false, std::string("the commit has no ") + path + " (fcp_audit --set)"};
        }
        std::set<std::string> want, have;
        for (const std::uint64_t n : slot::eval_lengths(t, s)) {
            ref::SplitMix64 r(planner::audit::kAuditSeed);
            for (const planner::audit::audit_plan &p :
                 planner::audit::audit_sample(space, n, false, [&r] { return r.next(); })) {
                want.insert(std::to_string(n) + "\t" + std::to_string(p.place) + "\t" +
                            planner::to_text(p.t));
            }
        }
        std::istringstream in(text);
        std::string line;
        std::getline(in, line);
        std::size_t lines = 0;
        while (std::getline(in, line)) {
            const std::vector<std::string> c = tabs(line);
            ++lines;
            if (c.size() == 6) {
                have.insert(c[0] + "\t" + c[1] + "\t" + c[5]);
            }
        }
        if (have != want || lines != want.size()) {
            return {false, std::string(path) + " is not the audit sample"};
        }
        plans += lines;
    }
    return {true, "the audit sample: " + std::to_string(plans) + " plans"};
}

item null_item(const git_store &g, const step1 &f)
{
    std::string text;
    if (!show(g, f.commit, kNullTimes, text)) {
        return {false, std::string("the commit has no ") + kNullTimes +
                           " (the null control, docs/gate.md section 6)"};
    }
    std::istringstream in(text);
    const analysis::gate_set set = analysis::gate_set_of(analysis::parse_times(in));
    const int passed = set.rows.empty() ? 0 : analysis::gate(set.rows).conditions;
    return {!set.rows.empty() && passed == 0, "the null control: " + std::to_string(passed) +
                                                  " of 9 conditions pass over " +
                                                  std::to_string(set.rows.size()) + " lengths"};
}

// §2, Rehearsals: an S slot, E1, and E0 at the three largest train lengths of three classes.
item rehearsals_item(const git_store &g, const step1 &f, const length_table &t)
{
    git_store own = g; // the commit's own records: no branch has this prefix
    own.prefix = "no-branch";
    own.root = kRehearsalRoot;
    own.by_series = true;
    own.head = f.commit;
    std::vector<record_dir> records;
    std::string why;
    if (!own.records(records, why)) {
        return {false, "the rehearsals: " + why};
    }
    std::set<std::uint64_t> left;
    for (const char *cls : {"prime_smooth", "prime_rough", "large_pf"}) {
        int k = 0;
        for (std::uint64_t n = slot::kMaxListedN; n > 0 && k < 3; --n) {
            if (t.of(n) == split::train && slot::class_of(n) == cls) {
                left.insert(n);
                ++k;
            }
        }
    }
    bool s = false, e1 = false;
    for (const record_dir &r : records) {
        judged j;
        if (!judge(r, j, why) || j.what != outcome::valid || r.series.rfind("null", 0) == 0) {
            continue;
        }
        s = s || slot::is_gate(j.slot);
        e1 = e1 || j.slot == slot_id::e1;
        if (j.slot == slot_id::e0) {
            left.erase(j.n);
        }
    }
    std::string missing = s ? "" : " S1";
    missing += e1 ? "" : " E1";
    for (const std::uint64_t n : left) {
        missing += " E0:" + std::to_string(n);
    }
    return {missing.empty(), missing.empty() ? "the rehearsals: an S slot, E0 and E1"
                                             : "no valid rehearsal in the commit of" + missing};
}

item tag_item(const git_store &g)
{
    const proc_result r = g.git({"ls-remote", "--tags", g.remote});
    if (r.exit != 0) {
        return {false, "git cannot list " + g.remote + "'s tags"};
    }
    const std::string at = eval::parse_tags(r.out).model_v1;
    return {at.empty(), at.empty() ? "no model-v1 tag yet" : "model-v1 is already on " + at};
}

} // namespace

std::vector<item> check_freeze(git_store &g, const length_table &t,
                               const std::function<void(const item &)> &say)
{
    std::vector<item> out;
    const auto known = [&](item i) {
        if (say) {
            say(i);
        }
        out.push_back(std::move(i));
    };
    step1 f;
    std::string why;
    if (!read_step1(g, f, why)) {
        known({false, why});
        return out;
    }
    known({true, "step 1: " + std::string(eval::kArgsFile) + " and the six fits, in " + f.commit +
                     ", which is on main"});
    const auto add = [&known](const std::string &name, const std::function<item()> &of) {
        try {
            known(of());
        } catch (const std::exception &e) {
            known({false, name + ": " + e.what()});
        }
    };
    add("plan lists", [&] { return s_lists_item(g, f, t); });
    add("audit sample", [&] { return audit_item(g, f, t); });
    add("builds", [&] { return builds_item(g, f); });
    add("null control", [&] { return null_item(g, f); });
    add("rehearsals", [&] { return rehearsals_item(g, f, t); });
    add("tag", [&] { return tag_item(g); });
    add("accuracy", [&] { return accuracy_item(g, f, t); });
    return out;
}

} // namespace fcp::bench::freeze
