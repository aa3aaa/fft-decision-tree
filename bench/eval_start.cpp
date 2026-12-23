// What eval mode runs a slot with (bench/eval_start.hpp).
#include "eval_start.hpp"

#include "digest.hpp"
#include "vdsp.hpp"

#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>

namespace fcp::bench::launch::eval {

namespace {

using slot::slot_id;

[[noreturn]] void refuse(const std::string &what)
{
    throw std::invalid_argument(std::string(kArgsFile) + ": " + what);
}

enum class kind { file, number, vdsp };
const std::map<std::string, kind> kOptions{
    {"--list", kind::file},           {"--b2_1", kind::file},
    {"--b2_2", kind::file},           {"--b2_3", kind::file},
    {"--b1fit_1", kind::file},        {"--b1fit_2", kind::file},
    {"--b1fit_3", kind::file},        {"--accuracy", kind::file},
    {"--vdsp", kind::vdsp},           {"--max-load15", kind::number},
    {"--time-limit-s", kind::number}, {"--watchdog-s", kind::number}};

std::set<std::string> required(slot_id s)
{
    std::set<std::string> out{"--b2_1",    "--b2_2",    "--b2_3",     "--b1fit_1",
                              "--b1fit_2", "--b1fit_3", "--accuracy", "--watchdog-s"};
    if (slot::is_part(s)) {
        out.insert({"--vdsp", "--time-limit-s"});
    } else {
        out.insert("--list");
    }
    return out;
}

// A path in the repository under results/, with no step up and nothing a shell or git would read
// as more than a name.
bool path_ok(const std::string &p)
{
    return p.rfind("results/", 0) == 0 && p.back() != '/' && p.find("..") == std::string::npos &&
           p.find("//") == std::string::npos &&
           p.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                               "0123456789-_./") == std::string::npos;
}

bool number_of(const std::string &s, double &x)
{
    char *end = nullptr;
    x = std::strtod(s.c_str(), &end);
    return !s.empty() && s.find_first_not_of("0123456789.") == std::string::npos &&
           end == s.c_str() + s.size() && std::isfinite(x) && x > 0;
}

std::string first_line(const std::string &s)
{
    return s.substr(0, s.find('\n'));
}

bool is_there(const std::string &path)
{
    struct stat st{};
    return lstat(path.c_str(), &st) == 0;
}

} // namespace

std::string args_header()
{
    return "slot\toption\tkind\tvalue";
}

std::vector<slot_arg> parse_args_file(const std::string &text)
{
    std::istringstream in(text);
    std::string line;
    if (text.empty() || text.back() != '\n' || !std::getline(in, line) || line != args_header()) {
        refuse("it does not open with its header, or is cut off");
    }
    std::vector<slot_arg> out;
    std::map<slot_id, std::set<std::string>> have;
    while (std::getline(in, line)) {
        std::istringstream f(line);
        slot_arg a;
        std::string name, what, more;
        if (!std::getline(f, name, '\t') || !std::getline(f, a.option, '\t') ||
            !std::getline(f, what, '\t') || !std::getline(f, a.value, '\t') ||
            std::getline(f, more, '\t') || !slot::parse_slot(name, a.slot)) {
            refuse("not a row of it: " + line);
        }
        const auto o = kOptions.find(a.option);
        if (o == kOptions.end() ||
            (required(a.slot).count(a.option) == 0 && a.option != "--max-load15")) {
            refuse(name + " does not take " + a.option);
        }
        a.file = o->second == kind::file;
        double x = 0;
        const bool ok = a.file                    ? path_ok(a.value)
                        : o->second == kind::vdsp ? a.value == "dft" || a.value == "fft-else-dft"
                                                  : number_of(a.value, x);
        if (what != (a.file ? "file" : "value") || !ok) {
            refuse("not a " + std::string(a.file ? "file" : "value") + " for " + a.option + ": " +
                   line);
        }
        if (a.option == "--watchdog-s" && (x < kMinWatchdogS || x > 86400)) {
            refuse(name + "'s --watchdog-s is not from 120 to 86400");
        }
        if (!have[a.slot].insert(a.option).second) {
            refuse(name + " has " + a.option + " twice");
        }
        out.push_back(a);
    }
    for (const slot_id s : kOrder) {
        for (const std::string &option : required(s)) {
            if (have[s].count(option) == 0) {
                refuse(slot::name_of(s) + " has no " + option);
            }
        }
    }
    return out;
}

namespace {

constexpr const char *kNotOnMain = " is not on main yet";

} // namespace

std::string source_commit(const git_store &g, const world &w, slot_id s, const std::string &path,
                          std::string &why)
{
    const std::string name = slot::name_of(s);
    if (name[0] == 'S' || slot::is_part(s)) {
        return w.on_github.model_v1;
    }
    if (name[0] == 'E') {
        return w.on_github.eval_v1;
    }
    const std::string main = "refs/fcp/" + g.remote + "/main";
    const proc_result f =
        g.git({"fetch", "--quiet", "--no-tags", g.remote, "+refs/heads/main:" + main});
    const proc_result l = g.git({"log", "--first-parent", "--diff-merges=first-parent", "--reverse",
                                 "--format=%H", main, "--", path});
    if (f.exit != 0 || l.exit != 0) {
        why = "git cannot read main's history of " + path;
        return "";
    }
    if (l.out.empty()) {
        why = path + kNotOnMain;
    }
    return first_line(l.out);
}

bool read_args(const git_store &g, const world &w, std::vector<slot_arg> &out, std::string &why)
{
    const proc_result text = g.git({"show", w.on_github.model_v1 + ":" + kArgsFile});
    if (text.exit != 0) {
        why = std::string("model-v1 has no ") + kArgsFile;
        return false;
    }
    try {
        out = parse_args_file(text.out);
    } catch (const std::invalid_argument &e) {
        why = e.what();
        return false;
    }
    return true;
}

bool input_of(const git_store &g, const world &w, const slot_arg &a, std::string &commit,
              std::string &text, std::string &why)
{
    // The plan list has its slot's commit; everything else is model-v1's.
    commit =
        a.option == "--list" ? source_commit(g, w, a.slot, a.value, why) : w.on_github.model_v1;
    if (commit.empty()) {
        return false;
    }
    proc_result b = g.git({"show", commit + ":" + a.value});
    if (b.exit != 0) {
        why = a.value + " is not in the commit " + commit;
        return false;
    }
    text = std::move(b.out);
    return true;
}

std::string choices_refusal(const git_store &g, const world &w, const std::vector<slot_arg> &args,
                            slot_id s, const std::vector<slot::list_row> &list)
{
    if (slot::is_gate(s) || slot::is_part(s)) {
        return "";
    }
    const slot_id p = slot::name_of(s)[0] == 'E' ? slot_id::e0 : slot_id::t0;
    const std::string P = slot::name_of(p);
    const bool early = ended_early(p, w);
    std::map<std::pair<std::uint64_t, std::string>, std::string> chosen; // SHA-256 by (n, role)
    for (const attempt &a : w.attempts) {
        if (early || a.result.slot != p || a.result.what != outcome::valid) {
            continue;
        }
        const std::string file =
            std::string(kRawRoot) + "/" + P + "-" + std::to_string(a.result.attempt) + "/plans.tsv";
        const proc_result text = g.git({"show", a.commit + ":" + file});
        if (text.exit != 0) {
            return file + " is not in the commit " + a.commit;
        }
        std::istringstream in(text.out);
        for (const slot::list_row &r : slot::read_list(in)) {
            chosen[{r.n, r.role}] = r.sha256;
        }
    }
    std::string rule;
    for (const slot_arg &a : args) {
        rule = a.slot == p && a.option == "--vdsp" ? a.value : rule;
    }
    const auto where = [](const std::string &role, std::uint64_t n) {
        return role + " at n " + std::to_string(n);
    };
    for (const slot::list_row &r : list) {
        if (r.role == "vdsp") {
            const bool fft = rule == "fft-else-dft" && vdsp::accepts(r.n, vdsp::entry::fft);
            if (r.tree != (fft ? "vdsp:fft" : "vdsp:dft")) {
                return "the plan list's " + where(r.role, r.n) + " is " + r.tree +
                       ", which is not the entry point of model-v1's rule, " + rule;
            }
        }
        if (r.role != "b3m" && r.role != "b4") {
            continue;
        }
        const auto it = chosen.find({r.n, r.role});
        if (it == chosen.end()) {
            return "the plan list has " + where(r.role, r.n) + ", but " + P +
                   (early ? " ended early, so it gives no plan" : " chose none there");
        }
        if (it->second != r.sha256) {
            return "the plan list's " + where(r.role, r.n) + " is not the plan " + P + " chose";
        }
        chosen.erase(it);
    }
    return chosen.empty() ? ""
                          : "the plan list lacks " +
                                where(chosen.begin()->first.second, chosen.begin()->first.first) +
                                ", which " + P + " chose";
}

std::string list_refusal(const git_store &g, const world &w, slot_id s, const std::string &text)
{
    if (slot::is_gate(s) || slot::is_part(s)) {
        return slot::name_of(s) + " has no list with others' choices: E1 to E3 and T1 to T3 have";
    }
    const slot_id p = slot::name_of(s)[0] == 'E' ? slot_id::e0 : slot_id::t0;
    const progress st = state_of(p, w).what;
    if (st != progress::session && st != progress::ended) {
        return slot::name_of(p) + " has not finished, so its choices are not all there";
    }
    std::vector<slot_arg> args;
    std::string why;
    if (!read_args(g, w, args, why)) {
        return why;
    }
    try {
        std::istringstream in(text);
        why = choices_refusal(g, w, args, s, slot::read_list(in));
    } catch (const std::exception &e) {
        why = e.what();
    }
    if (!why.empty()) {
        return why;
    }
    for (const slot_arg &a : args) {
        if (a.slot != s || a.option != "--list" ||
            (slot::name_of(s)[0] == 'E' && w.on_github.eval_v1.empty())) {
            continue;
        }
        std::string commit, there;
        if (!input_of(g, w, a, commit, there, why)) {
            return why == a.value + kNotOnMain ? "" : why;
        }
        if (there != text) {
            return "GitHub has another " + a.value + " already, in the commit " + commit +
                   ", and that one counts";
        }
    }
    return "";
}

bool write_inputs(const git_store &g, const world &w, slot_id s, const std::vector<slot_arg> &args,
                  const std::string &dir, eval_plan &out, std::string &why)
{
    if (mkdir(dir.c_str(), 0755) != 0) {
        why = "cannot make " + dir + ": " + std::strerror(errno);
        return false;
    }
    for (const slot_arg &a : args) {
        if (a.slot != s) {
            continue;
        }
        if (a.option == "--watchdog-s") {
            out.watchdog_s = std::strtod(a.value.c_str(), nullptr);
            continue;
        }
        std::string value = a.value;
        if (a.file) {
            std::string commit, text;
            if (!input_of(g, w, a, commit, text, why)) {
                return false;
            }
            const std::string option = a.option.substr(2);
            value = dir + "/" + option;
            std::ofstream file(value, std::ios::binary);
            file << text;
            file.close();
            if (!file) {
                why = "cannot write " + value;
                return false;
            }
            const auto *bytes = reinterpret_cast<const std::uint8_t *>(text.data());
            out.inputs.emplace_back("input_" + option,
                                    a.value + " at " + commit + ", SHA-256 " +
                                        sha256_hex(std::span(bytes, text.size())));
        } else {
            out.inputs.emplace_back("input_" + a.option.substr(2), a.value);
        }
        out.args.insert(out.args.end(), {a.option, value});
    }
    return true;
}

std::string launcher_tree(const git_store &g, const world &w, const std::string &commit,
                          std::string &why)
{
    const std::string &tag = w.on_github.model_v1;
    if (commit == tag) {
        return "model-v1";
    }
    const std::string neither = "the launcher runs from model-v1's tree or a fix on post-freeze, "
                                "and the checkout is at " +
                                commit;
    const proc_result there = g.git({"ls-remote", g.remote, "refs/heads/post-freeze"});
    if (there.exit != 0) {
        why = "git ls-remote " + g.remote + " failed";
        return "";
    }
    if (there.out.empty()) {
        why = neither;
        return "";
    }
    const std::string tip = "refs/fcp/" + g.remote + "/post-freeze";
    if (g.git({"fetch", "--quiet", "--no-tags", g.remote, "+refs/heads/post-freeze:" + tip}).exit !=
        0) {
        why = "git fetch of post-freeze failed";
        return "";
    }
    const auto before = [&](const std::string &old, const std::string &of) {
        return g.git({"merge-base", "--is-ancestor", old, of}).exit == 0;
    };
    if (!before(commit, tip) || !before(tag, commit)) {
        why = neither;
        return "";
    }
    if (g.git({"diff", "--quiet", tag, commit, "--", "results/prereg"}).exit != 0) {
        why = "the fix at " + commit + " changes results/prereg, which model-v1 froze (§2)";
        return "";
    }
    return "post-freeze";
}

bool plan_slot(const sources &from, const options &o, const std::string &commit,
               const std::string &fcp_slot_sha256, eval_plan &out, std::string &why)
{
    out = {};
    view v;
    if (!read_world(from, v, why)) {
        return false;
    }
    why = start_refusal(o.slot, v.w);
    if (why.empty()) {
        why = build_refusal(v.builds, o.slot, fcp_slot_sha256);
    }
    const std::string tree = why.empty() ? launcher_tree(from.git, v.w, commit, why) : "";
    if (!why.empty()) {
        return false;
    }
    out.next = static_cast<int>(v.w.attempts.size()) + 1;
    for (const attempt &a : v.w.attempts) {
        if (a.result.slot == o.slot) {
            out.on_record.push_back(a.result);
        }
    }
    if (slot::is_part(o.slot)) {
        out.lengths = o.slot == slot_id::e0 ? v.w.test_a : v.w.test_b;
    }
    // An attempt starts at its start record. One with this number here is not on GitHub, so it was
    // never pushed, and a new one would take its number.
    const std::string k = std::to_string(out.next);
    for (const slot_id s : kOrder) {
        const std::string base = o.records + "/" + slot::name_of(s) + "-" + k;
        for (int t = 1; t <= 99; ++t) {
            const std::string dir = t == 1 ? base : base + "." + std::to_string(t);
            if (is_there(dir + "/start.tsv")) {
                why = dir + " holds an attempt that is not on GitHub: push it first (--eval "
                            "--push-record)";
                return false;
            }
            if (!is_there(dir)) {
                break;
            }
        }
    }
    std::vector<slot_arg> args;
    if (!read_args(from.git, v.w, args, why)) {
        return false;
    }
    for (const slot_arg &a : args) {
        if (a.slot != o.slot || a.option != "--list" || slot::is_gate(o.slot)) {
            continue;
        }
        std::string from_commit, text;
        if (!input_of(from.git, v.w, a, from_commit, text, why)) {
            return false;
        }
        try {
            std::istringstream in(text);
            why = choices_refusal(from.git, v.w, args, o.slot, slot::read_list(in));
        } catch (const std::exception &e) {
            why = a.value + ": " + e.what();
        }
        if (!why.empty()) {
            return false;
        }
    }
    for (int t = 1; t <= 99; ++t) {
        const std::string dir = o.records + "/inputs-" + slot::name_of(o.slot) + "-" + k +
                                (t == 1 ? "" : "." + std::to_string(t));
        if (!is_there(dir)) {
            if (!write_inputs(from.git, v.w, o.slot, args, dir, out, why)) {
                return false;
            }
            out.inputs.insert(out.inputs.begin(), {"launcher_tree", tree});
            return true;
        }
    }
    why = "no free directory for the input files under " + o.records;
    return false;
}

} // namespace fcp::bench::launch::eval
