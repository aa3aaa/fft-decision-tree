// Eval mode's view of GitHub (bench/eval_world.hpp): its activity list, the records' checks, and
// the whole of it read from a bare repository in a temporary directory that stands in for GitHub,
// with made-up push times. Nothing here reaches GitHub, runs a slot or times anything. E0's parts
// name test lengths only as labels of made-up records.
#include "eval_world.hpp"
#include "launch_temp.hpp"
#include "lengths.hpp"

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <utility>
#include <vector>

namespace {

using namespace fcp::bench;
using namespace fcp::bench::launch;
using eval::push_event;
using slot::slot_id;

const std::string kA(40, 'a'), kB(40, 'b'), kC(40, 'c');
const std::string kRef = "refs/heads/raw/S1";

long long at(const std::string &utc)
{
    long long t = 0;
    EXPECT_TRUE(rule_d::parse_utc(utc, t)) << utc;
    return t;
}

void refused(const std::string &got, const std::string &want)
{
    EXPECT_NE(got.find(want), std::string::npos) << "wanted: " << want << "\ngot: " << got;
}

template <class F> std::string thrown(F &&f)
{
    try {
        f();
    } catch (const std::invalid_argument &e) {
        return e.what();
    }
    return "(nothing thrown)";
}

TEST(EvalWorld, ReadsGitHubsActivityList)
{
    const std::vector<push_event> e = eval::parse_activity(
        "push\t" + kRef + "\t" + kB + "\t2027-01-02T03:04:05Z\nbranch_creation\t" + kRef + "\t" +
        kA + "\t2027-01-01T00:00:00Z\n");
    ASSERT_EQ(e.size(), 2u);
    EXPECT_EQ(e[0].type, "push");
    EXPECT_EQ(e[0].ref, kRef);
    EXPECT_EQ(e[0].after, kB);
    EXPECT_EQ(e[0].time, at("2027-01-02T03:04:05Z"));
    EXPECT_TRUE(eval::parse_activity("").empty());
    for (const std::string &bad :
         {std::string("{\"message\":\"Not Found\"}\n"), "push\t" + kRef + "\t" + kB + "\n",
          "push\t" + kRef + "\t" + kB + "\tyesterday\n",
          "push\t" + kRef + "\t" + kB.substr(1) + "\t2027-01-02T03:04:05Z\n",
          "push\traw/S1\t" + kB + "\t2027-01-02T03:04:05Z\n",
          "push\t" + kRef + "\t" + kB + "\t2027-01-02T03:04:05Z\tmore\n"}) {
        EXPECT_THROW(eval::parse_activity(bad), std::invalid_argument) << bad;
    }
}

TEST(EvalWorld, ARecordBranchOnlyGrows)
{
    const push_event made{"branch_creation", kRef, kA, 10}, pushed{"push", kRef, kB, 20};
    EXPECT_EQ(eval::rewritten(kRef, {}), "");
    EXPECT_EQ(eval::rewritten(kRef, {pushed, made}), "");
    for (const std::string type : {"force_push", "branch_deletion", "pr_merge", "new_kind"}) {
        refused(eval::rewritten(kRef, {{type, kRef, kC, 30}, pushed, made}), "has a " + type);
    }
    refused(eval::rewritten(kRef, {made, pushed, made}), "its second");
    refused(eval::rewritten(kRef, {{"push", "refs/heads/raw/S2", kB, 20}}), "raw/S2");
}

TEST(EvalWorld, TheFirstPushThatBroughtACommitIsItsPushTime)
{
    // A push of kC brought kB with it; a later one is not when GitHub received it.
    const auto line = [](const std::string &old, const std::string &of) { return old < of; };
    const std::vector<push_event> e{
        {"push", kRef, kC, 40}, {"push", kRef, kC, 30}, {"branch_creation", kRef, kA, 10}};
    EXPECT_EQ(eval::push_time(kA, e, line), 10);
    EXPECT_EQ(eval::push_time(kB, e, line), 30);
    EXPECT_EQ(eval::push_time(kC, e, line), 30);
    EXPECT_EQ(eval::push_time(std::string(40, 'd'), e, line), 0);
    EXPECT_EQ(eval::push_time(kA, {}, line), 0);
}

TEST(EvalWorld, TheRepositoryOfARemotesUrl)
{
    for (const std::string url : {"https://github.com/o-1/r.x", "https://github.com/o-1/r.x.git",
                                  "git@github.com:o-1/r.x.git", "ssh://git@github.com/o-1/r.x"}) {
        EXPECT_EQ(eval::github_repo(url), "o-1/r.x") << url;
    }
    for (const std::string url :
         {"", "../remote.git", "https://example.com/o/r", "https://github.com/o",
          "https://github.com/o/r/s", "https://github.com//r", "https://github.com/o/",
          "https://github.com/o/r?x=1", "https://github.com.example.com/o/r"}) {
        EXPECT_EQ(eval::github_repo(url), "") << url;
    }
}

TEST(EvalWorld, WhenAnAttemptEnded)
{
    const std::string one = "2027-01-01T01:00:00Z", two = "2027-01-01T02:00:00Z",
                      three = "2027-01-01T03:00:00Z";
    record_dir r;
    EXPECT_EQ(eval::ended_at(r), 0);
    r.launch = {{"ended_utc", three}};
    EXPECT_EQ(eval::ended_at(r), at(three));
    // Rule (d)'s check of a signal leaves the launcher's time. One of a lost launcher does not:
    // its launch.tsv was written when a person pushed the files.
    r.rule_d = {{"check", "signal"}, {"files_last_written_utc", two}};
    EXPECT_EQ(eval::ended_at(r), at(three));
    r.rule_d = {{"check", "launcher lost"}, {"files_last_written_utc", two}};
    EXPECT_EQ(eval::ended_at(r), at(two));
    r.rule_d = {{"check", "launcher lost"}, {"files_last_written_utc", "NA"}};
    EXPECT_EQ(eval::ended_at(r), 0);
    r.end = {{"ended_utc", one}};
    EXPECT_EQ(eval::ended_at(r), at(one));
}

record_dir record(const std::string &slot, int k, const std::string &n = "")
{
    record_dir r;
    r.branch = "raw/" + slot;
    r.slot = slot;
    r.attempt = k;
    r.start = {{"mode", "eval"}, {"slot", slot}, {"attempt", std::to_string(k)}};
    r.end = {{"exit", "0"}, {"ended_utc", "2027-01-01T01:00:00Z"}};
    r.voids = {{"void_b_or_c", "0"}};
    if (!n.empty()) {
        r.start.emplace_back("n", n);
        r.end.emplace_back("done", "1");
    }
    return r;
}

TEST(EvalWorld, RefusesRecordsThatCannotAllBeItsOwn)
{
    eval::world w;
    w.test_a = {100};
    w.test_b = {200};
    const auto when = [](const record_dir &) { return 7LL; };
    const auto why = [&](const std::vector<record_dir> &rs) {
        return thrown([&] { eval::attempts_of(rs, w, when); });
    };
    const std::vector<eval::attempt> a = eval::attempts_of(
        {record("T0", 3, "200"), record("S1", 1), record("E0", 2, "100")}, w, when);
    ASSERT_EQ(a.size(), 3u);
    for (int k = 1; k <= 3; ++k) {
        EXPECT_EQ(a[static_cast<std::size_t>(k - 1)].result.attempt, k);
    }
    EXPECT_EQ(a[1].result.n, 100u);
    EXPECT_EQ(a[0].ended, at("2027-01-01T01:00:00Z"));
    EXPECT_EQ(a[0].pushed, 7);
    EXPECT_TRUE(eval::attempts_of({}, w, when).empty());

    refused(why({record("E0", 1, "200")}), "length is not one of E0's");
    refused(why({record("T0", 1, "100")}), "length is not one of T0's");
    refused(why({record("E0", 1)}), "length is not one of E0's");
    refused(why({record("S1", 1), record("S2", 1)}), "two attempts have the number 1");
    refused(why({record("S1", 2)}), "one is missing");
    refused(why({record("S1", 1), record("S1", 3)}), "one is missing");
    refused(why({record("S1", 0), record("S1", 2)}), "one is missing");
    record_dir r = record("S1", 1);
    r.branch = "raw/S2";
    refused(why({r}), "not on its slot's branch");
    r = record("S1", 1);
    r.start.clear();
    refused(why({r}), "no start record");
    for (const auto &[i, value] :
         {std::pair<std::size_t, std::string>{0, "rehearsal"}, {1, "S2"}, {2, "2"}}) {
        r = record("S1", 1);
        r.start[i].second = value;
        refused(why({r}), "not eval mode's of that slot and attempt");
    }
}

// The bare repository that stands in for GitHub, the checkout, and the pushes it has seen.
struct stand_in {
    temp_dir t;
    std::string work = t.path + "/work";
    git_store store; // pushes the records, as the launcher will
    eval::sources from;
    std::vector<push_event> seen;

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
            for (const push_event &e : seen) {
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
    // An S slot's attempt, its start record pushed and then its files, at these times.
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
        for (const push_event &e : seen) {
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

const std::string kBuilds = eval::builds_header() + "\nfcp_slot\t1\t" + std::string(64, '1') +
                            "\tclang 21\t27.3\nfcp_slot\t2\t" + std::string(64, '2') +
                            "\tclang 21\t27.3\n";

bool no_git()
{
    return !run_process({"git", "--version"}, {}, "").spawned;
}

TEST(EvalWorld, ReadsTheWholeOfItFromTheRemote)
{
    if (no_git()) {
        GTEST_SKIP() << "no git";
    }
    stand_in g;
    eval::view v;
    std::string why;
    // Before the freeze: no tag, no builds, no attempt.
    ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
    EXPECT_TRUE(v.builds.empty());
    EXPECT_TRUE(v.w.attempts.empty());
    EXPECT_EQ(v.w.test_a.size(), length_table::builtin().count(split::test_a));
    EXPECT_EQ(v.w.test_b.size(), length_table::builtin().count(split::test_b));
    refused(eval::start_refusal(slot_id::s1, v.w), "model-v1 is not on GitHub");

    // A tag on the Mac alone does not count.
    ASSERT_EQ(sh("git tag eval-v1", g.work).exit, 0);
    g.tag(kBuilds);
    const std::string frozen = sh("git rev-parse HEAD", g.work).out.substr(0, 40);
    ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
    EXPECT_EQ(v.w.on_github.model_v1, frozen);
    EXPECT_EQ(v.w.on_github.eval_v1, "");
    ASSERT_EQ(v.builds.size(), 2u);
    EXPECT_EQ(eval::build_refusal(v.builds, slot_id::s2, std::string(64, '2')), "");
    EXPECT_EQ(eval::start_refusal(slot_id::s1, v.w), "");

    // S1 is void and runs again; the second attempt is valid.
    const long long day1 = at("2027-01-01T10:00:00Z");
    g.attempt("S1", 1, "2027-01-01T11:00:00Z", day1, day1 + 4000, "1");
    ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
    EXPECT_EQ(eval::state_of(slot_id::s1, v.w).what, eval::progress::open);
    g.attempt("S1", 2, "2027-01-01T15:00:00Z", day1 + 14400, day1 + 18100);
    ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
    ASSERT_EQ(v.w.attempts.size(), 2u);
    EXPECT_EQ(v.w.attempts[0].result.what, outcome::void_bc);
    EXPECT_EQ(v.w.attempts[0].ended, at("2027-01-01T11:00:00Z"));
    EXPECT_EQ(v.w.attempts[0].pushed, day1 + 4000); // its files' push, not its start record's
    EXPECT_EQ(v.w.attempts[1].result.what, outcome::valid);
    EXPECT_EQ(v.w.attempts[1].pushed, day1 + 18100);
    refused(eval::start_refusal(slot_id::s1, v.w), "has its session");
    EXPECT_EQ(eval::start_refusal(slot_id::s2, v.w), "");

    // The builds are the tag's, whatever the checkout and main hold later.
    write_file(g.work + "/results/prereg/builds.tsv", "changed\n");
    ASSERT_EQ(sh("git commit -qam later && git push -q origin main", g.work).exit, 0);
    ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
    EXPECT_EQ(v.builds.size(), 2u);
    EXPECT_EQ(v.w.on_github.model_v1, frozen);

    const std::vector<std::string> lines = eval::status_lines(v);
    ASSERT_EQ(lines.size(), 4u + 2u + 2u + eval::kOrder.size());
    EXPECT_EQ(lines[0], "model-v1         " + frozen);
    EXPECT_EQ(lines[1], "eval-v1          not on GitHub");
    EXPECT_EQ(lines[8], "S1    session   1      1     0      no: S1 has its session");
    EXPECT_EQ(lines[9], "S2    not run   0      0     0      yes");
    // The checkout is as it was.
    EXPECT_EQ(sh("git status --porcelain", g.work).out, "");
}

TEST(EvalWorld, ALostAttemptEndedWhenItsFilesWereLastWritten)
{
    if (no_git()) {
        GTEST_SKIP() << "no git";
    }
    stand_in g;
    g.tag(kBuilds);
    const std::string dir = g.t.path + "/S1-1";
    ASSERT_EQ(mkdir(dir.c_str(), 0755), 0);
    write_file(dir + "/start.tsv", "key\tvalue\nmode\teval\nslot\tS1\nattempt\t1\n");
    write_file(dir + "/launch.tsv", "key\tvalue\nended_utc\t2027-01-03T12:00:00Z\n");
    write_file(dir + "/rule-d.tsv", "key\tvalue\ncheck\tlauncher lost\n"
                                    "files_last_written_utc\t2027-01-01T11:00:00Z\n");
    std::string commit, why;
    std::vector<record_dir> none;
    ASSERT_TRUE(g.store.checkout(commit, why)) << why;
    ASSERT_TRUE(g.store.records(none, why)) << why;
    ASSERT_TRUE(g.store.push("raw/S1", dir, "results/raw/S1-1", "files", commit, why)) << why;
    g.seen = {{"branch_creation", kRef, commit, at("2027-01-03T12:00:05Z")}};
    eval::view v;
    ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
    ASSERT_EQ(v.w.attempts.size(), 1u);
    EXPECT_EQ(v.w.attempts[0].ended, at("2027-01-01T11:00:00Z"));
    EXPECT_TRUE(eval::late(v.w.attempts[0]));
}

TEST(EvalWorld, SaysWhatItCannotRead)
{
    if (no_git()) {
        GTEST_SKIP() << "no git";
    }
    stand_in g;
    eval::view v;
    std::string why;
    const auto refuses = [&](const eval::sources &from, const std::string &want) {
        why.clear();
        EXPECT_FALSE(eval::read_world(from, v, why)) << want;
        refused(why, want);
    };
    g.tag(kBuilds);
    const long long day1 = at("2027-01-01T10:00:00Z");
    g.attempt("S1", 1, "2027-01-01T11:00:00Z", day1, day1 + 4000);
    ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;

    eval::sources bad = g.from;
    bad.repo_of = eval::github_repo;
    refuses(bad, "is not on GitHub");
    EXPECT_EQ(why.find("remote.git"), std::string::npos); // a URL may hold a token
    bad = g.from;
    bad.activity = [](const std::string &, const std::string &, std::string &, std::string &w) {
        w = "gh is not there";
        return false;
    };
    refuses(bad, "gh is not there");
    bad = g.from;
    bad.git.remote = "other";
    refuses(bad, "git remote failed");

    // A push GitHub has not listed leaves the push time unknown, so S1 is blocked, not late.
    const std::vector<push_event> seen = g.seen;
    g.seen.erase(g.seen.begin());
    ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
    EXPECT_EQ(eval::state_of(slot_id::s1, v.w).what, eval::progress::blocked);
    // A rewritten branch, and a deleted one whose records are gone.
    g.seen = seen;
    g.seen.insert(g.seen.begin(), {"force_push", kRef, seen[0].after, day1 + 9000});
    refuses(g.from, "force_push");
    g.seen = seen;
    ASSERT_EQ(sh("git push -q origin --delete raw/S1", g.work).exit, 0);
    g.seen.insert(g.seen.begin(), {"branch_deletion", kRef, std::string(40, '0'), day1 + 9000});
    refuses(g.from, "branch_deletion");
}

TEST(EvalWorld, RefusesAFreezeWithoutItsBuilds)
{
    if (no_git()) {
        GTEST_SKIP() << "no git";
    }
    eval::view v;
    std::string why;
    {
        stand_in g;
        g.tag(eval::builds_header() + "\n");
        EXPECT_FALSE(eval::read_world(g.from, v, why));
        refused(why, "builds 1 and 2");
    }
    stand_in g;
    ASSERT_EQ(sh("git tag model-v1 && git push -q origin model-v1", g.work).exit, 0);
    EXPECT_FALSE(eval::read_world(g.from, v, why));
    refused(why, "git show failed");
}

} // namespace
