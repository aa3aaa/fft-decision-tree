// What eval mode's tests share: a bare repository in a temporary directory that stands in for
// GitHub, with made-up push times, and a whole made-up eval-args.tsv. Nothing here reaches GitHub,
// runs a slot or times anything.
#pragma once

#include "eval_start.hpp"
#include "launch_temp.hpp"

#include <gtest/gtest.h>

#include <functional>
#include <map>
#include <string>
#include <sys/stat.h>
#include <vector>

namespace fcp::bench::launch {

inline long long at(const std::string &utc)
{
    long long t = 0;
    EXPECT_TRUE(rule_d::parse_utc(utc, t)) << utc;
    return t;
}

// The bare repository that stands in for GitHub, the checkout, and the pushes it has seen.
struct stand_in {
    temp_dir t;
    std::string work = t.path + "/work";
    git_store store; // pushes the records, as the launcher will
    eval::sources from;
    std::vector<eval::push_event> seen;

    stand_in()
    {
        EXPECT_EQ(sh("git init -q --bare remote.git && git init -q -b main work", t.path).exit, 0);
        EXPECT_EQ(sh("git config user.name Test && "
                     "git config user.email 1+test@users.noreply.github.com && "
                     "git config commit.gpgsign false && git config tag.gpgsign false && "
                     "echo hello > README && git add README && git commit -q -m first && "
                     "git remote add origin ../remote.git && git push -q origin main",
                     work)
                      .exit,
                  0);
        store.repo = work;
        store.env = kGitEnv;
        store.prefix = kRawPrefix;
        store.root = kRawRoot;
        store.by_series = false;
        store.provenance = FCP_PROVENANCE_SCRIPT;
        from.git.repo = work;
        from.git.env = kGitEnv;
        from.repo_of = [](const std::string &url) {
            return std::string(url == "../remote.git" ? "o/r" : "");
        };
        from.boot = [] { return at("2027-01-01T00:00:00Z"); };
        from.activity = [this](const std::string &repo, const std::string &ref, std::string &out,
                               std::string &) {
            EXPECT_EQ(repo, "o/r");
            out.clear();
            for (const eval::push_event &e : seen) {
                if (e.ref == ref) {
                    out += e.type + "\t" + e.ref + "\t" + e.after + "\t" + rule_d::utc_of(e.time) +
                           "\n";
                }
            }
            return true;
        };
    }
    void tag(const std::string &builds)
    {
        EXPECT_EQ(mkdir((work + "/results").c_str(), 0755), 0);
        EXPECT_EQ(mkdir((work + "/results/prereg").c_str(), 0755), 0);
        write_file(work + "/results/prereg/builds.tsv", builds);
        EXPECT_EQ(sh("git add -A && git commit -q -m freeze && git tag -a model-v1 -m frozen && "
                     "git push -q origin main model-v1",
                     work)
                      .exit,
                  0);
    }
    // An attempt's files in one push by plain git, for a test of what reads them.
    void push_files(const std::string &slot, int k, const std::map<std::string, std::string> &files,
                    long long pushed)
    {
        const std::string branch = "raw/" + slot, rec = t.path + "/rec",
                          dir = std::string(kRawRoot) + "/" + slot + "-" + std::to_string(k);
        ASSERT_EQ(sh("test -d rec || { git init -q rec && cd rec && git config user.name Test && "
                     "git config user.email 1+test@users.noreply.github.com && "
                     "git config commit.gpgsign false && git remote add origin ../remote.git; }",
                     t.path)
                      .exit,
                  0);
        ASSERT_EQ(sh("git checkout -q " + branch + " 2>/dev/null || { git checkout -q --orphan " +
                         branch + " && git rm -rfq --ignore-unmatch .; }; mkdir -p " + dir,
                     rec)
                      .exit,
                  0);
        for (const auto &[file, text] : files) {
            write_file(rec + "/" + dir + "/" + file, text);
        }
        ASSERT_EQ(
            sh("git add -A && git commit -q -m files && git push -q origin " + branch, rec).exit,
            0);
        const std::string commit = sh("git rev-parse HEAD", rec).out.substr(0, 40);
        seen.insert(seen.begin(),
                    {k == 1 ? "branch_creation" : "push", "refs/heads/" + branch, commit, pushed});
    }
    // An S slot's attempt with no more than the rules read.
    void attempt(const std::string &slot, int k, const std::string &ended, long long start_push,
                 long long end_push, const std::string &void_bc = "0")
    {
        const std::string name = slot + "-" + std::to_string(k), dir = t.path + "/" + name;
        ASSERT_EQ(mkdir(dir.c_str(), 0755), 0);
        write_file(dir + "/start.tsv", "key\tvalue\nmode\teval\nslot\t" + slot + "\nattempt\t" +
                                           std::to_string(k) + "\n");
        std::string commit, why;
        std::vector<record_dir> now;
        ASSERT_TRUE(store.checkout(commit, why)) << why;
        ASSERT_TRUE(store.records(now, why)) << why;
        const std::string branch = "raw/" + slot, ref = "refs/heads/" + branch;
        bool made = false;
        for (const eval::push_event &e : seen) {
            made = made || e.ref == ref;
        }
        const std::string in_repo = std::string(kRawRoot) + "/" + name;
        ASSERT_TRUE(store.push(branch, dir, in_repo, "start", commit, why)) << why;
        seen.insert(seen.begin(), {made ? "push" : "branch_creation", ref, commit, start_push});
        write_file(dir + "/end.tsv", "key\tvalue\nexit\t0\nended_utc\t" + ended + "\n");
        write_file(dir + "/void.tsv", "key\tvalue\nvoid_b_or_c\t" + void_bc + "\n");
        ASSERT_TRUE(store.push(branch, dir, in_repo, "files", commit, why)) << why;
        seen.insert(seen.begin(), {"push", ref, commit, end_push});
    }
};

inline const std::string kBuilds = eval::builds_header() + "\nfcp_slot\t1\t" +
                                   std::string(64, '1') + "\tclang 21\t27.3\nfcp_slot\t2\t" +
                                   std::string(64, '2') + "\tclang 21\t27.3\n";

inline bool no_git()
{
    return !run_process({"git", "--version"}, {}, "").spawned;
}

// A whole eval-args.tsv, made up; change(slot, option) may give another row, or none.
inline std::string args_text(const std::function<std::string(const std::string &row)> &change = {})
{
    std::string out = eval::args_header() + "\n";
    for (const slot::slot_id s : eval::kOrder) {
        const std::string name = slot::name_of(s);
        std::vector<std::string> rows{"--watchdog-s\tvalue\t900", "--max-load15\tvalue\t1.5",
                                      "--accuracy\tfile\tresults/prereg/accuracy.txt"};
        for (const std::string fit : {"b2_1", "b2_2", "b2_3", "b1fit_1", "b1fit_2", "b1fit_3"}) {
            rows.push_back("--" + fit + "\tfile\tresults/prereg/" + fit + ".txt");
        }
        if (slot::is_part(s)) {
            rows.insert(rows.end(), {"--vdsp\tvalue\tfft-else-dft", "--time-limit-s\tvalue\t3600"});
        } else {
            rows.push_back(std::string("--list\tfile\tresults/") + (name[0] == 'S' ? "prereg/s.tsv"
                                                                    : name[0] == 'E'
                                                                        ? "eval/e.tsv"
                                                                        : "eval/t.tsv"));
        }
        for (const std::string &row : rows) {
            const std::string line = name + "\t" + row;
            out += change ? change(line) : line + "\n";
        }
    }
    return out;
}

} // namespace fcp::bench::launch
