// Eval mode's view of GitHub (bench/eval_world.hpp) and what it runs a slot with
// (bench/eval_start.hpp): GitHub's activity list, the records' checks, the file of options, and
// the whole of it read from a bare repository in a temporary directory that stands in for GitHub,
// with made-up push times. Nothing here reaches GitHub, runs a slot or times anything. E0's parts
// name test lengths only as labels of made-up records.
#include "digest.hpp"
#include "eval_stand_in.hpp"
#include "eval_start.hpp"
#include "lengths.hpp"
#include "settle.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <functional>
#include <iterator>
#include <regex>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using namespace fcp::bench;
using namespace fcp::bench::launch;
using eval::push_event;
using slot::slot_id;

const std::string kA(40, 'a'), kB(40, 'b'), kC(40, 'c');
const std::string kRef = "refs/heads/raw/S1";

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

TEST(EvalWorld, AsksGitOncePerPushNotOncePerPair)
{
    if (no_git()) {
        GTEST_SKIP() << "no git";
    }
    stand_in g;
    g.tag(kBuilds);
    const long long day1 = at("2027-01-01T10:00:00Z");
    constexpr int kAttempts = 6;
    for (int k = 1; k <= kAttempts; ++k) {
        g.attempt("S1", k, "2027-01-01T11:00:00Z", day1 + 100 * k, day1 + 100 * k + 50, "1");
    }
    const std::string trace = g.t.path + "/trace";
    g.from.git.env.emplace_back("GIT_TRACE", trace);
    eval::view v;
    std::string why;
    ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
    // Each attempt's files still came with their own push, the second of its two.
    ASSERT_EQ(v.w.attempts.size(), static_cast<std::size_t>(kAttempts));
    for (int k = 1; k <= kAttempts; ++k) {
        EXPECT_EQ(v.w.attempts[static_cast<std::size_t>(k - 1)].pushed, day1 + 100 * k + 50) << k;
    }
    // Two pushes an attempt, and one question for each of them: 12, not 6 x 12. (git fetch asks
    // rev-list something of its own, which names no commit.)
    std::ifstream calls(trace);
    const std::regex question("git (-C [^ ]+ )?(rev-list [0-9a-f]{40}|merge-base) ");
    std::string line;
    int about_pushes = 0;
    while (std::getline(calls, line)) {
        about_pushes += std::regex_search(line, question) ? 1 : 0;
    }
    EXPECT_GT(about_pushes, 0);
    EXPECT_LE(about_pushes, 2 * kAttempts);
}

TEST(EvalWorld, DatesAPushByTheFirstOneThatHoldsTheFiles)
{
    if (no_git()) {
        GTEST_SKIP() << "no git";
    }
    stand_in g;
    g.tag(kBuilds);
    const long long day1 = at("2027-01-01T10:00:00Z");
    for (int k = 1; k <= 3; ++k) {
        g.attempt("S1", k, "2027-01-01T11:00:00Z", day1 + 1000 * k, day1 + 1000 * k + 50, "1");
    }
    eval::view v;
    std::string why;
    ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
    ASSERT_EQ(v.w.attempts.size(), 3u);
    const std::vector<push_event> seen = g.seen;
    const auto without = [&](const std::string &commit) {
        g.seen = seen;
        const auto gone = std::remove_if(g.seen.begin(), g.seen.end(),
                                         [&](const push_event &e) { return e.after == commit; });
        EXPECT_EQ(g.seen.end() - gone, 1);
        g.seen.erase(gone, g.seen.end());
        ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
        ASSERT_EQ(v.w.attempts.size(), 3u);
    };
    // With no push that ended at the second attempt's files, the next push brought them: the third
    // attempt's start record. The others keep their own.
    without(v.w.attempts[1].commit);
    EXPECT_EQ(v.w.attempts[0].pushed, day1 + 1050);
    EXPECT_EQ(v.w.attempts[1].pushed, day1 + 3000);
    EXPECT_EQ(v.w.attempts[2].pushed, day1 + 3050);
    // No push holds the last one's files.
    without(v.w.attempts[2].commit);
    EXPECT_EQ(v.w.attempts[1].pushed, day1 + 2050);
    EXPECT_EQ(v.w.attempts[2].pushed, 0);
    // A push that git cannot read stops the command: it is not taken to hold nothing.
    g.seen = seen;
    g.seen.insert(g.seen.begin(), {"push", kRef, kA, day1 + 9000});
    EXPECT_FALSE(eval::read_world(g.from, v, why));
    refused(why, "git rev-list " + std::string(kA) + " failed");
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

TEST(EvalWorld, ASettledAttemptIsNotALatePush)
{
    if (no_git()) {
        GTEST_SKIP() << "no git";
    }
    stand_in g;
    g.tag(kBuilds);
    // S1-1 lost its power, and its files were pushed an hour later: nothing may start.
    const std::string dir = g.t.path + "/S1-1", there = "results/raw/S1-1";
    ASSERT_EQ(mkdir(dir.c_str(), 0755), 0);
    write_file(dir + "/start.tsv", "key\tvalue\nmode\teval\nslot\tS1\nattempt\t1\n");
    write_file(dir + "/launch.tsv", "key\tvalue\nended_utc\t2027-01-01T12:00:00Z\n"
                                    "rule_d\tunresolved\nrule_d_why\tthe Mac stopped\n");
    write_file(dir + "/rule-d.tsv", "key\tvalue\ncheck\tlauncher lost\n"
                                    "files_last_written_utc\t2027-01-01T11:00:00Z\n");
    std::string files, why;
    std::vector<record_dir> on_record;
    ASSERT_TRUE(g.store.checkout(files, why)) << why;
    ASSERT_TRUE(g.store.records(on_record, why)) << why;
    ASSERT_TRUE(g.store.push("raw/S1", dir, there, "files", files, why)) << why;
    const long long pushed = at("2027-01-01T12:00:05Z"), later = pushed + 3 * 86400;
    g.seen = {{"branch_creation", kRef, files, pushed}};
    eval::view v;
    ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
    EXPECT_EQ(eval::state_of(slot_id::s1, v.w).what, eval::progress::blocked);
    refused(eval::start_refusal(slot_id::s1, v.w), "S1-1 is unresolved");

    // Three days later the author settles it. Only settled.tsv is new, the attempt's push stays
    // on time, and S1 may run again.
    ASSERT_TRUE(g.store.records(on_record, why)) << why;
    ASSERT_EQ(on_record.size(), 1u);
    EXPECT_EQ(on_record[0].commit, files);
    judged j;
    ASSERT_TRUE(judge(on_record[0], j, why)) << why;
    const auto settled_as = [&](const char *cause) {
        for (const stop_cause &c : stop_causes()) {
            if (std::string(c.name) == cause) {
                return settled_lines(j, c, "a power cut", files, "2027-01-04T12:00:00Z", kA);
            }
        }
        return aa::key_values{};
    };
    std::string commit;
    ASSERT_TRUE(g.store.push_settled("raw/S1", there, settled_as("power"), "settled", commit, why))
        << why;
    EXPECT_EQ(
        sh("git --git-dir remote.git diff --name-status " + files + " " + commit, g.t.path).out,
        "A\t" + there + "/settled.tsv\n");
    g.seen.insert(g.seen.begin(), {"push", kRef, commit, later});
    ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
    ASSERT_EQ(v.w.attempts.size(), 1u);
    EXPECT_EQ(v.w.attempts[0].result.what, outcome::void_d);
    EXPECT_EQ(v.w.attempts[0].pushed, pushed);
    EXPECT_EQ(v.w.attempts[0].commit, commit); // where fcp_read finds the settlement
    EXPECT_EQ(eval::state_of(slot_id::s1, v.w).what, eval::progress::open);
    EXPECT_EQ(eval::start_refusal(slot_id::s1, v.w), "");

    // The same again adds nothing; another is refused, and so is one for no attempt.
    std::string again;
    ASSERT_TRUE(g.store.push_settled("raw/S1", there, settled_as("power"), "settled", again, why))
        << why;
    EXPECT_EQ(again, commit);
    EXPECT_FALSE(
        g.store.push_settled("raw/S1", there, settled_as("person"), "settled", again, why));
    refused(why, "an attempt is settled once");
    EXPECT_FALSE(g.store.push_settled("raw/S1", "results/raw/S1-2", settled_as("power"), "settled",
                                      again, why));
    refused(why, "results/raw/S1-2 is not on raw/S1");
    EXPECT_FALSE(g.store.push_settled("raw/S2", "results/raw/S2-1", settled_as("power"), "settled",
                                      again, why));
    refused(why, "is not on raw/S2");
    // One in the attempt's own directory is not pushed with its files.
    write_file(dir + "/settled.tsv", "key\tvalue\n");
    EXPECT_FALSE(g.store.push("raw/S1", dir, there, "files", again, why));
    refused(why, "which only --settle writes");
    std::remove((dir + "/settled.tsv").c_str());

    // Any other file changed so late is a late push, settled or not.
    write_file(dir + "/end.tsv", "key\tvalue\nended_utc\t2027-01-01T11:00:00Z\n");
    ASSERT_TRUE(g.store.push("raw/S1", dir, there, "files", commit, why)) << why;
    g.seen.insert(g.seen.begin(), {"push", kRef, commit, later + 60});
    ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
    EXPECT_EQ(v.w.attempts[0].pushed, later + 60);
    EXPECT_TRUE(eval::late(v.w.attempts[0]));
    EXPECT_EQ(eval::state_of(slot_id::s1, v.w).what, eval::progress::ended);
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

// ---- What a slot runs with ----------------------------------------------------------------------

TEST(EvalStart, ReadsEverySlotsOptions)
{
    const std::vector<eval::slot_arg> a = eval::parse_args_file(args_text());
    EXPECT_EQ(a.size(), 9u * 10u + 2u * 11u);
    // --max-load15 may be left out; nothing else may.
    const std::vector<std::string> whole{
        "S1\t--list",       "S2\t--watchdog-s", "E3\t--list",     "E0\t--watchdog-s",
        "T0\t--b2_2",       "E0\t--b1fit_3",    "T0\t--vdsp",     "E0\t--time-limit-s",
        "T3\t--watchdog-s", "S1\t--max-load15", "S1\t--accuracy", "E2\t--b2_1",
        "S3\t--b1fit_2",    "E0\t--accuracy"};
    for (const std::string &row : whole) {
        const std::string text = args_text([&](const std::string &line) {
            return line.rfind(row + "\t", 0) == 0 ? "" : line + "\n";
        });
        if (row == "S1\t--max-load15") {
            EXPECT_NO_THROW(eval::parse_args_file(text));
        } else {
            refused(thrown([&] { eval::parse_args_file(text); }),
                    row.substr(0, 2) + " has no " + row.substr(3));
        }
    }
    // One row changed, or added.
    const std::string s1 = "S1\t--list\tfile\tresults/prereg/s.tsv";
    for (const std::string bad :
         {"S1\t--list\tvalue\tresults/prereg/s.tsv", "S1\t--list\tfile\t/etc/passwd",
          "S1\t--list\tfile\tresults/../secret", "S1\t--list\tfile\tresults/a b",
          "S1\t--list\tfile\tresults/", "S1\t--list\tfile\tbench/launch.cpp", "S1\t--list\tfile",
          "S1\t--list\tfile\tresults/prereg/s.tsv\tmore", "S9\t--list\tfile\tresults/prereg/s.tsv",
          "S1\t--out\tvalue\tresults/x"}) {
        EXPECT_THROW(eval::parse_args_file(args_text([&](const std::string &line) {
                         return (line == s1 ? bad : line) + "\n";
                     })),
                     std::invalid_argument)
            << bad;
    }
    for (const std::string more :
         {"S1\t--list\tfile\tresults/prereg/s.tsv", "S1\t--estimate\tfile\tresults/prereg/t",
          "E0\t--list\tfile\tresults/prereg/s.tsv", "S1\t--partial\tvalue\t1",
          "E0\t--estimate\tfile\tresults/prereg/theta0.txt"}) {
        EXPECT_THROW(eval::parse_args_file(args_text() + more + "\n"), std::invalid_argument)
            << more;
    }
    for (const auto &[option, value] : {std::pair<std::string, std::string>{"E0\t--vdsp", "none"},
                                        {"S1\t--watchdog-s", "119"},
                                        {"S1\t--watchdog-s", "86401"},
                                        {"E0\t--time-limit-s", "0"},
                                        {"E0\t--time-limit-s", "-5"},
                                        {"E0\t--time-limit-s", "1e9"},
                                        {"S1\t--max-load15", "nan"},
                                        {"S1\t--max-load15", ""}}) {
        EXPECT_THROW(eval::parse_args_file(args_text([&](const std::string &line) {
                         return (line.rfind(option + "\t", 0) == 0 ? option + "\tvalue\t" + value
                                                                   : line) +
                                "\n";
                     })),
                     std::invalid_argument)
            << option << " " << value;
    }
    EXPECT_THROW(eval::parse_args_file(""), std::invalid_argument);
    const std::string cut = args_text();
    EXPECT_THROW(eval::parse_args_file(cut.substr(0, cut.size() - 1)), std::invalid_argument);
}

std::string file_text(const std::string &path)
{
    std::ifstream f(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
}

std::string sha_of(const std::string &s)
{
    return sha256_hex(std::span(reinterpret_cast<const std::uint8_t *>(s.data()), s.size()));
}

// The stand-in frozen with a whole set of inputs: s.tsv, theta0.txt and the fits.
void freeze(stand_in &g, const std::string &args)
{
    ASSERT_EQ(sh("mkdir -p results/prereg && echo plans-of-S > results/prereg/s.tsv && "
                 "for f in accuracy b2_1 b2_2 b2_3 b1fit_1 b1fit_2 b1fit_3; do "
                 "echo $f-frozen > results/prereg/$f.txt; done",
                 g.work)
                  .exit,
              0);
    write_file(g.work + "/results/prereg/eval-args.tsv", args);
    write_file(g.work + "/results/prereg/builds.tsv", kBuilds);
    ASSERT_EQ(sh("git add -A && git commit -q -m freeze && git tag -a model-v1 -m frozen && "
                 "git push -q origin main model-v1",
                 g.work)
                  .exit,
              0);
}

TEST(EvalStart, TakesASlotsInputsFromTheTag)
{
    if (no_git()) {
        GTEST_SKIP() << "no git";
    }
    stand_in g;
    freeze(g, args_text());
    const std::string frozen = sh("git rev-parse HEAD", g.work).out.substr(0, 40);
    const std::string records = g.t.path + "/records";
    ASSERT_EQ(mkdir(records.c_str(), 0755), 0);
    options o;
    o.eval = true;
    o.slot_set = true;
    o.slot = slot_id::s1;
    o.records = records;
    const std::string build1(64, '1'), build2(64, '2');
    eval_plan p;
    std::string why;
    // The checkout's own copies do not count.
    write_file(g.work + "/results/prereg/s.tsv", "changed\n");
    write_file(g.work + "/results/prereg/eval-args.tsv", "changed\n");
    ASSERT_TRUE(eval::plan_slot(g.from, o, frozen, build1, p, why)) << why;
    EXPECT_EQ(p.next, 1);
    EXPECT_TRUE(p.on_record.empty());
    EXPECT_TRUE(p.lengths.empty());
    EXPECT_EQ(p.watchdog_s, 900);
    const std::string list = records + "/inputs-S1-1/list";
    std::vector<std::string> want_args{"--max-load15", "1.5"};
    for (const std::string input :
         {"accuracy", "b2_1", "b2_2", "b2_3", "b1fit_1", "b1fit_2", "b1fit_3", "list"}) {
        want_args.insert(want_args.end(), {"--" + input, records + "/inputs-S1-1/" + input});
    }
    EXPECT_EQ(p.args, want_args);
    EXPECT_EQ(file_text(list), "plans-of-S\n");
    EXPECT_EQ(value_of(p.inputs, "input_list"),
              "results/prereg/s.tsv at " + frozen + ", SHA-256 " + sha_of("plans-of-S\n"));
    EXPECT_EQ(value_of(p.inputs, "input_max-load15"), "1.5");
    // Again (a preflight that failed): a new directory, and the first one is left alone.
    ASSERT_TRUE(eval::plan_slot(g.from, o, frozen, build1, p, why)) << why;
    EXPECT_EQ(p.args.back(), records + "/inputs-S1-1.2/list");

    const auto refuses = [&](const options &with, const std::string &commit, const std::string &sha,
                             const std::string &want) {
        why.clear();
        EXPECT_FALSE(eval::plan_slot(g.from, with, commit, sha, p, why)) << want;
        refused(why, want);
    };
    refuses(o, kA, build1, "runs from model-v1's tree");
    refuses(o, frozen, build2, "S1 runs build 1");
    options s2 = o;
    s2.slot = slot_id::s2;
    refuses(s2, frozen, build2, "S2 comes after S1");

    // An attempt that ran here and is not on GitHub: its number is not given away.
    ASSERT_EQ(sh("mkdir S1-1 S1-1.2 && echo x > S1-1.2/start.tsv", records).exit, 0);
    refuses(o, frozen, build1, "S1-1.2 holds an attempt that is not on GitHub");
    ASSERT_EQ(sh("rm -r S1-1 S1-1.2", records).exit, 0);

    // Once S1 has its session, S2 runs as attempt 2, on build 2.
    ASSERT_EQ(sh("git checkout -q -- .", g.work).exit, 0);
    const long long day1 = at("2027-01-01T10:00:00Z");
    g.attempt("S1", 1, "2027-01-01T11:00:00Z", day1, day1 + 4000);
    refuses(o, frozen, build1, "S1 has its session");
    refuses(s2, frozen, build1, "S2 runs build 2");
    ASSERT_TRUE(eval::plan_slot(g.from, s2, frozen, build2, p, why)) << why;
    EXPECT_EQ(p.next, 2);
    EXPECT_TRUE(p.on_record.empty());
    EXPECT_EQ(p.args.back(), records + "/inputs-S2-2/list");
}

TEST(EvalStart, TheLauncherRunsFromTheTagOrAFixOnPostFreeze)
{
    if (no_git()) {
        GTEST_SKIP() << "no git";
    }
    stand_in g;
    ASSERT_EQ(sh("echo launcher > launch.cpp", g.work).exit, 0);
    freeze(g, args_text());
    const auto head = [&] { return sh("git rev-parse HEAD", g.work).out.substr(0, 40); };
    const auto git = [&](const std::string &commands) {
        ASSERT_EQ(sh(commands, g.work).exit, 0) << commands;
    };
    const std::string frozen = head();
    const std::string records = g.t.path + "/records";
    ASSERT_EQ(mkdir(records.c_str(), 0755), 0);
    options o;
    o.eval = true;
    o.slot_set = true;
    o.slot = slot_id::s1;
    o.records = records;
    eval_plan p;
    std::string why;
    const auto starts = [&](const std::string &commit) {
        why.clear();
        return eval::plan_slot(g.from, o, commit, std::string(64, '1'), p, why);
    };
    ASSERT_TRUE(starts(frozen)) << why;
    EXPECT_EQ(value_of(p.inputs, "launcher_tree"), "model-v1");

    // A fix counts once it is on GitHub's post-freeze, not on main or on the Mac alone.
    git("git checkout -q -b post-freeze && echo fixed > launch.cpp && git commit -qam fix");
    const std::string fix = head();
    EXPECT_FALSE(starts(fix));
    refused(why, "or a fix on post-freeze, and the checkout is at " + fix);
    git("git push -q origin post-freeze:main");
    EXPECT_FALSE(starts(fix));
    git("git push -q origin post-freeze");
    ASSERT_TRUE(starts(fix)) << why;
    EXPECT_EQ(value_of(p.inputs, "launcher_tree"), "post-freeze");
    // What the slot reads is still the tag's.
    EXPECT_NE(value_of(p.inputs, "input_list").find(" at " + frozen), std::string::npos);
    ASSERT_TRUE(starts(frozen)) << why;
    EXPECT_EQ(value_of(p.inputs, "launcher_tree"), "model-v1");

    // One not pushed yet, one from before the tag, and one that touches what is frozen for the
    // headline binaries.
    git("echo again > launch.cpp && git commit -qam again");
    EXPECT_FALSE(starts(head()));
    refused(why, "or a fix on post-freeze");
    EXPECT_FALSE(starts(sh("git rev-parse model-v1~1", g.work).out.substr(0, 40)));
    refused(why, "or a fix on post-freeze");
    git("echo x >> results/prereg/s.tsv && git commit -qam list && git push -q origin post-freeze");
    EXPECT_FALSE(starts(head()));
    refused(why, "changes results/prereg");
    ASSERT_TRUE(starts(fix)) << why; // the fix before it still runs
}

TEST(EvalStart, VdspsEntryPointIsTheFrozenRules)
{
    const git_store none;
    const eval::world w;
    const std::string sha(64, 'a');
    for (const std::string rule : {"dft", "fft-else-dft"}) {
        const std::vector<eval::slot_arg> args =
            eval::parse_args_file(args_text([&](const std::string &line) {
                return (line == "E0\t--vdsp\tvalue\tfft-else-dft" ? "E0\t--vdsp\tvalue\t" + rule
                                                                  : line) +
                       "\n";
            }));
        // Both entry points take 16; only the DFT takes 48.
        for (const std::uint64_t n : {16ULL, 48ULL}) {
            const std::string want = rule == "dft" || n == 48 ? "vdsp:dft" : "vdsp:fft";
            for (const std::string entry : {"vdsp:dft", "vdsp:fft"}) {
                const std::string why = eval::choices_refusal(
                    none, w, args, slot_id::e1, {{n, "b0", "x", sha}, {n, "vdsp", entry, "-"}});
                if (entry == want) {
                    EXPECT_EQ(why, "") << rule << n;
                } else {
                    refused(why, "vdsp at n " + std::to_string(n) + " is " + entry);
                    refused(why, "model-v1's rule, " + rule);
                }
            }
        }
        // T's rule is T0's, and a gate slot's list has no such line.
        EXPECT_EQ(
            eval::choices_refusal(none, w, args, slot_id::t2, {{16, "vdsp", "vdsp:fft", "-"}}), "");
        EXPECT_EQ(eval::choices_refusal(none, w, args, slot_id::s2, {{16, "b3m", "x", sha}}), "");
    }
}

TEST(EvalStart, E1RunsOnTheListThatE0Gives)
{
    if (no_git()) {
        GTEST_SKIP() << "no git";
    }
    const length_table table = length_table::parse("n\tclass\tsplit\toctave\n16\tpow2\ttestA\t4\n"
                                                   "25\tsmooth\ttestA\t4\n");
    const std::string a(64, 'a'), b(64, 'b'), head = "n\trole\ttree\tsha256\n";
    const std::string first = "16\tb3m\tx\t" + a + "\n", second = "25\tb3m\tx\t" + b + "\n";
    const std::vector<eval::slot_arg> args = eval::parse_args_file(args_text());
    for (const bool late : {false, true}) {
        stand_in g;
        g.from.table = &table;
        freeze(g, args_text());
        const std::string frozen = sh("git rev-parse HEAD", g.work).out.substr(0, 40);
        ASSERT_EQ(sh("mkdir results/eval", g.work).exit, 0);
        write_file(g.work + "/results/eval/e.tsv", head + first + second);
        ASSERT_EQ(sh("git add -A && git commit -q -m e && git tag -a eval-v1 -m e && "
                     "git push -q origin main eval-v1",
                     g.work)
                      .exit,
                  0);
        long long t = at("2027-01-01T10:00:00Z");
        for (int k = 1; k <= 3; ++k, t += 7200) {
            g.attempt("S" + std::to_string(k), k, rule_d::utc_of(t + 3000), t, t + 3600);
        }
        // E0 chose the plan `a` at 16 and `b` at 25. A part pushed late ends it.
        const long long late_s = late ? 25 * 3600 : 0;
        for (const auto &[k, n, sha] : {std::tuple{4, "16", a}, {5, "25", b}}) {
            t += 7200 + late_s;
            g.push_files("E0", k,
                         {{"start.tsv", "key\tvalue\nmode\teval\nslot\tE0\nattempt\t" +
                                            std::to_string(k) + "\nn\t" + n + "\n"},
                          {"end.tsv", "key\tvalue\ndone\t1\nexit\t0\nended_utc\t" +
                                          rule_d::utc_of(t - late_s - 60) + "\n"},
                          {"void.tsv", "key\tvalue\nvoid_d\tno\n"},
                          {"plans.tsv", head + n + "\tb3m\tx\t" + sha + "\n"}},
                         t);
        }
        // The launcher asks before it starts E1.
        options o;
        o.eval = true;
        o.slot_set = true;
        o.slot = slot_id::e1;
        o.records = g.t.path;
        eval_plan p;
        std::string why;
        const bool starts = eval::plan_slot(g.from, o, frozen, std::string(64, '1'), p, why);
        EXPECT_EQ(starts, !late) << why;
        EXPECT_EQ(why,
                  late ? "the plan list has b3m at n 16, but E0 ended early, so it gives no plan"
                       : "");

        eval::view v;
        ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
        const auto check = [&](const std::string &rows) {
            std::istringstream in(head + rows);
            return eval::choices_refusal(g.from.git, v.w, args, slot_id::e1, slot::read_list(in));
        };
        // --check-list, on a list that GitHub does not have yet, and on the one it has.
        const auto file = [&](const std::string &rows, slot_id s = slot_id::e1) {
            return eval::list_refusal(g.from.git, v.w, s, head + rows);
        };
        const std::string other = "16\tb0\tx\t" + a + "\n";
        const std::string tagged = v.w.on_github.eval_v1;
        refused(file(first, slot_id::t1), "T0 has not finished");
        refused(file(first, slot_id::s1), "S1 has no list with others' choices");
        v.w.on_github.eval_v1.clear();
        if (late) {
            EXPECT_EQ(check(other), "");
            EXPECT_EQ(file(other), "");
            refused(file(first + second), "b3m at n 16, but E0 ended early");
            continue;
        }
        EXPECT_EQ(file(other + first + second), "");
        refused(file(other), "the plan list lacks b3m at n 16, which E0 chose");
        refused(file("16\tb3m\n"), "plan list");
        v.w.on_github.eval_v1 = tagged;
        EXPECT_EQ(file(first + second), "");
        refused(file(other + first + second),
                "GitHub has another results/eval/e.tsv already, in the commit " + tagged);
        const std::vector<eval::attempt> all = v.w.attempts;
        v.w.attempts.pop_back(); // E0 with 25 still to run
        refused(file(first), "E0 has not finished");
        v.w.attempts = all;
        EXPECT_EQ(check(other + first + second), "");
        refused(check(first), "the plan list lacks b3m at n 25, which E0 chose");
        refused(check(other), "the plan list lacks b3m at n 16, which E0 chose");
        refused(check(first + "25\tb3m\tx\t" + a + "\n"), "b3m at n 25 is not the plan E0 chose");
        refused(check(first + second + "25\tb4\tx\t" + b + "\n"),
                "the plan list has b4 at n 25, but E0 chose none there");
    }
}

TEST(EvalStart, RefusesAFreezeWithoutItsOptionsOrFiles)
{
    if (no_git()) {
        GTEST_SKIP() << "no git";
    }
    for (const auto &[args, want] :
         {std::pair<std::string, std::string>{"changed\n", "does not open with its header"},
          {args_text([](const std::string &line) {
               return line == "S1\t--list\tfile\tresults/prereg/s.tsv"
                          ? "S1\t--list\tfile\tresults/prereg/gone.tsv\n"
                          : line + "\n";
           }),
           "results/prereg/gone.tsv is not in the commit"}}) {
        stand_in g;
        freeze(g, args);
        options o;
        o.eval = true;
        o.slot = slot_id::s1;
        o.records = g.t.path;
        eval_plan p;
        std::string why;
        EXPECT_FALSE(eval::plan_slot(g.from, o, sh("git rev-parse HEAD", g.work).out.substr(0, 40),
                                     std::string(64, '1'), p, why));
        refused(why, want);
    }
}

TEST(EvalStart, EachSlotReadsItsOwnCommit)
{
    if (no_git()) {
        GTEST_SKIP() << "no git";
    }
    stand_in g;
    freeze(g, args_text());
    const auto head = [&] { return sh("git rev-parse HEAD", g.work).out.substr(0, 40); };
    const std::string model = head();
    const std::vector<eval::slot_arg> args = eval::parse_args_file(args_text());
    eval::view v;
    std::string why;
    ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
    const std::string t = "results/eval/t.tsv";
    EXPECT_EQ(eval::source_commit(g.from.git, v.w, slot_id::t1, t, why), "");
    refused(why, "is not on main yet");

    // eval-v1 holds E0's plans. T0's reach main through a merge, and main changes them later.
    ASSERT_EQ(sh("mkdir results/eval && echo plans-of-E > results/eval/e.tsv && git add -A && "
                 "echo changed > results/prereg/accuracy.txt && "
                 "echo changed > results/prereg/b2_1.txt && "
                 "git commit -qam e && git tag -a eval-v1 -m e && git push -q origin main eval-v1",
                 g.work)
                  .exit,
              0);
    const std::string e = head();
    ASSERT_EQ(sh("git checkout -q -b t0 && echo plans-of-T > results/eval/t.tsv && git add -A && "
                 "git commit -q -m t && git checkout -q main && echo x > other && git add -A && "
                 "git commit -q -m other && git merge -q --no-ff -m merged t0",
                 g.work)
                  .exit,
              0);
    const std::string merged = head();
    ASSERT_EQ(sh("echo changed > results/eval/t.tsv && echo changed > results/eval/e.tsv && "
                 "git commit -qam later && git push -q origin main",
                 g.work)
                  .exit,
              0);
    ASSERT_TRUE(eval::read_world(g.from, v, why)) << why;
    for (const auto &[s, commit, text] :
         {std::tuple<slot_id, std::string, std::string>{slot_id::s3, model, "plans-of-S\n"},
          {slot_id::e1, e, "plans-of-E\n"},
          {slot_id::e3, e, "plans-of-E\n"},
          {slot_id::t1, merged, "plans-of-T\n"},
          {slot_id::t3, merged, "plans-of-T\n"}}) {
        eval_plan p;
        const std::string dir = g.t.path + "/in-" + slot::name_of(s);
        ASSERT_TRUE(eval::write_inputs(g.from.git, v.w, s, args, dir, p, why)) << why;
        EXPECT_EQ(file_text(dir + "/list"), text) << slot::name_of(s);
        // All but the list is model-v1's, whatever a later commit holds.
        EXPECT_EQ(file_text(dir + "/accuracy"), "accuracy-frozen\n") << slot::name_of(s);
        EXPECT_EQ(file_text(dir + "/b2_1"), "b2_1-frozen\n") << slot::name_of(s);
        refused(value_of(p.inputs, "input_accuracy"), " at " + model + ", SHA-256 ");
        refused(value_of(p.inputs, "input_list"), " at " + commit + ", SHA-256 ");
        // Never over a directory that is there.
        EXPECT_FALSE(eval::write_inputs(g.from.git, v.w, s, args, dir, p, why));
    }
    for (const slot_id s : {slot_id::e0, slot_id::t0}) {
        eval_plan p;
        const std::string dir = g.t.path + "/in-" + slot::name_of(s);
        ASSERT_TRUE(eval::write_inputs(g.from.git, v.w, s, args, dir, p, why)) << why;
        EXPECT_EQ(p.args.size(), 2u * 10u); // all but --watchdog-s, which is the launcher's
        EXPECT_EQ(file_text(dir + "/b1fit_3"), "b1fit_3-frozen\n");
        EXPECT_EQ(p.watchdog_s, 900);
    }
}

} // namespace
