// Eval mode's view of GitHub (bench/eval_world.hpp).
#include "eval_world.hpp"

#include "lengths.hpp"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace fcp::bench::launch::eval {

namespace {

[[noreturn]] void refuse(const std::string &what)
{
    throw std::invalid_argument(what);
}

bool commit_id(const std::string &s)
{
    return s.size() == 40 && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}

std::string line_of(const std::string &s)
{
    const std::size_t b = s.find_first_not_of(" \t\n"), e = s.find_last_not_of(" \t\n");
    return b == std::string::npos ? "" : s.substr(b, e - b + 1);
}

std::string ref_of(slot::slot_id s)
{
    return std::string("refs/heads/") + kRawPrefix + "/" + slot::name_of(s);
}

std::string local_date(long long t)
{
    const std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
    localtime_r(&tt, &tm);
    char buf[16];
    std::strftime(buf, sizeof buf, "%Y-%m-%d", &tm);
    return buf;
}

std::string padded(std::string s, std::size_t n)
{
    s.resize(std::max(n, s.size() + 1), ' ');
    return s;
}

std::string name_of(progress p)
{
    switch (p) {
    case progress::untouched:
        return "not run";
    case progress::open:
        return "open";
    case progress::blocked:
        return "blocked";
    case progress::session:
        return "session";
    case progress::ended:
        break;
    }
    return "ended";
}

} // namespace

std::vector<push_event> parse_activity(const std::string &text)
{
    std::vector<push_event> out;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream f(line);
        push_event e;
        std::string time, more;
        if (!std::getline(f, e.type, '\t') || !std::getline(f, e.ref, '\t') ||
            !std::getline(f, e.after, '\t') || !std::getline(f, time, '\t') ||
            std::getline(f, more, '\t') || e.type.empty() || e.ref.rfind("refs/", 0) != 0 ||
            !commit_id(e.after) || !rule_d::parse_utc(time, e.time)) {
            refuse("not a line of GitHub's activity list: " + line);
        }
        out.push_back(e);
    }
    return out;
}

std::string rewritten(const std::string &ref, const std::vector<push_event> &events)
{
    int created = 0;
    for (const push_event &e : events) {
        if (e.ref != ref) {
            return "GitHub listed " + e.ref + " for " + ref;
        }
        created += e.type == "branch_creation" ? 1 : 0;
        if ((e.type != "push" && e.type != "branch_creation") || created > 1) {
            return "GitHub's activity list has a " + e.type + " of " + ref + " at " +
                   rule_d::utc_of(e.time) + (created > 1 ? ", its second" : "") +
                   ": a record branch only grows";
        }
    }
    return "";
}

long long
push_time(const std::string &commit, const std::vector<push_event> &events,
          const std::function<bool(const std::string &old, const std::string &of)> &is_ancestor)
{
    long long first = 0;
    for (const push_event &e : events) {
        if ((first == 0 || e.time < first) && (e.after == commit || is_ancestor(commit, e.after))) {
            first = e.time;
        }
    }
    return first;
}

std::string github_repo(const std::string &url)
{
    std::string path;
    for (const std::string prefix :
         {"https://github.com/", "git@github.com:", "ssh://git@github.com/"}) {
        if (url.rfind(prefix, 0) == 0) {
            path = url.substr(prefix.size());
        }
    }
    if (path.size() > 4 && path.substr(path.size() - 4) == ".git") {
        path.resize(path.size() - 4);
    }
    const std::size_t slash = path.find('/');
    const bool ok = slash != std::string::npos && slash > 0 && slash + 1 < path.size() &&
                    path.find('/', slash + 1) == std::string::npos &&
                    path.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                           "0123456789-_./") == std::string::npos;
    return ok ? path : "";
}

long long ended_at(const record_dir &r)
{
    long long t = 0;
    const std::string lost = value_of(r.rule_d, "files_last_written_utc");
    const std::string said = !value_of(r.end, "ended_utc").empty() ? value_of(r.end, "ended_utc")
                             : value_of(r.rule_d, "check") == "launcher lost"
                                 ? lost
                                 : value_of(r.launch, "ended_utc");
    return rule_d::parse_utc(said, t) ? t : 0;
}

std::vector<attempt> attempts_of(const std::vector<record_dir> &records, const world &w,
                                 const std::function<long long(const record_dir &)> &pushed)
{
    std::vector<attempt> out;
    std::set<int> numbers;
    for (const record_dir &r : records) {
        const std::string name = r.slot + "-" + std::to_string(r.attempt);
        attempt a;
        std::string why;
        if (!judge(r, a.result, why)) {
            refuse(r.branch + ": " + why);
        }
        if (value_of(r.start, "mode") != "eval" || value_of(r.start, "slot") != r.slot ||
            value_of(r.start, "attempt") != std::to_string(r.attempt)) {
            refuse(name + "'s start record is not eval mode's of that slot and attempt");
        }
        if (r.branch != std::string(kRawPrefix) + "/" + r.slot) {
            refuse(name + " is on " + r.branch + ", not on its slot's branch");
        }
        if (slot::is_part(a.result.slot)) {
            const std::vector<std::uint64_t> &of =
                a.result.slot == slot::slot_id::e0 ? w.test_a : w.test_b;
            if (std::find(of.begin(), of.end(), a.result.n) == of.end()) {
                refuse(name + "'s length is not one of " + r.slot + "'s");
            }
        }
        if (!numbers.insert(r.attempt).second) {
            refuse("two attempts have the number " + std::to_string(r.attempt));
        }
        a.commit = r.last_commit;
        a.ended = ended_at(r);
        a.pushed = pushed(r);
        out.push_back(a);
    }
    // §3, Terms: attempts are numbered from 1 over all slots. One missing is a lost record.
    if (!numbers.empty() &&
        (*numbers.begin() != 1 || *numbers.rbegin() != static_cast<int>(numbers.size()))) {
        refuse("the attempts on record are not numbered 1 to " + std::to_string(numbers.size()) +
               ": one is missing");
    }
    std::sort(out.begin(), out.end(), [](const attempt &a, const attempt &b) {
        return a.result.attempt < b.result.attempt;
    });
    return out;
}

bool gh_activity(const std::string &repo, const std::string &ref, std::string &out,
                 std::string &why)
{
    const proc_result r =
        run_process({"gh", "api", "--paginate",
                     "repos/" + repo + "/activity?per_page=100&ref=" + ref, "--jq", kActivityJq},
                    {}, "");
    if (!r.spawned || r.exit != 0) {
        why = !r.spawned ? "gh, GitHub's command line, is not there"
                         : "gh cannot read the activity of " + ref + ": " + line_of(r.err);
        return false;
    }
    out = r.out;
    return true;
}

bool read_world(const sources &from, view &out, std::string &why)
{
    out = {};
    git_store g = from.git;
    g.prefix = kRawPrefix;
    g.root = kRawRoot;
    g.by_series = false;
    auto run = [&](const std::vector<std::string> &args, std::string &text) {
        const proc_result r = g.git(args);
        text = r.out;
        if (!r.spawned || r.exit != 0) {
            why = "git " + args[0] + " failed: " + line_of(r.err);
            return false;
        }
        return true;
    };
    try {
        std::string text;
        if (!run({"rev-parse", "--show-toplevel"}, text)) {
            return false;
        }
        g.repo = line_of(text);
        if (!run({"remote", "get-url", g.remote}, text)) {
            return false;
        }
        const std::string repo = from.repo_of(line_of(text));
        if (repo.empty()) {
            why = "the remote " + g.remote + " is not on GitHub"; // its URL may hold a token
            return false;
        }
        if (!run({"ls-remote", "--tags", g.remote}, text)) {
            return false;
        }
        world &w = out.w;
        w.on_github = parse_tags(text);
        // The commits that files are read from.
        for (const auto &[name, commit] :
             {std::pair<std::string, std::string>{"model-v1", w.on_github.model_v1},
              {"eval-v1", w.on_github.eval_v1}}) {
            const std::string local = "refs/fcp/" + g.remote + "/tags/" + name;
            if (commit.empty()) {
                continue;
            }
            if (!run(
                    {"fetch", "--quiet", "--no-tags", g.remote, "+refs/tags/" + name + ":" + local},
                    text) ||
                !run({"rev-parse", "--verify", local + "^{commit}"}, text)) {
                return false;
            }
            if (line_of(text) != commit) {
                why = "the tag " + name + " moved while it was read";
                return false;
            }
        }
        if (!w.on_github.model_v1.empty()) {
            if (!run({"show", w.on_github.model_v1 + ":results/prereg/builds.tsv"}, text)) {
                return false;
            }
            out.builds = parse_builds(text);
        }
        const length_table &t = *from.table;
        for (std::uint64_t n = 1; n <= (std::uint64_t{1} << 20); ++n) {
            const split s = t.of(n);
            if (s == split::test_a) {
                w.test_a.push_back(n);
            } else if (s == split::test_b) {
                w.test_b.push_back(n);
            }
        }
        w.boot = from.boot();
        w.local_date = local_date;

        std::vector<record_dir> records;
        if (!g.records(records, why)) {
            return false;
        }
        std::map<std::string, std::vector<push_event>> events; // by slot
        for (const slot::slot_id s : kOrder) {
            if (!from.activity(repo, ref_of(s), text, why)) {
                return false;
            }
            const std::vector<push_event> e = parse_activity(text);
            why = rewritten(ref_of(s), e);
            if (!why.empty()) {
                return false;
            }
            events[slot::name_of(s)] = e;
        }
        // Which records each pushed commit holds, asked once per push: one question for each pair
        // of attempt and push grew with the square of E0's parts, and the Mac was no longer quiet
        // when fcp_slot looked at its load.
        std::set<std::string> asked;
        for (const record_dir &r : records) {
            asked.insert(r.commit);
        }
        std::map<std::string, std::set<std::string>> held;
        auto ancestor = [&](const std::string &old, const std::string &of) {
            const auto [it, first] = held.try_emplace(of);
            if (first) {
                const proc_result reached = g.git({"rev-list", of, "--"});
                if (reached.exit != 0) {
                    refuse("git rev-list " + of + " failed: " + line_of(reached.err));
                }
                std::stringstream lines(reached.out);
                std::string commit;
                while (std::getline(lines, commit)) {
                    if (asked.count(commit) != 0) {
                        it->second.insert(commit);
                    }
                }
            }
            return it->second.count(old) != 0;
        };
        w.attempts = attempts_of(records, w, [&](const record_dir &r) {
            return push_time(r.commit, events[r.slot], ancestor);
        });
    } catch (const std::invalid_argument &e) {
        why = e.what();
        return false;
    }
    return true;
}

std::vector<std::string> status_lines(const view &v)
{
    std::vector<std::string> out;
    const tags &t = v.w.on_github;
    for (const auto &[name, commit] :
         {std::pair<const char *, const std::string &>{"model-v1", t.model_v1},
          {"eval-v1", t.eval_v1},
          {"analysis-frozen", t.analysis_frozen},
          {"freeze-end", t.freeze_end}}) {
        out.push_back(padded(name, 17) + (commit.empty() ? "not on GitHub" : commit));
    }
    for (const build_row &b : v.builds) {
        out.push_back(padded("build " + std::to_string(b.build), 17) + b.sha256);
    }
    out.push_back("");
    out.push_back(padded("slot", 6) + padded("state", 10) + padded("valid", 7) + padded("void", 6) +
                  padded("other", 7) + "may start");
    for (const slot::slot_id s : kOrder) {
        int valid = 0, voids = 0, other = 0;
        for (const attempt &a : v.w.attempts) {
            if (a.result.slot == s) {
                const outcome o = a.result.what;
                ++(o == outcome::valid                             ? valid
                   : o == outcome::void_d || o == outcome::void_bc ? voids
                                                                   : other);
            }
        }
        const std::string no = start_refusal(s, v.w);
        out.push_back(padded(slot::name_of(s), 6) + padded(name_of(state_of(s, v.w).what), 10) +
                      padded(std::to_string(valid), 7) + padded(std::to_string(voids), 6) +
                      padded(std::to_string(other), 7) + (no.empty() ? "yes" : "no: " + no));
    }
    return out;
}

} // namespace fcp::bench::launch::eval
