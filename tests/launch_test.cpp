// fcp_launch, the launcher (bench/launch.hpp, docs/launch.md): its arguments, its reading of the
// records, its plans for S, E and T slots and for E0's and T0's parts, and its runs on fake hooks
// (a fake fcp_slot, a fake remote). Then the real hooks: a child through posix_spawn with the
// handshake, and git's plumbing against a bare repository in a temporary directory, which the
// tests make and remove. Nothing here times anything or runs fcp_slot.
#include "launch.hpp"
#include "launch_git.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {

using namespace fcp::bench;
using namespace fcp::bench::launch;
using fcp::bench::slot::slot_id;

const std::string kCommit(40, 'c');
const std::string kSha(64, 'e');

// ---- Arguments -------------------------------------------------------------------------------

command parse(std::vector<std::string> args, options &o, std::string &why)
{
    return parse_args(args, o, why);
}

TEST(LaunchArgs, ParsesTheRunsItTakes)
{
    options o;
    std::string why;
    ASSERT_EQ(parse({"--rehearsal", "--series",       "r1",  "--slot",       "E0",
                     "--n",         "192,64",         "--n", "245",          "--records",
                     "rec",         "--estimate",     "t0",  "--b2_1",       "t0",
                     "--partial",   "--time-limit-s", "60",  "--max-load15", "1.5"},
                    o, why),
              command::run)
        << why;
    EXPECT_EQ(o.slot, slot_id::e0);
    EXPECT_EQ(o.lengths, (std::vector<std::uint64_t>{64, 192, 245})); // ascending
    EXPECT_EQ(o.pass, (std::vector<std::string>{"--estimate", "t0", "--b2_1", "t0", "--partial",
                                                "--time-limit-s", "60", "--max-load15", "1.5"}));
    EXPECT_EQ(o.remote, "origin");
    EXPECT_EQ(branch_of(o), "rehearsal/r1/E0");
    EXPECT_EQ(repo_dir_of("r1", slot_id::e0, 12), "results/prereg/rehearsal/r1/E0-12");

    options s;
    ASSERT_EQ(parse({"--rehearsal", "--series", "r1", "--slot", "S2", "--list", "l.tsv",
                     "--records", "rec", "--remote", "mirror", "--fcp-slot", "/x/fcp_slot"},
                    s, why),
              command::run)
        << why;
    EXPECT_EQ(s.list, "l.tsv");
    EXPECT_EQ(s.remote, "mirror");
    EXPECT_EQ(s.fcp_slot, "/x/fcp_slot");

    options smoke; // smoke needs no series, and passes --smoke on
    ASSERT_EQ(parse({"--rehearsal", "--smoke", "--slot", "E0", "--n", "64", "--records", "rec"},
                    smoke, why),
              command::run)
        << why;
    EXPECT_EQ(smoke.pass, (std::vector<std::string>{"--smoke"}));

    options push;
    ASSERT_EQ(parse({"--rehearsal", "--series", "r1", "--push-record", "rec/E0-3"}, push, why),
              command::push_record)
        << why;
    EXPECT_EQ(push.push_record, "rec/E0-3");
}

TEST(LaunchArgs, RefusesWhatItCannotRun)
{
    auto refused = [](std::vector<std::string> args, const std::string &part) {
        options o;
        std::string why;
        EXPECT_EQ(parse(args, o, why), command::usage) << part;
        EXPECT_NE(why.find(part), std::string::npos) << why;
    };
    const std::vector<std::string> e0{"--rehearsal", "--series",  "r1", "--slot",
                                      "E0",          "--records", "rec"};
    auto with = [](std::vector<std::string> v, std::vector<std::string> extra) {
        v.insert(v.end(), extra.begin(), extra.end());
        return v;
    };
    refused({"--series", "r1", "--slot", "S1", "--list", "l", "--records", "r"}, "--rehearsal");
    refused({"--rehearsal", "--slot", "S1", "--list", "l", "--records", "r"}, "--series");
    refused({"--rehearsal", "--series", "R1", "--slot", "S1", "--list", "l", "--records", "r"},
            "--series R1");
    refused({"--rehearsal", "--series", "-x", "--slot", "S1", "--list", "l", "--records", "r"},
            "--series -x");
    refused({"--rehearsal", "--series", "r1", "--slot", "S1", "--list", "l"}, "required");
    refused({"--rehearsal", "--series", "r1", "--slot", "S4", "--list", "l"}, "S4");
    refused(with(e0, {"--n", "64,64"}), "twice");
    refused(with(e0, {"--n", "64,"}), "list of lengths");
    refused(with(e0, {"--n", "0"}), "not a length");
    refused(with(e0, {"--n", "64", "--list", "l"}), "no --list");
    refused(e0, "takes --n");
    refused({"--rehearsal", "--series", "r1", "--slot", "S1", "--records", "r", "--n", "64"},
            "takes --list");
    refused({"--rehearsal", "--series", "r1", "--slot", "S1", "--records", "r", "--list", "l",
             "--estimate", "t"},
            "takes --list");
    for (const std::string own : {"--attempt", "--out", "--commit", "--handshake",
                                  "--following-part", "--launcher-sha256"}) {
        refused(with(e0, {"--n", "64", own}), "the launcher's to set");
    }
    refused(with(e0, {"--n", "64", "--frobnicate"}), "unknown");
    refused(with(e0, {"--n", "64", "--remote", "a/b"}), "remote");
    refused({"--rehearsal", "--series", "r1", "--push-record", "d", "--slot", "E0"},
            "--push-record takes");
    refused({"--rehearsal", "--push-record", "d"}, "--push-record takes");
    EXPECT_TRUE(series_ok("r1") && series_ok("e0-2026-12") && series_ok("a"));
    EXPECT_FALSE(series_ok("") || series_ok("a_b") || series_ok("abcdefghijklmnopq") ||
                 series_ok("A"));
}

// ---- Records ---------------------------------------------------------------------------------

aa::key_values part_start(std::uint64_t n)
{
    return {{"slot", "E0"}, {"n", std::to_string(n)}};
}

std::string series_of(const std::string &branch)
{
    const std::size_t a = branch.find('/'), b = branch.find('/', a + 1);
    return branch.substr(a + 1, b - a - 1);
}

record_dir part_record(int k, std::uint64_t n, const std::string &how,
                       const std::string &branch = "rehearsal/r1/E0")
{
    record_dir r{branch, "E0", k, part_start(n), {}, {}, series_of(branch), {}};
    if (how == "valid") {
        r.end = {{"n", std::to_string(n)}, {"started", "1"}, {"done", "1"}, {"exit", "0"}};
        r.voids = {{"void_d", "no"}, {"void_d_reason", "-"}};
    } else if (how == "void") {
        r.end = {
            {"started", "1"}, {"done", "0"}, {"stopped", "past its time limit"}, {"exit", "7"}};
        r.voids = {{"void_d", "yes"}, {"void_d_reason", "past its time limit of 60.000 s"}};
    } else if (how == "stopped") {
        r.end = {{"started", "1"}, {"done", "0"}, {"stopped", "odd"}, {"exit", "9"}};
        r.voids = {{"void_d", "no"}};
    } else if (how == "harness") { // it ran, but a file could not be written
        r.end = {{"started", "1"}, {"done", "1"}, {"exit", "3"}};
        r.voids = {{"void_d", "no"}};
    } else if (how == "nopush") { // the launcher could not push its start record
        r.end = {{"started", "0"}, {"done", "0"}, {"exit", "4"}};
        r.voids = {{"void_d", "no attempt started"}};
    } else if (how == "sigint") {
        r.launch = {{"fcp_slot_exit", "signal 2"}};
    } else if (how == "killed") {
        r.launch = {{"fcp_slot_exit", "signal 9"}};
    } // else no end record: unresolved
    return r;
}

judged judge_of(const record_dir &r)
{
    judged j;
    std::string why;
    EXPECT_TRUE(judge(r, j, why)) << why;
    return j;
}

TEST(LaunchRecords, JudgesAnAttemptFromItsFiles)
{
    EXPECT_EQ(parse_kv("key\tvalue\na\t1\r\nb\tx y\n\nbad line\n"),
              (aa::key_values{{"a", "1"}, {"b", "x y"}}));
    EXPECT_EQ(value_of({{"a", "1"}, {"a", "2"}}, "a"), "1");
    EXPECT_EQ(value_of({{"a", "1"}}, "b"), "");

    judged v = judge_of(part_record(4, 192, "valid"));
    EXPECT_EQ(v.what, outcome::valid);
    EXPECT_EQ(v.slot, slot_id::e0);
    EXPECT_EQ(v.attempt, 4);
    EXPECT_EQ(v.n, 192u);
    judged d = judge_of(part_record(5, 192, "void"));
    EXPECT_EQ(d.what, outcome::void_d);
    EXPECT_EQ(d.why, "past its time limit of 60.000 s");
    EXPECT_EQ(judge_of(part_record(6, 192, "stopped")).what, outcome::stopped);
    judged u = judge_of(part_record(7, 192, "none"));
    EXPECT_EQ(u.what, outcome::unresolved);
    EXPECT_NE(u.why.find("system log"), std::string::npos);
    // The harness's own errors are (d): a file it could not write (exit 3), a start record the
    // launcher could not push (exit 4, nothing timed).
    judged h3 = judge_of(part_record(8, 192, "harness"));
    EXPECT_EQ(h3.what, outcome::void_d);
    EXPECT_NE(h3.why.find("exit 3"), std::string::npos);
    judged h4 = judge_of(part_record(9, 192, "nopush"));
    EXPECT_EQ(h4.what, outcome::void_d);
    EXPECT_NE(h4.why.find("start record could not be pushed"), std::string::npos);
    // SIGINT is never the system's: Ctrl-C or another process stopped it, not under (d). Other
    // signals need the system log.
    judged ci = judge_of(part_record(10, 192, "sigint"));
    EXPECT_EQ(ci.what, outcome::stopped);
    EXPECT_NE(ci.why.find("SIGINT"), std::string::npos);
    EXPECT_EQ(judge_of(part_record(11, 192, "killed")).what, outcome::unresolved);

    auto s1 = [](aa::key_values end, aa::key_values voids) {
        return record_dir{"rehearsal/r1/S1", "S1", 2, {{"slot", "S1"}}, end, voids, "r1", {}};
    };
    EXPECT_EQ(judge_of(s1({{"exit", "0"}}, {{"void_b_or_c", "0"}})).what, outcome::valid);
    EXPECT_EQ(judge_of(s1({{"exit", "0"}}, {{"void_b_or_c", "1"}})).what, outcome::void_bc);
    judged nj = judge_of(s1({{"exit", "0"}}, {{"void_b_or_c", "NA"}}));
    EXPECT_EQ(nj.what, outcome::valid);
    EXPECT_EQ(nj.why, "void not judged");
    EXPECT_EQ(judge_of(s1({{"exit", "3"}}, {})).what, outcome::void_d);
    EXPECT_EQ(judge_of(s1({{"exit", "4"}}, {})).what, outcome::void_d);
    EXPECT_EQ(judge_of(s1({{"exit", "1"}}, {})).what, outcome::stopped);
    EXPECT_EQ(judge_of(s1({}, {})).what, outcome::unresolved);

    judged j;
    std::string why;
    EXPECT_FALSE(judge(record_dir{"b", "E7", 1, {{"slot", "E7"}}, {}, {}, "r1", {}}, j, why));
    EXPECT_FALSE(judge(record_dir{"b", "E0", 1, {}, {}, {}, "r1", {}}, j, why));
    EXPECT_NE(why.find("no start record"), std::string::npos);
}

TEST(LaunchRecords, NumbersAfterEveryAttemptOnRecord)
{
    EXPECT_EQ(next_attempt({}), 1);
    // Over every branch and slot: attempts are numbered over all slots (§3, Terms).
    EXPECT_EQ(
        next_attempt({part_record(3, 64, "valid"),
                      record_dir{"rehearsal/r0/S1", "S1", 9, {{"slot", "S1"}}, {}, {}, "r0", {}},
                      part_record(5, 192, "void", "rehearsal/r2/E0")}),
        10);
}

std::vector<judged> judged_all(const std::vector<record_dir> &rs)
{
    std::vector<judged> out;
    for (const record_dir &r : rs) {
        out.push_back(judge_of(r));
    }
    return out;
}

TEST(LaunchRecords, ASlotTakesAnotherAttemptOnlyWhenItMay)
{
    auto s = [](int k, const std::string &exit, const std::string &bc) {
        return record_dir{"rehearsal/r1/S1",
                          "S1",
                          k,
                          {{"slot", "S1"}},
                          exit.empty() ? aa::key_values{} : aa::key_values{{"exit", exit}},
                          {{"void_b_or_c", bc}},
                          "r1",
                          {}};
    };
    EXPECT_EQ(slot_refusal(slot_id::s1, {}), "");
    EXPECT_EQ(slot_refusal(slot_id::s1, judged_all({s(1, "0", "1"), s(2, "3", "")})), "");
    EXPECT_NE(slot_refusal(slot_id::s1, judged_all({s(1, "0", "1"), s(2, "3", ""), s(3, "0", "1")}))
                  .find("its 3 attempts"),
              std::string::npos);
    EXPECT_NE(slot_refusal(slot_id::s1, judged_all({s(1, "0", "0")})).find("has its session"),
              std::string::npos);
    EXPECT_NE(slot_refusal(slot_id::s1, judged_all({s(1, "1", "")})).find("no session"),
              std::string::npos);
    EXPECT_NE(slot_refusal(slot_id::s1, judged_all({s(1, "", "")})).find("no end record"),
              std::string::npos);
    // Another slot's attempts do not count.
    EXPECT_EQ(slot_refusal(slot_id::s2, judged_all({s(1, "0", "0")})), "");
}

TEST(LaunchRecords, PartsRunInAscendingNAndResume)
{
    const std::vector<std::uint64_t> asked{64, 192, 245, 1024};
    part_plan p = plan_parts(slot_id::e0, asked, {});
    EXPECT_EQ(p.refusal, "");
    EXPECT_EQ(p.todo,
              (std::vector<std::pair<std::uint64_t, int>>{{64, 0}, {192, 0}, {245, 0}, {1024, 0}}));

    // 64 done; 192 void three times; 245 void once: it is the last length on record, so it runs
    // again with one attempt made.
    const std::vector<judged> on = judged_all(
        {part_record(1, 64, "valid"), part_record(2, 192, "void"), part_record(3, 192, "void"),
         part_record(4, 192, "void"), part_record(5, 245, "void")});
    p = plan_parts(slot_id::e0, asked, on);
    EXPECT_EQ(p.refusal, "");
    EXPECT_EQ(p.done, (std::vector<std::uint64_t>{64}));
    EXPECT_EQ(p.exhausted, (std::vector<std::uint64_t>{192}));
    EXPECT_EQ(p.todo, (std::vector<std::pair<std::uint64_t, int>>{{245, 1}, {1024, 0}}));

    // A length below one on record that has no part of its own.
    p = plan_parts(slot_id::e0, {100, 245, 1024}, on);
    EXPECT_NE(p.refusal.find("ascending N"), std::string::npos) << p.refusal;
    // A void length with attempts left is repeated: it cannot be left out.
    p = plan_parts(slot_id::e0, {1024}, on);
    EXPECT_NE(p.refusal.find("n 245 has only void parts on record (1 of 3 attempts)"),
              std::string::npos)
        << p.refusal;
    // A part that stopped other than under (d) ends E0; one with no end record needs the log.
    p = plan_parts(slot_id::e0, asked, judged_all({part_record(1, 64, "stopped")}));
    EXPECT_NE(p.refusal.find("ended at E0-1"), std::string::npos) << p.refusal;
    p = plan_parts(slot_id::e0, asked, judged_all({part_record(1, 64, "none")}));
    EXPECT_NE(p.refusal.find("no end record"), std::string::npos) << p.refusal;
    // T0's records do not touch E0's.
    p = plan_parts(slot_id::t0, asked, on);
    EXPECT_EQ(p.todo.size(), 4u);
}

// ---- Runs on fakes ---------------------------------------------------------------------------

// What the fake fcp_slot does in one call.
struct child_plan {
    std::string how = "valid"; // valid, void, void_bc, nostart (exit 6 before the handshake),
                               // killed (SIGKILL after the handshake), sigint (Ctrl-C there)
};

struct fake_world {
    std::vector<record_dir> remote;
    std::map<std::string, std::map<std::string, aa::key_values>> files; // dir -> name -> kv
    std::map<std::string, std::string> texts;                           // path -> text
    std::set<std::string> dirs{"/rec"};
    std::vector<child_plan> plans;
    std::vector<std::vector<std::string>> argvs;
    std::vector<std::string> events, said, replies;
    bool checkout_ok = true;
    bool git_forbidden = false;
    int push_fail = 0; // the next pushes that fail
    int pauses = 0;
    double clock = 0;

    static std::string arg(const std::vector<std::string> &argv, const std::string &key)
    {
        const auto it = std::find(argv.begin(), argv.end(), key);
        return it == argv.end() || it + 1 == argv.end() ? "" : *(it + 1);
    }

    hooks make()
    {
        hooks h;
        h.launcher_sha256 = kSha;
        h.home = "/Users/someone";
        h.checkout = [this](std::string &commit, std::string &why) {
            EXPECT_FALSE(git_forbidden) << "checkout in smoke";
            events.push_back("checkout");
            commit = kCommit;
            why = "the checkout's tracked files have changes";
            return checkout_ok;
        };
        h.records = [this](std::vector<record_dir> &out, std::string &) {
            EXPECT_FALSE(git_forbidden) << "records in smoke";
            out = remote;
            return true;
        };
        h.push = [this](const std::string &branch, const std::string &local,
                        const std::string &repo, const std::string &message, std::string &commit,
                        std::string &why) {
            EXPECT_FALSE(git_forbidden) << "push in smoke";
            events.push_back("push " + branch + " " + repo + " " + message);
            if (push_fail > 0) {
                --push_fail;
                why = "network down";
                return false;
            }
            const std::string dir = repo.substr(repo.rfind('/') + 1);
            const std::string up = repo.substr(0, repo.rfind('/'));
            record_dir r{branch,
                         dir.substr(0, dir.rfind('-')),
                         std::atoi(dir.substr(dir.rfind('-') + 1).c_str()),
                         files[local]["start.tsv"],
                         files[local]["end.tsv"],
                         files[local]["void.tsv"],
                         up.substr(up.rfind('/') + 1),
                         files[local][kLaunchFile]};
            remote.erase(std::remove_if(remote.begin(), remote.end(),
                                        [&](const record_dir &x) {
                                            return x.series == r.series && x.slot == r.slot &&
                                                   x.attempt == r.attempt;
                                        }),
                         remote.end());
            remote.push_back(r);
            commit = std::string(40, static_cast<char>('0' + remote.size() % 10));
            return true;
        };
        h.run = [this](const std::vector<std::string> &argv,
                       const std::function<void(const std::string &)> &line,
                       const std::function<std::string()> &ready) {
            argvs.push_back(argv);
            events.push_back("run " + arg(argv, "--attempt"));
            const child_plan c = plans.at(argvs.size() - 1);
            const std::string dir = arg(argv, "--out");
            const std::string slot = arg(argv, "--slot");
            const std::string n = arg(argv, "--n");
            line("fcp_slot: preflight ok");
            if (c.how == "nostart") {
                files[dir]["preflight.tsv"] = {{"preflight.load_average", "FAIL"}};
                return child_end{6, 0, false};
            }
            files[dir]["start.tsv"] = {
                {"slot", slot}, {"attempt", arg(argv, "--attempt")}, {"n", n.empty() ? "NA" : n}};
            const std::string reply = ready();
            replies.push_back(reply);
            events.push_back("reply " + reply);
            if (reply != "pushed") {
                files[dir]["end.tsv"] = {{"started", "0"}, {"done", "0"}, {"exit", "4"}};
                files[dir]["void.tsv"] = {{"void_d", "no attempt started"}};
                return child_end{4, 0, true};
            }
            line("fcp_slot: 3 planners planned");
            if (c.how == "killed") {
                return child_end{0, 9, true};
            }
            if (c.how == "sigint") {
                return child_end{0, 2, true};
            }
            aa::key_values end{{"started", "1"},
                               {"wall_s", "12.500"},
                               {"peak_rss_bytes", "100"},
                               {"largest_ledger_bytes", "200"}};
            if (c.how == "valid") {
                end.insert(end.end(), {{"done", "1"}, {"exit", "0"}});
                files[dir]["void.tsv"] = {{"void_d", "no"}, {"void_b_or_c", "0"}};
            } else if (c.how == "void") {
                end.insert(end.end(), {{"done", "0"}, {"exit", "7"}});
                files[dir]["void.tsv"] = {{"void_d", "yes"},
                                          {"void_d_reason", "past its time limit"}};
            } else if (c.how == "void_bc") {
                end.insert(end.end(), {{"exit", "0"}});
                files[dir]["void.tsv"] = {{"void_b_or_c", "1"}};
            }
            files[dir]["end.tsv"] = end;
            const int exit = c.how == "void" ? 7 : 0;
            return child_end{exit, 0, true};
        };
        h.make_dir = [this](const std::string &p) { return dirs.insert(p).second; };
        h.exists = [this](const std::string &p) { return dirs.count(p) != 0; };
        h.read_kv = [this](const std::string &p) {
            const std::size_t slash = p.rfind('/');
            return files[p.substr(0, slash)][p.substr(slash + 1)];
        };
        h.write_kv = [this](const std::string &p, const aa::key_values &kv) {
            const std::size_t slash = p.rfind('/');
            files[p.substr(0, slash)][p.substr(slash + 1)] = kv;
            return true;
        };
        h.write_text = [this](const std::string &p, const std::string &t) {
            return texts.emplace(p, t).second;
        };
        h.pause = [this](double) { ++pauses; };
        h.clock_s = [this] { return clock += 0.25; };
        h.utc_now = [] { return std::string("2026-12-17T10:00:00Z"); };
        h.say = [this](const std::string &s) {
            said.push_back(s);
            events.push_back("say " + s);
        };
        return h;
    }
};

options e0_options(std::vector<std::uint64_t> n)
{
    options o;
    o.rehearsal = true;
    o.series = "r1";
    o.slot_set = true;
    o.slot = slot_id::e0;
    o.lengths = std::move(n);
    o.records = "/rec";
    o.fcp_slot = "/build/fcp_slot";
    o.pass = {"--estimate", "theta0.txt", "--partial"};
    return o;
}

bool has(const std::vector<std::string> &v, const std::string &x)
{
    return std::find(v.begin(), v.end(), x) != v.end();
}

std::size_t index_of(const std::vector<std::string> &events, const std::string &prefix,
                     std::size_t from = 0)
{
    for (std::size_t i = from; i < events.size(); ++i) {
        if (events[i].rfind(prefix, 0) == 0) {
            return i;
        }
    }
    return events.size();
}

TEST(LaunchRun, RunsPartsBackToBackAndPushesEachStartBeforeTiming)
{
    fake_world w;
    w.remote = {
        record_dir{"rehearsal/r0/S1", "S1", 6, {{"slot", "S1"}}, {{"exit", "0"}}, {}, "r0", {}}};
    w.plans = {{"valid"}, {"valid"}};
    ASSERT_EQ(run_launch(e0_options({64, 192}), w.make()), 0);
    ASSERT_EQ(w.argvs.size(), 2u);
    const std::vector<std::string> &a = w.argvs[0];
    EXPECT_EQ(a[0], "/build/fcp_slot");
    EXPECT_EQ(fake_world::arg(a, "--attempt"), "7"); // after attempt 6 of another series
    EXPECT_EQ(fake_world::arg(a, "--n"), "64");
    EXPECT_EQ(fake_world::arg(a, "--out"), "/rec/E0-7");
    EXPECT_EQ(fake_world::arg(a, "--commit"), kCommit);
    EXPECT_EQ(fake_world::arg(a, "--launcher-sha256"), kSha);
    EXPECT_EQ(fake_world::arg(a, "--estimate"), "theta0.txt");
    EXPECT_TRUE(has(a, "--handshake") && has(a, "--rehearsal") && has(a, "--partial"));
    EXPECT_FALSE(has(a, "--following-part")); // the first part of the run checks the load
    const std::vector<std::string> &b = w.argvs[1];
    EXPECT_EQ(fake_world::arg(b, "--attempt"), "8");
    EXPECT_EQ(fake_world::arg(b, "--n"), "192");
    EXPECT_TRUE(has(b, "--following-part"));

    // Each start record is pushed at the handshake, before the reply that lets timing start, and
    // each attempt's files when it ends, before the next attempt.
    const std::size_t run1 = index_of(w.events, "run 7");
    const std::size_t start1 =
        index_of(w.events, "push rehearsal/r1/E0 results/prereg/rehearsal/r1/E0-7 fcp_launch: "
                           "rehearsal E0-7, start record");
    const std::size_t reply1 = index_of(w.events, "reply pushed");
    const std::size_t files1 = index_of(
        w.events, "push rehearsal/r1/E0 results/prereg/rehearsal/r1/E0-7 fcp_launch: rehearsal "
                  "E0-7, its files");
    const std::size_t run2 = index_of(w.events, "run 8");
    EXPECT_LT(run1, start1);
    EXPECT_LT(start1, reply1);
    EXPECT_LT(reply1, files1);
    EXPECT_LT(files1, run2);
    // The launcher's own record of each attempt is in the files pushed.
    const aa::key_values &l = w.files["/rec/E0-7"][kLaunchFile];
    EXPECT_EQ(value_of(l, "commit"), kCommit);
    EXPECT_EQ(value_of(l, "branch"), "rehearsal/r1/E0");
    EXPECT_EQ(value_of(l, "following_part"), "0");
    EXPECT_EQ(value_of(l, "fcp_slot_exit"), "0");
    EXPECT_EQ(value_of(l, "handshake_reached"), "1");
    EXPECT_NE(value_of(l, "start_pushed"), "no");
    EXPECT_EQ(value_of(l, "start_push_s"), "0.250");
    EXPECT_EQ(value_of(l, "record_dir"), "results/prereg/rehearsal/r1/E0-7");
    EXPECT_EQ(value_of(w.files["/rec/E0-8"][kLaunchFile], "following_part"), "1");
    // Every line fcp_slot said, the handshake's aside, goes into the attempt's files.
    EXPECT_EQ(w.texts["/rec/E0-7/fcp_slot-output.txt"],
              "fcp_slot: preflight ok\nfcp_slot: 3 planners planned\n");
    // Blind (§3): no figure of an attempt is said before every attempt of the run is pushed.
    const std::size_t last_push = index_of(w.events, "push rehearsal/r1/E0 "
                                                     "results/prereg/rehearsal/r1/E0-8 fcp_launch: "
                                                     "rehearsal E0-8, its files");
    for (std::size_t i = 0; i < w.events.size(); ++i) {
        if (w.events[i].find("wall_s") != std::string::npos) {
            EXPECT_GT(i, last_push) << w.events[i];
        }
    }
    EXPECT_TRUE(has(w.said, "  E0-7 n 64: valid; wall_s 12.500 (its start push 0.250 s of it), "
                            "peak_rss_bytes 100, largest_ledger_bytes 200"));
}

TEST(LaunchRun, AVoidPartRunsAgainUpToThreeTimes)
{
    fake_world w;
    w.plans = {{"void"}, {"void"}, {"void"}, {"void"}, {"valid"}};
    ASSERT_EQ(run_launch(e0_options({64, 192}), w.make()), 0);
    ASSERT_EQ(w.argvs.size(), 5u);
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(fake_world::arg(w.argvs[static_cast<std::size_t>(i)], "--n"), "64");
        EXPECT_EQ(fake_world::arg(w.argvs[static_cast<std::size_t>(i)], "--attempt"),
                  std::to_string(i + 1));
    }
    EXPECT_TRUE(has(w.said, "fcp_launch: n 64 has had its 3 attempts: no B3m or B4 plan there"));
    EXPECT_EQ(fake_world::arg(w.argvs[3], "--n"), "192");
    EXPECT_EQ(fake_world::arg(w.argvs[4], "--n"), "192");
    EXPECT_EQ(fake_world::arg(w.argvs[4], "--attempt"), "5");
    EXPECT_EQ(w.remote.size(), 5u);

    // A later run finds them all on record: nothing left to run.
    fake_world again;
    again.remote = w.remote;
    ASSERT_EQ(run_launch(e0_options({64, 192}), again.make()), 0);
    EXPECT_TRUE(again.argvs.empty());
    EXPECT_TRUE(has(again.said, "fcp_launch: n 192 has its part on record"));
}

TEST(LaunchRun, AnAttemptThatDoesNotStartStopsTheRunAndPushesNothing)
{
    fake_world w;
    w.plans = {{"nostart"}, {"valid"}};
    EXPECT_EQ(run_launch(e0_options({64, 192}), w.make()), 1);
    EXPECT_EQ(w.argvs.size(), 1u);
    EXPECT_EQ(index_of(w.events, "push"), w.events.size());
    EXPECT_TRUE(w.remote.empty());
    // Its files stay where they were written; a later try of the same number gets a new directory.
    EXPECT_EQ(value_of(w.files["/rec/E0-1"]["preflight.tsv"], "preflight.load_average"), "FAIL");
    // fcp_slot's output is kept beside them, with the attempt's start time (§3: a failed preflight
    // is "logged with its time and output").
    EXPECT_EQ(w.texts["/rec/E0-1/fcp_slot-output.txt"], "fcp_slot: preflight ok\n");
    EXPECT_EQ(value_of(w.files["/rec/E0-1"][kLaunchFile], "started_utc"), "2026-12-17T10:00:00Z");
    EXPECT_EQ(value_of(w.files["/rec/E0-1"][kLaunchFile], "fcp_slot_exit"), "6");
    fake_world again;
    again.dirs.insert("/rec/E0-1");
    again.plans = {{"valid"}, {"valid"}};
    ASSERT_EQ(run_launch(e0_options({64}), again.make()), 0);
    EXPECT_EQ(fake_world::arg(again.argvs[0], "--attempt"), "1");
    EXPECT_EQ(fake_world::arg(again.argvs[0], "--out"), "/rec/E0-1.2");
}

TEST(LaunchRun, AStartRecordThatIsNotPushedTimesNothing)
{
    // The three tries of the start record fail: fcp_slot is told to stop, and times nothing. The
    // attempt is void under (d), the harness's error; its files go when the network is back, and
    // the part is repeated.
    fake_world w;
    w.plans = {{"valid"}, {"valid"}};
    w.push_fail = kPushTries;
    EXPECT_EQ(run_launch(e0_options({64}), w.make()), 0);
    EXPECT_EQ(w.replies, (std::vector<std::string>{"stop", "pushed"}));
    EXPECT_EQ(w.pauses, kPushTries - 1);
    ASSERT_EQ(w.argvs.size(), 2u);
    EXPECT_EQ(value_of(w.files["/rec/E0-1"][kLaunchFile], "start_pushed"), "no");
    EXPECT_TRUE(has(w.said, "fcp_launch: attempt E0-1: void under (d) (exit 4: the start record "
                            "could not be pushed, so nothing was timed (the harness's error))"));
    EXPECT_EQ(fake_world::arg(w.argvs[1], "--attempt"), "2");
    EXPECT_EQ(w.remote.size(), 2u);

    // When its files cannot be pushed either, the run stops for the 24-hour push.
    fake_world down;
    down.plans = {{"valid"}};
    down.push_fail = 2 * kPushTries;
    EXPECT_EQ(run_launch(e0_options({64}), down.make()), 4);
    EXPECT_EQ(down.argvs.size(), 1u);
    EXPECT_TRUE(down.remote.empty());
}

TEST(LaunchRun, FilesThatAreNotPushedStopTheRunAndShowNothing)
{
    fake_world w;
    w.plans = {{"valid"}, {"valid"}};
    hooks h = w.make();
    int pushes = 0;
    const auto push = h.push;
    h.push = [&](const std::string &branch, const std::string &local, const std::string &repo,
                 const std::string &message, std::string &commit, std::string &why) {
        if (++pushes > 1) { // the start record goes; the files do not
            why = "network down";
            return false;
        }
        return push(branch, local, repo, message, commit, why);
    };
    EXPECT_EQ(run_launch(e0_options({64, 192}), h), 4);
    EXPECT_EQ(w.argvs.size(), 1u);
    bool told = false;
    for (const std::string &s : w.said) {
        told = told || s.find("within 24 hours with fcp_launch --rehearsal --series r1 "
                              "--push-record /rec/E0-1") != std::string::npos;
        EXPECT_EQ(s.find("wall_s"), std::string::npos) << s;
    }
    EXPECT_TRUE(told);
    EXPECT_TRUE(has(w.said, "  E0-1 n 64: its files are not pushed, so nothing of it is shown"));
}

TEST(LaunchRun, AnAttemptWithNoEndStopsTheRunAfterItsPush)
{
    fake_world w;
    w.plans = {{"killed"}, {"valid"}};
    EXPECT_EQ(run_launch(e0_options({64, 192}), w.make()), 3);
    EXPECT_EQ(w.argvs.size(), 1u);
    ASSERT_EQ(w.remote.size(), 1u); // its files are pushed all the same
    EXPECT_EQ(value_of(w.files["/rec/E0-1"][kLaunchFile], "fcp_slot_exit"), "signal 9");
    bool said = false;
    for (const std::string &s : w.said) {
        said = said || s.find("no end record (fcp_slot ended on signal 9") != std::string::npos;
    }
    EXPECT_TRUE(said);
    // The next run refuses until the attempt is resolved.
    fake_world again;
    again.remote = w.remote;
    again.plans = {{"valid"}};
    EXPECT_EQ(run_launch(e0_options({64, 192}), again.make()), 2);
    EXPECT_TRUE(again.argvs.empty());

    // Ctrl-C stops the attempt, not the launcher: its files are pushed, and E0 ends there.
    fake_world ctrl_c;
    ctrl_c.plans = {{"sigint"}, {"valid"}};
    EXPECT_EQ(run_launch(e0_options({64, 192}), ctrl_c.make()), 3);
    EXPECT_EQ(ctrl_c.argvs.size(), 1u);
    ASSERT_EQ(ctrl_c.remote.size(), 1u);
    EXPECT_TRUE(has(ctrl_c.said, "fcp_launch: attempt E0-1: stopped, not under (d) (SIGINT ended "
                                 "fcp_slot: Ctrl-C, or another process)"));
    fake_world after;
    after.remote = ctrl_c.remote;
    EXPECT_EQ(run_launch(e0_options({64, 192}), after.make()), 2);
    EXPECT_TRUE(after.argvs.empty());
}

TEST(LaunchRun, RefusesWhenTheCheckoutOrTheRecordsSaySo)
{
    fake_world dirty;
    dirty.checkout_ok = false;
    EXPECT_EQ(run_launch(e0_options({64}), dirty.make()), 2);
    EXPECT_TRUE(dirty.argvs.empty());
    EXPECT_TRUE(has(dirty.said,
                    "fcp_launch: refusing to start: the checkout's tracked files have changes"));

    fake_world ended;
    ended.remote = {part_record(1, 64, "stopped")};
    EXPECT_EQ(run_launch(e0_options({64, 192}), ended.make()), 2);
    EXPECT_TRUE(ended.argvs.empty());

    fake_world norecords;
    norecords.dirs.clear();
    EXPECT_EQ(run_launch(e0_options({64}), norecords.make()), 2);
}

TEST(LaunchRun, AnSSlotRunsOneAttemptAndCountsItsAttempts)
{
    options o;
    o.rehearsal = true;
    o.series = "r1";
    o.slot_set = true;
    o.slot = slot_id::s1;
    o.list = "s1.tsv";
    o.records = "/rec";
    o.fcp_slot = "/build/fcp_slot";
    fake_world w;
    w.plans = {{"void_bc"}};
    ASSERT_EQ(run_launch(o, w.make()), 0);
    ASSERT_EQ(w.argvs.size(), 1u);
    EXPECT_EQ(fake_world::arg(w.argvs[0], "--list"), "s1.tsv");
    EXPECT_EQ(fake_world::arg(w.argvs[0], "--n"), "");
    EXPECT_FALSE(has(w.argvs[0], "--following-part"));
    EXPECT_TRUE(has(w.said, "fcp_launch: attempt S1-1: void under (b) or (c) (void.tsv: "
                            "void_b_or_c 1)"));
    // Two more void attempts, and the slot has had its three.
    for (int i = 0; i < 2; ++i) {
        fake_world next;
        next.remote = w.remote;
        next.plans = {{"void_bc"}};
        ASSERT_EQ(run_launch(o, next.make()), 0);
        w.remote = next.remote;
    }
    fake_world last;
    last.remote = w.remote;
    EXPECT_EQ(run_launch(o, last.make()), 2);
    EXPECT_TRUE(last.argvs.empty());
}

TEST(LaunchRun, SmokeTouchesNoGit)
{
    fake_world w;
    w.git_forbidden = true;
    w.plans = {{"valid"}, {"valid"}};
    options o = e0_options({64, 192});
    o.smoke = true;
    o.series.clear();
    o.pass.emplace_back("--smoke");
    ASSERT_EQ(run_launch(o, w.make()), 0);
    EXPECT_EQ(w.argvs.size(), 2u);
    EXPECT_EQ(fake_world::arg(w.argvs[0], "--commit"), "");
    EXPECT_TRUE(has(w.argvs[0], "--smoke"));
    EXPECT_EQ(value_of(w.files["/rec/E0-1"][kLaunchFile], "start_pushed"), "smoke");
    EXPECT_EQ(value_of(w.files["/rec/E0-1"][kLaunchFile], "mode"), "rehearsal smoke");
}

TEST(LaunchRun, PushRecordPushesAnAttemptAsItIs)
{
    fake_world w;
    w.files["/rec/E0-5"]["start.tsv"] = {{"slot", "E0"}, {"attempt", "5"}, {"n", "192"}};
    options o;
    o.rehearsal = true;
    o.series = "r1";
    o.push_record = "/rec/E0-5";
    w.push_fail = 1; // tried again, as a run's pushes are
    ASSERT_EQ(run_push_record(o, w.make()), 0);
    EXPECT_LT(index_of(w.events, "checkout"),
              index_of(w.events, "push rehearsal/r1/E0 results/prereg/rehearsal/r1/E0-5"));
    EXPECT_TRUE(has(w.events, "push rehearsal/r1/E0 results/prereg/rehearsal/r1/E0-5 fcp_launch: "
                              "rehearsal E0-5, its files (--push-record)"));
    EXPECT_EQ(w.pauses, 1);
    EXPECT_NE(value_of(w.files["/rec/E0-5"][kLaunchFile], "pushed_by"), "");
    // No start record: not an attempt's directory.
    fake_world none;
    o.push_record = "/rec/E0-9";
    EXPECT_EQ(run_push_record(o, none.make()), 2);
    // A directory whose launch.tsv names another series, or a smoke run's.
    fake_world other;
    other.files["/rec/E0-6"]["start.tsv"] = {{"slot", "E0"}, {"attempt", "6"}};
    other.files["/rec/E0-6"][kLaunchFile] = {
        {"mode", "rehearsal"}, {"series", "r2"}, {"branch", "rehearsal/r2/E0"}};
    o.push_record = "/rec/E0-6";
    EXPECT_EQ(run_push_record(o, other.make()), 2);
    EXPECT_EQ(index_of(other.events, "push"), other.events.size());
    other.files["/rec/E0-6"][kLaunchFile] = {{"mode", "rehearsal smoke"}, {"series", "-"}};
    EXPECT_EQ(run_push_record(o, other.make()), 2);
}

// ---- The real hooks --------------------------------------------------------------------------

// A temporary directory, removed with everything in it.
struct temp_dir {
    std::string path;
    temp_dir()
    {
        const char *t = std::getenv("TMPDIR");
        std::string tmpl =
            std::string(t != nullptr && *t != '\0' ? t : "/tmp") + "/fcp_launch_test.XXXXXX";
        const char *p = mkdtemp(tmpl.data());
        EXPECT_NE(p, nullptr);
        path = p != nullptr ? p : "";
    }
    ~temp_dir()
    {
        if (!path.empty()) {
            run_process({"/bin/rm", "-rf", path}, {}, "");
        }
    }
    temp_dir(const temp_dir &) = delete;
    temp_dir &operator=(const temp_dir &) = delete;
};

void write_file(const std::string &path, const std::string &text)
{
    std::ofstream f(path, std::ios::binary);
    f << text;
}

TEST(LaunchSystem, RunProcessReadsBothStreams)
{
    const proc_result r =
        run_process({"/bin/sh", "-c", "echo out; echo err >&2; exit 3"}, {{"FCP_X", "1"}}, "");
    EXPECT_TRUE(r.spawned);
    EXPECT_EQ(r.exit, 3);
    EXPECT_EQ(r.out, "out\n");
    EXPECT_EQ(r.err, "err\n");
    const proc_result e =
        run_process({"/bin/sh", "-c", "printf %s \"$FCP_X\""}, {{"FCP_X", "y"}}, "");
    EXPECT_EQ(e.out, "y");
    temp_dir t;
    const proc_result c = run_process({"/bin/pwd", "-P"}, {}, t.path);
    char real[PATH_MAX];
    ASSERT_NE(realpath(t.path.c_str(), real), nullptr);
    EXPECT_EQ(c.out, std::string(real) + "\n");
    const proc_result missing = run_process({"fcp-no-such-program"}, {}, "");
    EXPECT_FALSE(missing.spawned);
}

TEST(LaunchSystem, RunChildRelaysLinesAndAnswersTheHandshake)
{
    temp_dir t;
    const std::string script = t.path + "/child.sh";
    write_file(script, std::string("echo first\necho oops >&2\necho \"") + slot::kStartReadyLine +
                           "\"\nread reply\necho \"got $reply\"\nexit 7\n");
    std::vector<std::string> lines;
    int asked = 0;
    const child_end c = run_child(
        {"/bin/sh", script}, [&](const std::string &l) { lines.push_back(l); },
        [&] {
            ++asked;
            return std::string(slot::kPushedReply);
        });
    EXPECT_TRUE(c.ready);
    EXPECT_EQ(asked, 1);
    EXPECT_EQ(c.exit, 7);
    EXPECT_EQ(c.signal, 0);
    // stderr's lines are kept too (fcp_slot's errors), in no fixed order with stdout's.
    ASSERT_EQ(lines.size(), 3u);
    EXPECT_TRUE(has(lines, "oops"));
    const auto first = std::find(lines.begin(), lines.end(), "first");
    const auto got = std::find(lines.begin(), lines.end(), "got pushed");
    EXPECT_TRUE(first != lines.end() && got != lines.end() && first < got);

    // A child that never reaches the handshake, and one ended by a signal.
    const child_end none = run_child(
        {"/bin/sh", "-c", "echo no; exit 6"}, [](const std::string &) {},
        [] { return std::string("stop"); });
    EXPECT_FALSE(none.ready);
    EXPECT_EQ(none.exit, 6);
    const child_end sig = run_child(
        {"/bin/sh", "-c", "kill -TERM $$"}, [](const std::string &) {},
        [] { return std::string("stop"); });
    EXPECT_EQ(sig.signal, 15);
}

// Git with no global or system configuration, as the tests' store runs it.
const env_list kGitEnv{{"GIT_CONFIG_GLOBAL", "/dev/null"}, {"GIT_CONFIG_NOSYSTEM", "1"}};

proc_result sh(const std::string &cmd, const std::string &cwd)
{
    return run_process({"/bin/sh", "-c", cmd}, kGitEnv, cwd);
}

TEST(LaunchSystem, GitStoreCommitsAndPushesToABareRemote)
{
    if (!run_process({"git", "--version"}, {}, "").spawned) {
        GTEST_SKIP() << "no git";
    }
    temp_dir t;
    const std::string remote = t.path + "/remote.git", work = t.path + "/work";
    ASSERT_EQ(sh("git init -q --bare remote.git && git init -q -b main work", t.path).exit, 0);
    ASSERT_EQ(sh("git config user.name Test && "
                 "git config user.email 1+test@users.noreply.github.com && "
                 "git config commit.gpgsign false && echo hello > README && git add README && "
                 "git commit -q -m first && git remote add origin ../remote.git && "
                 "git push -q origin main",
                 work)
                  .exit,
              0);
    const std::string main_commit = sh("git rev-parse HEAD", work).out.substr(0, 40);

    git_store g;
    g.repo = work;
    g.env = kGitEnv;
    g.provenance = FCP_PROVENANCE_SCRIPT;
    std::string commit, why;
    ASSERT_TRUE(g.checkout(commit, why)) << why;
    EXPECT_EQ(commit, main_commit);
    std::vector<record_dir> records;
    ASSERT_TRUE(g.records(records, why)) << why;
    EXPECT_TRUE(records.empty());

    // The start record, then the attempt's files on top of it. Finder's .DS_Store is not pushed.
    const std::string local = t.path + "/E0-1";
    ASSERT_EQ(mkdir(local.c_str(), 0755), 0);
    write_file(local + "/start.tsv", "key\tvalue\nslot\tE0\nattempt\t1\nn\t64\n");
    write_file(local + "/.DS_Store", std::string("\0\0\0\1Bud1", 8));
    std::string first;
    ASSERT_TRUE(
        g.push("rehearsal/t/E0", local, "results/prereg/rehearsal/t/E0-1", "start", first, why))
        << why;
    write_file(local + "/end.tsv", "key\tvalue\nn\t64\nstarted\t1\ndone\t1\nexit\t0\n");
    write_file(local + "/void.tsv", "key\tvalue\nvoid_d\tno\n");
    std::string second;
    ASSERT_TRUE(
        g.push("rehearsal/t/E0", local, "results/prereg/rehearsal/t/E0-1", "files", second, why))
        << why;
    // The same files again: nothing new to commit.
    std::string again;
    ASSERT_TRUE(
        g.push("rehearsal/t/E0", local, "results/prereg/rehearsal/t/E0-1", "files", again, why))
        << why;
    EXPECT_EQ(again, second);
    const std::string chain =
        sh("git --git-dir remote.git log --format=%H rehearsal/t/E0", t.path).out;
    EXPECT_EQ(chain, second + "\n" + first + "\n" + main_commit + "\n");
    const std::string tree =
        sh("git --git-dir remote.git ls-tree -r --name-only rehearsal/t/E0", t.path).out;
    EXPECT_EQ(tree, "README\nresults/prereg/rehearsal/t/E0-1/end.tsv\n"
                    "results/prereg/rehearsal/t/E0-1/start.tsv\n"
                    "results/prereg/rehearsal/t/E0-1/void.tsv\n");
    // The checkout's own tree and index are untouched.
    EXPECT_EQ(sh("git status --porcelain", work).out, "");
    EXPECT_EQ(sh("git ls-files", work).out, "README\n");
    EXPECT_EQ(sh("git rev-parse HEAD", work).out.substr(0, 40), main_commit);

    records.clear();
    ASSERT_TRUE(g.records(records, why)) << why;
    ASSERT_EQ(records.size(), 1u);
    EXPECT_EQ(records[0].branch, "rehearsal/t/E0");
    EXPECT_EQ(records[0].series, "t");
    EXPECT_EQ(records[0].slot, "E0");
    EXPECT_EQ(records[0].attempt, 1);
    judged j;
    ASSERT_TRUE(judge(records[0], j, why)) << why;
    EXPECT_EQ(j.what, outcome::valid);
    EXPECT_EQ(j.n, 64u);

    // Someone else moves the branch on: the push is not a fast-forward and fails, until the
    // records are read again.
    const std::string other =
        sh("GIT_AUTHOR_NAME=o GIT_AUTHOR_EMAIL=2+o@users.noreply.github.com GIT_COMMITTER_NAME=o "
           "GIT_COMMITTER_EMAIL=2+o@users.noreply.github.com git --git-dir remote.git "
           "commit-tree " +
               second + "^{tree} -p " + second + " -m other",
           t.path)
            .out.substr(0, 40);
    ASSERT_EQ(
        sh("git --git-dir remote.git update-ref refs/heads/rehearsal/t/E0 " + other, t.path).exit,
        0);
    const std::string local2 = t.path + "/E0-2";
    ASSERT_EQ(mkdir(local2.c_str(), 0755), 0);
    write_file(local2 + "/start.tsv", "key\tvalue\nslot\tE0\nattempt\t2\nn\t192\n");
    std::string third;
    EXPECT_FALSE(
        g.push("rehearsal/t/E0", local2, "results/prereg/rehearsal/t/E0-2", "start", third, why));
    records.clear();
    ASSERT_TRUE(g.records(records, why)) << why;
    // A file that is not a record's is refused, not pushed.
    write_file(local2 + "/notes.md", "mine\n");
    EXPECT_FALSE(
        g.push("rehearsal/t/E0", local2, "results/prereg/rehearsal/t/E0-2", "start", third, why));
    EXPECT_NE(why.find("notes.md is not a record file"), std::string::npos) << why;
    std::remove((local2 + "/notes.md").c_str());
    EXPECT_TRUE(
        g.push("rehearsal/t/E0", local2, "results/prereg/rehearsal/t/E0-2", "start", third, why))
        << why;
    // A directory on record with another start record is never written over.
    EXPECT_FALSE(
        g.push("rehearsal/t/E0", local2, "results/prereg/rehearsal/t/E0-1", "start", third, why));
    EXPECT_NE(why.find("another start record"), std::string::npos) << why;

    // The provenance check refuses a record that holds a student-ID-shaped string, and nothing
    // is pushed.
    const std::string local3 = t.path + "/E0-3";
    ASSERT_EQ(mkdir(local3.c_str(), 0755), 0);
    write_file(local3 + "/start.tsv", "key\tvalue\nnote\t" + std::string("z") + "1234567\n");
    std::string fourth;
    EXPECT_FALSE(
        g.push("rehearsal/t/E0", local3, "results/prereg/rehearsal/t/E0-3", "start", fourth, why));
    EXPECT_NE(why.find("check_provenance"), std::string::npos) << why;
    EXPECT_EQ(sh("git --git-dir remote.git rev-parse rehearsal/t/E0", t.path).out.substr(0, 40),
              third);

    // A push that reached the remote though git called it failed: the next try finds it there
    // and adds nothing.
    const std::string local4 = t.path + "/E0-4";
    ASSERT_EQ(mkdir(local4.c_str(), 0755), 0);
    write_file(local4 + "/start.tsv", "key\tvalue\nslot\tE0\nattempt\t4\nn\t245\n");
    std::string fifth;
    ASSERT_TRUE(
        g.push("rehearsal/t/E0", local4, "results/prereg/rehearsal/t/E0-4", "start", fifth, why))
        << why;
    ASSERT_EQ(sh("git update-ref refs/fcp/origin/rehearsal/t/E0 " + third, work).exit, 0);
    g.tried["rehearsal/t/E0"] = fifth;
    std::string retried;
    ASSERT_TRUE(
        g.push("rehearsal/t/E0", local4, "results/prereg/rehearsal/t/E0-4", "start", retried, why))
        << why;
    EXPECT_EQ(retried, fifth);
    EXPECT_EQ(sh("git --git-dir remote.git rev-parse rehearsal/t/E0", t.path).out.substr(0, 40),
              fifth);

    // A checkout with changes, or without a noreply identity, is refused.
    write_file(work + "/README", "changed\n");
    git_store dirty = g;
    EXPECT_FALSE(dirty.checkout(commit, why));
    EXPECT_NE(why.find("tracked files"), std::string::npos) << why;
    ASSERT_EQ(sh("git checkout -q README && git config user.email someone@example.com", work).exit,
              0);
    git_store named = g;
    EXPECT_FALSE(named.checkout(commit, why));
    EXPECT_NE(why.find("noreply"), std::string::npos) << why;
    // The identity commit-tree takes: an author address set apart from user.email counts.
    ASSERT_EQ(sh("git config user.email 1+test@users.noreply.github.com", work).exit, 0);
    git_store author = g;
    author.env.emplace_back("GIT_AUTHOR_EMAIL", "someone@example.com");
    EXPECT_FALSE(author.checkout(commit, why));
    EXPECT_NE(why.find("noreply"), std::string::npos) << why;
    // A commit the remote does not hold would be published by a new record branch.
    ASSERT_EQ(sh("echo local > LOCAL && git add LOCAL && git commit -q -m local", work).exit, 0);
    git_store ahead = g;
    EXPECT_FALSE(ahead.checkout(commit, why));
    EXPECT_NE(why.find("push it first"), std::string::npos) << why;

    // A series merged into main, its branch deleted: its attempts are read from the commit run
    // from, and their numbers are not used again.
    ASSERT_EQ(sh("git reset -q --hard HEAD~1 && git fetch -q origin rehearsal/t/E0 && "
                 "git merge -q --ff-only FETCH_HEAD && git push -q origin main && "
                 "git push -q origin :rehearsal/t/E0",
                 work)
                  .exit,
              0);
    git_store merged;
    merged.repo = work;
    merged.env = kGitEnv;
    merged.provenance = FCP_PROVENANCE_SCRIPT;
    ASSERT_TRUE(merged.checkout(commit, why)) << why;
    records.clear();
    ASSERT_TRUE(merged.records(records, why)) << why;
    ASSERT_EQ(records.size(), 3u); // E0-1, E0-2 and E0-4
    for (const record_dir &r : records) {
        EXPECT_EQ(r.branch, "HEAD");
        EXPECT_EQ(r.series, "t");
    }
    EXPECT_EQ(next_attempt(records), 5);
    EXPECT_NE(sh("git rev-parse --verify -q refs/fcp/origin/rehearsal/t/E0", work).exit, 0);
}

} // namespace
