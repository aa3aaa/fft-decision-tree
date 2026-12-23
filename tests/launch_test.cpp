// fcp_launch, the launcher (bench/launch.hpp, docs/launch.md): its arguments, its reading of the
// records, its plans for S, E and T slots and for E0's and T0's parts, and its runs on fake hooks
// (a fake fcp_slot, a fake remote). Then the real hooks: a child through posix_spawn with the
// handshake, and git's plumbing against a bare repository in a temporary directory, which the
// tests make and remove. Nothing here times anything or runs fcp_slot.
#include "launch.hpp"
#include "launch_git.hpp"
#include "launch_temp.hpp"
#include "settle.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <ctime>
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
    EXPECT_EQ(s.watchdog_s, kRehearsalWatchdogS);
    options dog;
    ASSERT_EQ(parse({"--rehearsal", "--series", "r1", "--slot", "S2", "--list", "l.tsv",
                     "--records", "rec", "--watchdog-s", "190.5"},
                    dog, why),
              command::run)
        << why;
    EXPECT_EQ(dog.watchdog_s, 190.5);
    EXPECT_TRUE(dog.pass.empty()); // the launcher passes it on itself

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

TEST(LaunchArgs, EvalModeTakesNoOptionOfTheSlots)
{
    options o;
    std::string why;
    EXPECT_EQ(parse({"--eval", "--status"}, o, why), command::status);
    EXPECT_EQ(o.remote, "origin");
    o = {};
    EXPECT_EQ(parse({"--status", "--remote", "up", "--eval"}, o, why), command::status);
    EXPECT_EQ(o.remote, "up");
    o = {};
    EXPECT_EQ(parse({"--eval", "--slot", "S2", "--records", "r", "--fcp-slot", "f"}, o, why),
              command::run);
    EXPECT_EQ(branch_of(o), "raw/S2");
    EXPECT_EQ(repo_dir_of(o, slot_id::s2, 7), "results/raw/S2-7");
    o = {};
    EXPECT_EQ(parse({"--eval", "--slot", "E0", "--records", "r", "--parts", "20"}, o, why),
              command::run);
    EXPECT_EQ(o.parts, 20);
    o = {};
    EXPECT_EQ(parse({"--eval", "--push-record", "r"}, o, why), command::push_record);
    o = {};
    EXPECT_EQ(parse({"--eval", "--slot", "T1", "--check-list", "l"}, o, why), command::check_list);
    EXPECT_EQ(o.check_list, "l");
    EXPECT_EQ(o.slot, slot_id::t1);
    o = {};
    EXPECT_EQ(parse({"--eval", "--settle", "S2-4"}, o, why), command::settle);
    EXPECT_EQ(o.settle, "S2-4");
    o = {};
    EXPECT_EQ(parse({"--eval", "--settle", "S2-4", "--as", "power", "--evidence", "a b"}, o, why),
              command::settle);
    EXPECT_EQ(o.settle_as, "power");
    EXPECT_EQ(o.evidence, "a b");
    for (const std::vector<std::string> &args : std::vector<std::vector<std::string>>{
             {"--eval"},
             {"--eval", "--check-list", "l"},
             {"--eval", "--check-list", "l", "--slot", "S1"},
             {"--eval", "--check-list", "l", "--slot", "E0"},
             {"--eval", "--check-list", "", "--slot", "E1"},
             {"--eval", "--slot", "E1", "--check-list"},
             {"--eval", "--check-list", "l", "--slot", "E1", "--records", "r"},
             {"--eval", "--check-list", "l", "--slot", "E1", "--fcp-slot", "f"},
             {"--eval", "--check-list", "l", "--slot", "E1", "--push-record", "r"},
             {"--eval", "--check-list", "l", "--slot", "E1", "--status"},
             {"--eval", "--check-list", "l", "--slot", "E1", "--list", "l"},
             {"--rehearsal", "--check-list", "l", "--slot", "E1"},
             {"--eval", "--settle"},
             {"--eval", "--settle", ""},
             {"--eval", "--settle", "S2-4", "--as", "power"},
             {"--eval", "--settle", "S2-4", "--evidence", "e"},
             {"--eval", "--as", "power", "--evidence", "e"},
             {"--eval", "--settle", "S2-4", "--status"},
             {"--eval", "--settle", "S2-4", "--slot", "S2"},
             {"--eval", "--settle", "S2-4", "--records", "r"},
             {"--eval", "--settle", "S2-4", "--push-record", "r"},
             {"--eval", "--settle", "S2-4", "--fcp-slot", "f"},
             {"--eval", "--settle", "S2-4", "--parts", "1"},
             {"--eval", "--settle", "T1-9", "--slot", "T1", "--check-list", "l"},
             {"--rehearsal", "--settle", "S2-4"},
             {"--rehearsal", "--series", "r1", "--push-record", "r", "--as", "power"},
             {"--status"},
             {"--rehearsal", "--status"},
             {"--rehearsal", "--eval", "--status"},
             {"--eval", "--slot", "S1"},
             {"--eval", "--records", "r"},
             {"--eval", "--slot", "S1", "--records", "r", "--list", "l"},
             {"--eval", "--slot", "E0", "--records", "r", "--n", "64"},
             {"--eval", "--slot", "E0", "--records", "r", "--estimate", "t"},
             {"--eval", "--slot", "E0", "--records", "r", "--partial"},
             {"--eval", "--slot", "S1", "--records", "r", "--max-load15", "9"},
             {"--eval", "--slot", "S1", "--records", "r", "--watchdog-s", "600"},
             {"--eval", "--slot", "S1", "--records", "r", "--smoke"},
             {"--eval", "--slot", "S1", "--records", "r", "--series", "r1"},
             {"--eval", "--slot", "S1", "--records", "r", "--parts", "2"},
             {"--eval", "--slot", "E0", "--records", "r", "--parts", "0"},
             {"--eval", "--slot", "S1", "--records", "r", "--push-record", "r"},
             {"--eval", "--push-record", "r", "--fcp-slot", "f"},
             {"--rehearsal", "--series", "r1", "--slot", "E0", "--n", "64", "--records", "r",
              "--estimate", "t", "--parts", "2"},
             {"--eval", "--status", "--slot", "S1"},
             {"--eval", "--status", "--list", "l"},
             {"--eval", "--status", "--n", "64"},
             {"--eval", "--status", "--records", "r"},
             {"--eval", "--status", "--series", "r1"},
             {"--eval", "--status", "--push-record", "r"},
             {"--eval", "--status", "--fcp-slot", "f"},
             {"--eval", "--status", "--watchdog-s", "600"},
             {"--eval", "--status", "--smoke"},
             {"--eval", "--status", "--partial"},
             {"--eval", "--status", "--remote", "a:b"}}) {
        options x;
        why.clear();
        EXPECT_EQ(parse(args, x, why), command::usage) << args.back();
        EXPECT_NE(why, "");
    }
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
                                  "--following-part", "--launcher-sha256", "--heartbeat-fd"}) {
        refused(with(e0, {"--n", "64", own}), "the launcher's to set");
    }
    refused(with(e0, {"--n", "64", "--frobnicate"}), "unknown");
    refused(with(e0, {"--n", "64", "--remote", "a/b"}), "remote");
    refused({"--rehearsal", "--series", "r1", "--push-record", "d", "--slot", "E0"},
            "--push-record takes");
    refused({"--rehearsal", "--push-record", "d"}, "--push-record takes");
    refused({"--rehearsal", "--series", "r1", "--push-record", "d", "--watchdog-s", "600"},
            "--push-record takes");
    for (const std::string bad : {"0", "9.5", "119", "86401", "x", "", "nan"}) {
        refused(with(e0, {"--n", "64", "--watchdog-s", bad}), "from 120 to 86400");
    }
    // A wait for a quiet Mac beats once per window, well inside the least watchdog's time.
    EXPECT_EQ(kMinWatchdogS, 120);
    EXPECT_GE(kMinWatchdogS, 4 * kQuietWindowS);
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
    EXPECT_NE(u.why.find("--push-record"), std::string::npos) << u.why;
    // The harness's own errors are (d): a file it could not write (exit 3), a start record the
    // launcher could not push (exit 4, nothing timed).
    judged h3 = judge_of(part_record(8, 192, "harness"));
    EXPECT_EQ(h3.what, outcome::void_d);
    EXPECT_NE(h3.why.find("exit 3"), std::string::npos);
    judged h4 = judge_of(part_record(9, 192, "nopush"));
    EXPECT_EQ(h4.what, outcome::void_d);
    EXPECT_NE(h4.why.find("start record could not be pushed"), std::string::npos);
    // SIGINT is never the system's: Ctrl-C or another process stopped it, not under (d). Other
    // signals take rule (d)'s check, whose verdict launch.tsv holds.
    judged ci = judge_of(part_record(10, 192, "sigint"));
    EXPECT_EQ(ci.what, outcome::stopped);
    EXPECT_NE(ci.why.find("SIGINT"), std::string::npos);
    judged k = judge_of(part_record(11, 192, "killed"));
    EXPECT_EQ(k.what, outcome::unresolved);
    EXPECT_NE(k.why.find("no verdict"), std::string::npos) << k.why;
    record_dir checked = part_record(12, 192, "killed");
    checked.launch.insert(checked.launch.end(),
                          {{"rule_d", "d"}, {"rule_d_why", "a memory kill (per-process-limit)"}});
    judged kd = judge_of(checked);
    EXPECT_EQ(kd.what, outcome::void_d);
    EXPECT_EQ(kd.why, "rule (d)'s check: a memory kill (per-process-limit)");
    checked.launch.back().second = "it names zsh as the sender";
    checked.launch[checked.launch.size() - 2].second = "stopped";
    EXPECT_EQ(judge_of(checked).what, outcome::stopped);
    checked.launch[checked.launch.size() - 2].second = "unresolved";
    judged ku = judge_of(checked);
    EXPECT_EQ(ku.what, outcome::unresolved);
    EXPECT_NE(ku.why.find("a person reads rule-d.tsv"), std::string::npos) << ku.why;
    // The watchdog's stop is the harness's (d), whatever signal it took; so is an exit with no
    // end record.
    record_dir dog = part_record(13, 192, "none");
    dog.launch = {{"fcp_slot_exit", "signal 9"}, {"watchdog_s", "600.000"}, {"watchdog", "fired"}};
    judged jd = judge_of(dog);
    EXPECT_EQ(jd.what, outcome::void_d);
    EXPECT_EQ(jd.why, "the watchdog stopped fcp_slot: no batch ended in 600.000 s (the "
                      "harness's watchdog)");
    dog.launch = {{"fcp_slot_exit", "1"}};
    judged je = judge_of(dog);
    EXPECT_EQ(je.what, outcome::void_d);
    EXPECT_NE(je.why.find("exit 1) with no end record"), std::string::npos) << je.why;
    dog.launch = {{"fcp_slot_exit", "-1"}};
    EXPECT_EQ(judge_of(dog).what, outcome::unresolved);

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

// An attempt that the Mac's power loss cut off, as rule (d)'s check leaves it.
record_dir power_lost(const std::string &slot, int k)
{
    record_dir r;
    r.branch = "raw/" + slot;
    r.slot = slot;
    r.attempt = k;
    r.start = {{"mode", "eval"}, {"slot", slot}, {"attempt", std::to_string(k)}};
    r.launch = {{"mode", "eval"}, {"rule_d", "unresolved"}, {"rule_d_why", "the Mac stopped"}};
    r.rule_d = {{"check", "launcher lost"}, {"kernel_shutdown_reason", "NA"}};
    r.commit = std::string(40, 'c');
    return r;
}

TEST(LaunchRecords, ASettlementNamesACauseAndTheCauseTheOutcome)
{
    const record_dir open = power_lost("S2", 4);
    const judged before = judge_of(open);
    ASSERT_EQ(before.what, outcome::unresolved);
    for (const stop_cause &c : stop_causes()) {
        record_dir r = open;
        r.settled = settled_lines(before, c, "seen", r.commit, "2027-01-03T00:00:00Z", kSha);
        const judged j = judge_of(r);
        EXPECT_EQ(j.what, c.what) << c.name;
        EXPECT_EQ(j.why, std::string("settled by the author: ") + c.text + " (seen)");
        const std::string name = c.name;
        EXPECT_EQ(c.what,
                  name == "person" || name == "unknown" ? outcome::stopped : outcome::void_d);
        // One made by hand that does not fit settles nothing, and says so.
        const auto bad = [&](const std::string &key, const std::string &value) {
            record_dir x = r;
            for (auto &[k, v] : x.settled) {
                v = k == key ? value : v;
            }
            const judged b = judge_of(x);
            EXPECT_EQ(b.what, outcome::unresolved) << key << " " << value;
            EXPECT_NE(b.why.find("S2-4's settled.tsv"), std::string::npos) << b.why;
        };
        bad("slot", "S1");
        bad("attempt", "5");
        bad("cause", "slow");
        bad("outcome", "valid");
        bad("outcome", name_of(c.what == outcome::stopped ? outcome::void_d : outcome::stopped));
        bad("evidence", "");
        // It changes no outcome that the harness or rule (d)'s check found.
        record_dir ended = r;
        ended.end = {{"exit", "0"}};
        ended.voids = {{"void_b_or_c", "0"}};
        EXPECT_EQ(judge_of(ended).what, outcome::valid);
        record_dir found = r;
        found.launch[1].second = "stopped";
        EXPECT_EQ(judge_of(found).what, outcome::stopped);
        EXPECT_EQ(judge_of(found).why, "rule (d)'s check: the Mac stopped");
        found.launch[1].second = "d";
        EXPECT_EQ(judge_of(found).why, "rule (d)'s check: the Mac stopped");
        // An attempt whose files were never pushed is not settled over them.
        record_dir bare = r;
        bare.launch.clear();
        EXPECT_EQ(judge_of(bare).what, outcome::unresolved);
    }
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
                               // killed (SIGKILL after the handshake), sigint (Ctrl-C there),
                               // crash (SIGSEGV there), watchdog (stopped by it there), noend
                               // (exit 1 with no end record)
};

// How the fake fcp_slot ended.
child_end ended(int exit, int sig, bool ready)
{
    child_end c;
    c.exit = exit;
    c.signal = sig;
    c.ready = ready;
    c.pid = ready ? 4242 : 0;
    c.largest_gap_s = 2.5;
    c.beats = 40;
    return c;
}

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
    std::vector<double> watchdogs;          // each run's watchdog_s
    rule_d::after_signal signal_evidence;   // what the signal check finds
    std::vector<std::string> signal_checks; // "pid signal started_utc"
    rule_d::after_loss loss_evidence;       // what the loss check finds
    bool loss_ok = true;
    int loss_checks = 0;
    std::vector<std::string> loss_dirs;
    std::string still_runs; // what the running hook says
    eval_plan plan;         // eval mode's, and why it refuses ("" when it does not)
    std::string plan_refusal;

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
        h.plan_eval = [this](const options &o, const std::string &commit, eval_plan &out,
                             std::string &why) {
            EXPECT_TRUE(o.eval);
            EXPECT_EQ(commit, kCommit);
            events.push_back("plan " + slot::name_of(o.slot));
            out = plan;
            why = plan_refusal;
            return plan_refusal.empty();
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
        h.push_settled = [this](const std::string &branch, const std::string &repo,
                                const aa::key_values &settled, const std::string &message,
                                std::string &commit, std::string &why) {
            events.push_back("push " + branch + " " + repo + " " + message);
            if (push_fail > 0) {
                --push_fail;
                why = "network down";
                return false;
            }
            for (record_dir &r : remote) {
                if (repo ==
                    std::string(kRawRoot) + "/" + r.slot + "-" + std::to_string(r.attempt)) {
                    r.settled = settled;
                }
            }
            commit = std::string(40, 'e');
            return true;
        };
        h.run = [this](const std::vector<std::string> &argv,
                       const std::function<void(const std::string &)> &line,
                       const std::function<std::string()> &ready, double watchdog_s) {
            argvs.push_back(argv);
            watchdogs.push_back(watchdog_s);
            events.push_back("run " + arg(argv, "--attempt"));
            const child_plan c = plans.at(argvs.size() - 1);
            const std::string dir = arg(argv, "--out");
            const std::string slot = arg(argv, "--slot");
            const std::string n = arg(argv, "--n");
            line("fcp_slot: preflight ok");
            if (c.how == "nostart") {
                files[dir]["preflight.tsv"] = {{"preflight.load_average", "FAIL"}};
                return ended(6, 0, false);
            }
            files[dir]["start.tsv"] = {
                {"slot", slot}, {"attempt", arg(argv, "--attempt")}, {"n", n.empty() ? "NA" : n}};
            for (const char *mode : {"eval", "rehearsal"}) {
                if (std::find(argv.begin(), argv.end(), std::string("--") + mode) != argv.end()) {
                    files[dir]["start.tsv"].emplace_back("mode", mode);
                }
            }
            const std::string reply = ready();
            replies.push_back(reply);
            events.push_back("reply " + reply);
            if (reply != "pushed") {
                files[dir]["end.tsv"] = {{"started", "0"}, {"done", "0"}, {"exit", "4"}};
                files[dir]["void.tsv"] = {{"void_d", "no attempt started"}};
                return ended(4, 0, true);
            }
            line("fcp_slot: 3 planners planned");
            if (c.how == "killed") {
                return ended(0, 9, true);
            }
            if (c.how == "sigint") {
                return ended(0, 2, true);
            }
            if (c.how == "crash") {
                return ended(0, 11, true);
            }
            if (c.how == "noend") {
                return ended(1, 0, true);
            }
            if (c.how == "watchdog") {
                child_end w = ended(0, 6, true);
                w.watchdog_fired = true;
                w.largest_gap_s = watchdog_s;
                return w;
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
            return ended(exit, 0, true);
        };
        h.signal_check = [this](long pid, int sig, const std::string &started) {
            signal_checks.push_back(std::to_string(pid) + " " + std::to_string(sig) + " " +
                                    started);
            return signal_evidence;
        };
        h.loss_check = [this](const std::string &dir, const aa::key_values &,
                              rule_d::after_loss &out, std::string &why) {
            ++loss_checks;
            loss_dirs.push_back(dir);
            out = loss_evidence;
            why = "the Mac's boot time cannot be read";
            return loss_ok;
        };
        h.running = [this](const aa::key_values &) { return still_runs; };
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
    // The watchdog: fcp_slot beats on descriptor 3, and the run listens for kRehearsalWatchdogS.
    EXPECT_EQ(fake_world::arg(a, "--heartbeat-fd"), "3");
    EXPECT_EQ(fake_world::arg(a, "--watchdog-s"), "3600.000");
    EXPECT_EQ(w.watchdogs, (std::vector<double>{kRehearsalWatchdogS, kRehearsalWatchdogS}));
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
    EXPECT_EQ(value_of(l, "fcp_slot_pid"), "4242");
    EXPECT_EQ(value_of(l, "watchdog_s"), "3600.000");
    EXPECT_EQ(value_of(l, "watchdog"), "no");
    EXPECT_EQ(value_of(l, "largest_heartbeat_gap_s"), "2.500");
    EXPECT_EQ(value_of(l, "heartbeats"), "40");
    EXPECT_EQ(value_of(l, "rule_d"), ""); // it ended: no check
    EXPECT_TRUE(w.signal_checks.empty());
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
                            "peak_rss_bytes 100, largest_ledger_bytes 200, "
                            "largest_heartbeat_gap_s 2.500"));
}

TEST(LaunchRun, TheWatchdogsStopIsVoidUnderDAndThePartRunsAgain)
{
    fake_world w;
    w.plans = {{"watchdog"}, {"valid"}, {"valid"}};
    options o = e0_options({64, 192});
    o.watchdog_s = 120;
    ASSERT_EQ(run_launch(o, w.make()), 0);
    ASSERT_EQ(w.argvs.size(), 3u);
    EXPECT_EQ(fake_world::arg(w.argvs[0], "--watchdog-s"), "120.000");
    EXPECT_EQ(fake_world::arg(w.argvs[1], "--n"), "64"); // the void part again
    const aa::key_values &l = w.files["/rec/E0-1"][kLaunchFile];
    EXPECT_EQ(value_of(l, "watchdog"), "fired");
    EXPECT_EQ(value_of(l, "fcp_slot_exit"), "signal 6");
    EXPECT_EQ(value_of(l, "largest_heartbeat_gap_s"), "120.000");
    EXPECT_TRUE(w.signal_checks.empty()); // the watchdog's own stop needs no system report
    EXPECT_TRUE(has(w.said, "fcp_launch: the watchdog stopped fcp_slot: no batch ended in "
                            "120.000 s"));
    EXPECT_TRUE(has(w.said, "fcp_launch: attempt E0-1: void under (d) (the watchdog stopped "
                            "fcp_slot: no batch ended in 120.000 s (the harness's watchdog))"));
}

TEST(LaunchRun, RuleDsCheckJudgesASignalFromTheSystemsReports)
{
    // A crash report of fcp_slot's own pid that names itself: the harness's error, (d).
    fake_world crash;
    crash.plans = {{"crash"}, {"valid"}, {"valid"}};
    rule_d::crash_report r;
    r.file = "fcp_slot-2026-12-17-210000.ips";
    r.proc = "fcp_slot";
    r.pid = 4242;
    r.signal = "SIGSEGV";
    r.exception = "EXC_BAD_ACCESS";
    r.by_proc = "exc handler";
    r.by_pid = 4242;
    crash.signal_evidence.crashes = {r};
    ASSERT_EQ(run_launch(e0_options({64, 192}), crash.make()), 0);
    ASSERT_EQ(crash.signal_checks, (std::vector<std::string>{"4242 11 2026-12-17T10:00:00Z"}));
    EXPECT_EQ(value_of(crash.files["/rec/E0-1"][kLaunchFile], "rule_d"), "d");
    const aa::key_values &ev = crash.files["/rec/E0-1"][kRuleDFile];
    EXPECT_EQ(value_of(ev, "check"), "signal");
    EXPECT_EQ(value_of(ev, "signal"), "11");
    EXPECT_EQ(value_of(ev, "crash_report"), "fcp_slot-2026-12-17-210000.ips fcp_slot pid 4242, "
                                            "SIGSEGV, sent by exc handler pid 4242");
    EXPECT_EQ(crash.argvs.size(), 3u); // the void part ran again

    // A memory kill: (d).
    fake_world jetsam;
    jetsam.plans = {{"killed"}, {"valid"}, {"valid"}};
    jetsam.signal_evidence.jetsam_file = "JetsamEvent-2026-12-17-210000.ips";
    jetsam.signal_evidence.jetsam_reason = "per-process-limit";
    ASSERT_EQ(run_launch(e0_options({64, 192}), jetsam.make()), 0);
    EXPECT_NE(value_of(jetsam.files["/rec/E0-1"][kLaunchFile], "rule_d_why")
                  .find("a memory kill (per-process-limit)"),
              std::string::npos);

    // A crash report naming another process as the sender: stopped, not under (d).
    fake_world other;
    other.plans = {{"crash"}, {"valid"}};
    r.by_proc = "zsh";
    r.by_pid = 777;
    other.signal_evidence.crashes = {r};
    EXPECT_EQ(run_launch(e0_options({64, 192}), other.make()), 3);
    EXPECT_EQ(value_of(other.files["/rec/E0-1"][kLaunchFile], "rule_d"), "stopped");
    EXPECT_EQ(other.argvs.size(), 1u);

    // A crash signal with no report found: unresolved, and the run stops.
    fake_world none;
    none.plans = {{"crash"}, {"valid"}};
    EXPECT_EQ(run_launch(e0_options({64, 192}), none.make()), 3);
    EXPECT_EQ(value_of(none.files["/rec/E0-1"][kLaunchFile], "rule_d"), "unresolved");

    // An exit with no end record is the harness's error, (d), with no check.
    fake_world noend;
    noend.plans = {{"noend"}, {"valid"}, {"valid"}};
    ASSERT_EQ(run_launch(e0_options({64, 192}), noend.make()), 0);
    EXPECT_TRUE(noend.signal_checks.empty());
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
    const aa::key_values &launched = w.files["/rec/E0-1"][kLaunchFile];
    EXPECT_EQ(value_of(launched, "fcp_slot_exit"), "signal 9");
    // Rule (d)'s check found no report of the system's: a person or another process stopped it.
    ASSERT_EQ(w.signal_checks.size(), 1u);
    EXPECT_EQ(w.signal_checks[0], "4242 9 2026-12-17T10:00:00Z");
    EXPECT_EQ(value_of(launched, "rule_d"), "stopped");
    EXPECT_EQ(value_of(w.files["/rec/E0-1"][kRuleDFile], "verdict"), "stopped");
    EXPECT_EQ(value_of(w.files["/rec/E0-1"][kRuleDFile], "jetsam_report"), "none");
    bool said = false;
    for (const std::string &s : w.said) {
        said = said || s.find("E0-1: stopped, not under (d) (rule (d)'s check: fcp_slot ended "
                              "on signal 9 (SIGKILL), with no crash report") != std::string::npos;
    }
    EXPECT_TRUE(said);
    // The next run refuses: E0 ended there.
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

// ---- Eval mode ---------------------------------------------------------------------------------

options eval_options(slot_id s)
{
    options o;
    o.eval = true;
    o.slot_set = true;
    o.slot = s;
    o.records = "/rec";
    o.fcp_slot = "/build/fcp_slot";
    return o;
}

std::string all_said(const fake_world &w)
{
    std::string all;
    for (const std::string &s : w.said) {
        all += s + "\n";
    }
    return all;
}

TEST(LaunchEval, RunsASlotWithWhatTheTagsSay)
{
    fake_world w;
    w.plans = {{"valid"}};
    w.plan.next = 4;
    w.plan.args = {"--list", "/rec/inputs-S1-4/list", "--max-load15", "1.5"};
    w.plan.watchdog_s = 600;
    w.plan.inputs = {{"input_list", "results/prereg/s.tsv at " + kCommit + ", SHA-256 " + kSha}};
    ASSERT_EQ(run_launch(eval_options(slot_id::s1), w.make()), 0) << all_said(w);
    ASSERT_EQ(w.argvs.size(), 1u);
    const std::vector<std::string> &argv = w.argvs[0];
    EXPECT_TRUE(has(argv, "--eval"));
    EXPECT_FALSE(has(argv, "--rehearsal"));
    EXPECT_EQ(std::count(argv.begin(), argv.end(), "--list"), 1);
    EXPECT_EQ(fake_world::arg(argv, "--list"), "/rec/inputs-S1-4/list");
    EXPECT_EQ(fake_world::arg(argv, "--max-load15"), "1.5");
    EXPECT_EQ(fake_world::arg(argv, "--attempt"), "4");
    EXPECT_EQ(fake_world::arg(argv, "--commit"), kCommit);
    EXPECT_EQ(fake_world::arg(argv, "--watchdog-s"), "600.000");
    EXPECT_EQ(w.watchdogs, std::vector<double>{600});
    // The checkout, then what may run, then the start record's push before the timing.
    const std::size_t checkout = index_of(w.events, "checkout", 0),
                      plan = index_of(w.events, "plan S1", 0), run = index_of(w.events, "run 4", 0),
                      start = index_of(w.events,
                                       "push raw/S1 results/raw/S1-4 fcp_launch: eval S1-4, start "
                                       "record",
                                       0),
                      reply = index_of(w.events, "reply pushed", 0),
                      files = index_of(w.events,
                                       "push raw/S1 results/raw/S1-4 fcp_launch: eval S1-4, its "
                                       "files",
                                       0);
    EXPECT_LT(checkout, plan);
    EXPECT_LT(plan, run);
    EXPECT_LT(run, start);
    EXPECT_LT(start, reply);
    EXPECT_LT(reply, files);
    ASSERT_LT(files, w.events.size());
    const aa::key_values launch = w.files["/rec/S1-4"][kLaunchFile];
    EXPECT_EQ(value_of(launch, "mode"), "eval");
    EXPECT_EQ(value_of(launch, "series"), "-");
    EXPECT_EQ(value_of(launch, "branch"), "raw/S1");
    EXPECT_EQ(value_of(launch, "record_dir"), "results/raw/S1-4");
    EXPECT_EQ(value_of(launch, "watchdog_s"), "600.000");
    EXPECT_EQ(value_of(launch, "input_list"), w.plan.inputs[0].second);
    EXPECT_NE(all_said(w).find("a person stops ends S1 with no session"), std::string::npos);
    // Blind: the outcome, and no duration.
    EXPECT_NE(all_said(w).find("S1-4: valid"), std::string::npos);
    EXPECT_EQ(all_said(w).find("wall_s"), std::string::npos);
    EXPECT_EQ(all_said(w).find("12.5"), std::string::npos);
}

TEST(LaunchEval, PartsGoOnWhereTheyStoppedAndStopWhenAsked)
{
    fake_world w;
    w.plans = {{"void"}, {"valid"}, {"valid"}, {"valid"}};
    w.plan.next = 3;
    w.plan.lengths = {100, 200, 300, 400};
    w.plan.on_record = {{slot_id::e0, 1, 100, outcome::valid, ""},
                        {slot_id::e0, 2, 200, outcome::void_d, "why"}};
    w.plan.watchdog_s = 600;
    options o = eval_options(slot_id::e0);
    o.parts = 2;
    ASSERT_EQ(run_launch(o, w.make()), 0) << all_said(w);
    // n 200's second attempt is void and its third runs; n 300 is the second length, the last.
    std::vector<std::string> ran;
    for (const std::vector<std::string> &argv : w.argvs) {
        ran.push_back(fake_world::arg(argv, "--attempt") + ":" + fake_world::arg(argv, "--n"));
    }
    EXPECT_EQ(ran, (std::vector<std::string>{"3:200", "4:200", "5:300"}));
    EXPECT_FALSE(has(w.argvs[0], "--following-part"));
    EXPECT_TRUE(has(w.argvs[1], "--following-part"));
    EXPECT_NE(all_said(w).find("1 of 4 lengths have their part on record"), std::string::npos);
    EXPECT_NE(all_said(w).find("stopping after 2 lengths"), std::string::npos);
    EXPECT_EQ(all_said(w).find("wall_s"), std::string::npos);
}

TEST(LaunchEval, StartsNothingWhenItsPlanRefuses)
{
    fake_world w;
    w.plan_refusal = "S1 comes after something";
    EXPECT_EQ(run_launch(eval_options(slot_id::s1), w.make()), 2);
    EXPECT_NE(all_said(w).find("refusing to start: S1 comes after something"), std::string::npos);
    EXPECT_TRUE(w.argvs.empty());
    EXPECT_TRUE(w.remote.empty());
    fake_world c;
    c.checkout_ok = false;
    EXPECT_EQ(run_launch(eval_options(slot_id::s1), c.make()), 2);
    EXPECT_TRUE(c.argvs.empty());
    hooks none = c.make();
    c.checkout_ok = true;
    none.plan_eval = nullptr;
    EXPECT_EQ(run_launch(eval_options(slot_id::s1), none), 2);
    EXPECT_TRUE(c.argvs.empty());
}

TEST(LaunchEval, PushRecordKeepsTheModesApart)
{
    fake_world w;
    w.plans = {{"valid"}};
    w.plan.next = 1;
    w.plan.watchdog_s = 600;
    hooks h = w.make();
    const auto push = h.push;
    int pushes = 0;
    h.push = [&](const std::string &b, const std::string &l, const std::string &r,
                 const std::string &m, std::string &c, std::string &why) {
        why = "network down";
        return ++pushes == 1 && push(b, l, r, m, c, why); // the start record's alone
    };
    ASSERT_EQ(run_launch(eval_options(slot_id::s1), h), 4);
    EXPECT_NE(all_said(w).find("fcp_launch --eval --push-record /rec/S1-1"), std::string::npos);
    EXPECT_NE(all_said(w).find("S1-1: its files are not pushed"), std::string::npos);

    options o;
    o.push_record = "/rec/S1-1";
    o.rehearsal = true;
    o.series = "r1";
    EXPECT_EQ(run_push_record(o, w.make()), 2);
    EXPECT_NE(all_said(w).find("eval mode's: push it with --eval"), std::string::npos);
    o = {};
    o.push_record = "/rec/S1-1";
    o.eval = true;
    w.events.clear();
    EXPECT_EQ(run_push_record(o, w.make()), 0) << all_said(w);
    EXPECT_LT(index_of(w.events,
                       "push raw/S1 results/raw/S1-1 fcp_launch: eval S1-1, its files "
                       "(--push-record)",
                       0),
              w.events.size());
    // A rehearsal's attempt does not go to eval mode's branches.
    w.files["/rec/S1-1"]["start.tsv"] = {{"mode", "rehearsal"}, {"slot", "S1"}, {"attempt", "1"}};
    EXPECT_EQ(run_push_record(o, w.make()), 2);
    EXPECT_NE(all_said(w).find("not eval mode's"), std::string::npos);
}

TEST(LaunchEval, SettlesAnUnresolvedAttemptOnce)
{
    options o;
    o.eval = true;
    o.settle = "S2-4";
    const auto pushes = [](const fake_world &w) { return index_of(w.events, "push"); };
    const auto last_said = [](const fake_world &w) {
        return w.said.empty() ? std::string() : w.said.back();
    };
    // Without --as it shows the record and the causes, and changes nothing.
    fake_world w;
    w.remote = {power_lost("S1", 3), power_lost("S2", 4)};
    w.remote[0].end = {{"exit", "0"}};
    ASSERT_EQ(run_settle(o, w.make()), 0);
    EXPECT_EQ(pushes(w), w.events.size());
    EXPECT_NE(w.said.at(0).find("S2-4 is unresolved: rule (d)'s check left it"), std::string::npos);
    EXPECT_TRUE(has(w.said, "  kernel_shutdown_reason\tNA"));
    EXPECT_TRUE(has(w.said, "  power\tvoid under (d)\ta power shutdown"));
    EXPECT_TRUE(
        has(w.said, "  person\tstopped, not under (d)\ta person or another process stopped it"));
    // With it, one file is pushed, and tried again as a run's pushes are.
    o.settle_as = "power";
    o.evidence = "the power cut of 3 Jan, 02:10; /Users/someone/log";
    w.push_fail = 1;
    ASSERT_EQ(run_settle(o, w.make()), 0) << last_said(w);
    EXPECT_EQ(w.pauses, 1);
    EXPECT_TRUE(has(w.events, "push raw/S2 results/raw/S2-4 fcp_launch: eval S2-4, settled"));
    const aa::key_values &s = w.remote[1].settled;
    EXPECT_EQ(value_of(s, "cause"), "power");
    EXPECT_EQ(value_of(s, "outcome"), "void under (d)");
    EXPECT_EQ(value_of(s, "evidence"), "the power cut of 3 Jan, 02:10; ~/log");
    EXPECT_EQ(value_of(s, "record_commit"), std::string(40, 'c'));
    EXPECT_EQ(value_of(s, "launcher_sha256"), kSha);
    EXPECT_EQ(judge_of(w.remote[1]).what, outcome::void_d);
    // Not twice, whatever the second says.
    o.settle_as = "person";
    w.events.clear();
    EXPECT_EQ(run_settle(o, w.make()), 2);
    EXPECT_NE(last_said(w).find("S2-4 is void under (d), settled by the author"), std::string::npos)
        << last_said(w);
    EXPECT_EQ(pushes(w), w.events.size());

    const auto refuses = [&](const options &with, const fake_world &from, const std::string &want) {
        fake_world x = from;
        EXPECT_EQ(run_settle(with, x.make()), 2) << want;
        EXPECT_NE(last_said(x).find(want), std::string::npos) << last_said(x);
        EXPECT_EQ(pushes(x), x.events.size()) << want;
    };
    fake_world open;
    open.remote = {power_lost("S2", 4)};
    options with = o;
    with.settle = "S2-5";
    refuses(with, open, "S2-5 is not on record");
    with = o;
    with.settle_as = "slow";
    refuses(with, open, "--as slow is not one of the causes");
    for (const std::string &evidence : {std::string("  "), std::string("a\tb"), std::string("a\nb"),
                                        std::string(kEvidenceMax + 1, 'x')}) {
        with = o;
        with.evidence = evidence;
        refuses(with, open, "--evidence is one line");
    }
    fake_world bad = open;
    bad.checkout_ok = false;
    refuses(o, bad, "tracked files have changes");
    bad = open;
    bad.remote[0].end = {{"exit", "0"}};
    bad.remote[0].voids = {{"void_b_or_c", "0"}};
    refuses(o, bad, "S2-4 is valid: only an unresolved attempt is settled");
    bad = open;
    bad.remote[0].launch.clear();
    refuses(o, bad, "push its directory with --push-record");
    // A file made by hand is not written over.
    bad = open;
    bad.remote[0].settled = {{"cause", "power"}};
    refuses(o, bad, "S2-4's settled.tsv is not that attempt's");
    // A push that keeps failing.
    fake_world down = open;
    down.push_fail = kPushTries;
    EXPECT_EQ(run_settle(o, down.make()), 4);
    EXPECT_TRUE(down.remote[0].settled.empty());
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
    // Its launcher ended with it (no launch.tsv, no end record): rule (d)'s loss check ran before
    // the push, and its verdict is in the files pushed.
    EXPECT_EQ(w.loss_checks, 1);
    EXPECT_EQ(w.loss_dirs, (std::vector<std::string>{"/rec/E0-5"}));
    EXPECT_EQ(value_of(w.files["/rec/E0-5"][kLaunchFile], "rule_d"), "stopped");
    EXPECT_EQ(value_of(w.files["/rec/E0-5"][kRuleDFile], "check"), "launcher lost");
    ASSERT_EQ(w.remote.size(), 1u);
    judged j;
    std::string why;
    ASSERT_TRUE(judge(w.remote[0], j, why)) << why;
    EXPECT_EQ(j.what, outcome::stopped);
    // A panic while the attempt ran: (d).
    fake_world panic;
    panic.files["/rec/E0-5"]["start.tsv"] = {{"slot", "E0"}, {"attempt", "5"}, {"n", "192"}};
    panic.loss_evidence.start = 100;
    panic.loss_evidence.last_write = 150;
    panic.loss_evidence.slack = 600;
    panic.loss_evidence.first_boot = 200;
    panic.loss_evidence.boots = 1;
    panic.loss_evidence.panics = {{"panic-full-2026-12-17-210000.0002.panic", 160}};
    ASSERT_EQ(run_push_record(o, panic.make()), 0);
    EXPECT_EQ(value_of(panic.files["/rec/E0-5"][kLaunchFile], "rule_d"), "d");
    // A try whose launch.tsv was not written keeps its earlier check's verdict.
    fake_world again;
    again.files["/rec/E0-5"]["start.tsv"] = {{"slot", "E0"}, {"attempt", "5"}};
    again.files["/rec/E0-5"][kRuleDFile] = {{"verdict", "d"}, {"why", "a kernel panic"}};
    ASSERT_EQ(run_push_record(o, again.make()), 0);
    EXPECT_EQ(again.loss_checks, 0);
    EXPECT_EQ(value_of(again.files["/rec/E0-5"][kLaunchFile], "rule_d_why"), "a kernel panic");
    // An attempt whose fcp_slot or launcher still runs is not pushed.
    fake_world live;
    live.files["/rec/E0-5"]["start.tsv"] = {{"slot", "E0"}, {"attempt", "5"}};
    live.still_runs = "fcp_launch (pid 7) still runs: push its files once it ends";
    EXPECT_EQ(run_push_record(o, live.make()), 2);
    EXPECT_EQ(live.loss_checks, 0);
    EXPECT_EQ(index_of(live.events, "checkout"), live.events.size());
    // A check that cannot be made refuses, and pushes nothing.
    fake_world blind;
    blind.files["/rec/E0-5"]["start.tsv"] = {{"slot", "E0"}, {"attempt", "5"}, {"n", "192"}};
    blind.loss_ok = false;
    EXPECT_EQ(run_push_record(o, blind.make()), 2);
    EXPECT_EQ(index_of(blind.events, "push"), blind.events.size());
    EXPECT_TRUE(blind.files["/rec/E0-5"][kLaunchFile].empty());
    // An end record: the launcher died after fcp_slot ended, and no check is needed.
    fake_world ended_first;
    ended_first.files["/rec/E0-5"]["start.tsv"] = {{"slot", "E0"}, {"attempt", "5"}};
    ended_first.files["/rec/E0-5"]["end.tsv"] = {{"done", "1"}, {"exit", "0"}};
    ASSERT_EQ(run_push_record(o, ended_first.make()), 0);
    EXPECT_EQ(ended_first.loss_checks, 0);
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
        },
        0);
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
        [] { return std::string("stop"); }, 0);
    EXPECT_FALSE(none.ready);
    EXPECT_EQ(none.exit, 6);
    const child_end sig = run_child(
        {"/bin/sh", "-c", "kill -TERM $$"}, [](const std::string &) {},
        [] { return std::string("stop"); }, 0);
    EXPECT_EQ(sig.signal, 15);
}

double since_s(const timespec &t0)
{
    timespec t1{};
    clock_gettime(CLOCK_MONOTONIC, &t1);
    return static_cast<double>(t1.tv_sec - t0.tv_sec) +
           static_cast<double>(t1.tv_nsec - t0.tv_nsec) / 1e9;
}

void sleep_s(double s)
{
    const timespec t{static_cast<time_t>(s),
                     static_cast<long>((s - static_cast<double>(static_cast<long>(s))) * 1e9)};
    nanosleep(&t, nullptr);
}

TEST(LaunchSystem, TheWatchdogHearsHeartbeatsAndStopsASilentChild)
{
    const auto quiet = [](const std::string &) {};
    const auto pushed = [] { return std::string(slot::kPushedReply); };
    // Heartbeats on descriptor 3 keep it alive; the longest wait is measured.
    const child_end beating = run_child_with(
        {"/bin/sh", "-c", "for i in 1 2 3 4 5 6; do printf b >&3; sleep 0.1; done; exit 0"}, quiet,
        pushed, 2, 0.5);
    EXPECT_FALSE(beating.watchdog_fired);
    EXPECT_EQ(beating.exit, 0);
    EXPECT_EQ(beating.beats, 6u);
    EXPECT_GE(beating.largest_gap_s, 0.05);
    EXPECT_LT(beating.largest_gap_s, 1.5);
    EXPECT_GT(beating.pid, 0);
    // The handshake's push is the launcher's time: the clock restarts at the reply.
    const child_end slow_push = run_child_with(
        {"/bin/sh", "-c",
         std::string("echo \"") + slot::kStartReadyLine + "\"; read r; printf b >&3; exit 0"},
        quiet,
        [] {
            sleep_s(1.6);
            return std::string(slot::kPushedReply);
        },
        0.3, 0.5);
    EXPECT_FALSE(slow_push.watchdog_fired);
    EXPECT_TRUE(slow_push.ready);
    // Silence: SIGABRT, a second past the limit (a heartbeat's resolution). This child takes it
    // as a cue to exit, so no crash report is written.
    const child_end silent =
        run_child_with({"/bin/sh", "-c", "trap 'exit 0' ABRT; while :; do sleep 0.05; done"}, quiet,
                       pushed, 0.3, 5);
    EXPECT_TRUE(silent.watchdog_fired);
    EXPECT_EQ(silent.exit, 0);
    EXPECT_GE(silent.largest_gap_s, 1.3);
    // A child that ignores SIGABRT gets SIGKILL after the grace.
    const child_end deaf = run_child_with(
        {"/bin/sh", "-c", "trap '' ABRT; while :; do sleep 0.05; done"}, quiet, pushed, 0.3, 0.3);
    EXPECT_TRUE(deaf.watchdog_fired);
    EXPECT_EQ(deaf.signal, SIGKILL);
    // A child that beats and ends at once: its end is taken at once, not on the next second.
    const child_end quick =
        run_child_with({"/bin/sh", "-c", "printf b >&3; kill -KILL $$"}, quiet, pushed, 30, 0.5);
    EXPECT_EQ(quick.signal, SIGKILL);
    EXPECT_EQ(quick.beats, 1u);
    EXPECT_LT(quick.largest_gap_s, 0.5);
    // No watchdog: no gap.
    const child_end none = run_child_with({"/bin/sh", "-c", "exit 3"}, quiet, pushed, 0, 1);
    EXPECT_EQ(none.exit, 3);
    EXPECT_EQ(none.largest_gap_s, -1);
    EXPECT_FALSE(none.watchdog_fired);
}

TEST(LaunchSystem, TheWatchdogLeavesAPersonsStopsAndTheLaunchersOwnDelaysAlone)
{
    const auto quiet = [](const std::string &) {};
    const auto pushed = [] { return std::string(slot::kPushedReply); };
    // A child stopped (SIGSTOP, as Ctrl-Z's SIGTSTP) for longer than the limit is not fired at.
    const child_end stopped = run_child_with(
        {"/bin/sh", "-c", "( sleep 1.8; kill -CONT $$ ) & kill -STOP $$; printf b >&3; exit 0"},
        quiet, pushed, 0.3, 0.5);
    EXPECT_FALSE(stopped.watchdog_fired);
    EXPECT_EQ(stopped.exit, 0);
    // Heartbeats that came while the launcher was busy (a slow terminal) are read before it fires.
    const child_end busy = run_child_with(
        {"/bin/sh", "-c",
         "echo x; printf b >&3; sleep 0.2; printf b >&3; sleep 2; printf b >&3; exit 0"},
        [](const std::string &l) {
            if (l == "x") {
                sleep_s(1.8);
            }
        },
        pushed, 0.3, 0.5);
    EXPECT_FALSE(busy.watchdog_fired);
    EXPECT_EQ(busy.exit, 0);
    EXPECT_EQ(busy.beats, 3u);
    // A child that closes its output and goes silent is still the watchdog's.
    const child_end closed = run_child_with(
        {"/bin/sh", "-c", "exec >&- 2>&-; trap 'exit 0' ABRT; while :; do sleep 0.05; done"}, quiet,
        pushed, 0.3, 5);
    EXPECT_TRUE(closed.watchdog_fired);
    // A grandchild that holds the pipes after the child's end does not keep the launcher waiting.
    timespec t0{};
    clock_gettime(CLOCK_MONOTONIC, &t0);
    const child_end held =
        run_child_with({"/bin/sh", "-c", "( sleep 6 ) & exit 4"}, quiet, pushed, 30, 0.5);
    EXPECT_EQ(held.exit, 4);
    EXPECT_FALSE(held.watchdog_fired);
    EXPECT_LT(since_s(t0), 5);
}

// A report as the system writes one: a JSON header line, then the JSON body (made up here).
std::string report(const std::string &proc, long pid, long by_pid, const std::string &by_proc)
{
    return "{\"app_name\":\"" + proc + "\",\"bug_type\":\"309\"}\n{\"procName\":\"" + proc +
           "\",\"pid\":" + std::to_string(pid) +
           ",\"exception\":{\"type\":\"EXC_CRASH\",\"signal\":\"SIGABRT\"},\"termination\":{"
           "\"byProc\":\"" +
           by_proc + "\",\"byPid\":" + std::to_string(by_pid) + "}}";
}

std::string jetsam(long pid, const std::string &name)
{
    return "{\"bug_type\":\"298\"}\n{\"processes\":[{\"pid\":1,\"name\":\"launchd\"},{\"pid\":" +
           std::to_string(pid) + ",\"name\":\"" + name + "\",\"reason\":\"per-process-limit\"}]}";
}

TEST(LaunchSystem, RuleDsChecksReadTheSystemsReports)
{
    temp_dir t;
    report_dirs d;
    d.user = t.path + "/user";
    d.system = t.path + "/system";
    d.install_log = t.path + "/install.log";
    const std::string attempt = t.path + "/E0-3";
    for (const std::string &dir : {d.user, d.system, d.system + "/Retired", attempt}) {
        ASSERT_EQ(mkdir(dir.c_str(), 0700), 0) << dir;
    }
    write_file(d.user + "/fcp_slot-2026-12-17-210000.ips",
               report("fcp_slot", 501, 501, "fcp_slot"));
    write_file(d.user + "/fcp_slot_tests-2026-12-17-210000.ips",
               report("fcp_slot_tests", 502, 502, "fcp_slot_tests"));
    write_file(d.user + "/fcp_slot-2026-12-17-210001.ips", "not a report");
    write_file(d.system + "/Retired/JetsamEvent-2026-12-17-210000.ips", jetsam(503, "fcp_slot"));
    write_file(d.system + "/JetsamEvent-2026-12-17-210001.ips", jetsam(505, "mds_stores"));
    write_file(attempt + "/start.tsv", "key\tvalue\n");
    const long long now = static_cast<long long>(std::time(nullptr));
    int pauses = 0;
    std::vector<std::string> predicates;
    system_view v;
    v.pause = [&](double) { ++pauses; };
    v.now = [now] { return now; };
    v.boot = [now] { return now - 30 * 86400; }; // no restart since the attempts below began
    v.records = [now](std::vector<boot_record> &out) {
        out = {{false, now - 30 * 86400 - 20}, {true, now - 30 * 86400}};
        return true;
    };
    v.shutdown_reason = [] { return std::string("wdog,reset_in_1 ap_restart"); };
    v.log = [&](long long, long long, const std::string &predicate) {
        predicates.push_back(predicate);
        return std::string("2026-12-17 21:00:00.1 Df kernel[0:1] memorystatus: "
                           "killing_specific_process pid 506 [fcp_slot] (vm-pageshortage 0) "
                           "100KB\n");
    };
    const std::string started = rule_d::utc_of(now - 3600); // the reports are newer

    const rule_d::after_signal own = signal_check(d, v, 501, SIGABRT, started, 10);
    ASSERT_EQ(own.crashes.size(), 1u); // fcp_slot_tests is not fcp_slot; a bad file is skipped
    EXPECT_EQ(own.crashes[0].file, "fcp_slot-2026-12-17-210000.ips");
    EXPECT_EQ(rule_d::judge_signal(own).what, rule_d::verdict_kind::d);
    EXPECT_EQ(pauses, 0);
    ASSERT_EQ(predicates.size(), 1u);
    EXPECT_NE(predicates[0].find("process == \"kernel\""), std::string::npos);
    const rule_d::after_signal mem = signal_check(d, v, 503, SIGKILL, started, 10);
    EXPECT_EQ(mem.jetsam_file, "JetsamEvent-2026-12-17-210000.ips");
    EXPECT_EQ(mem.jetsam_reason, "per-process-limit");
    // A memory kill the kernel logged, with no report.
    const rule_d::after_signal logged = signal_check(d, v, 506, SIGKILL, started, 10);
    EXPECT_EQ(logged.log_kill, "vm-pageshortage");
    EXPECT_EQ(rule_d::judge_signal(logged).what, rule_d::verdict_kind::d);
    // A memory-kill report of another process with the same pid is not fcp_slot's.
    const rule_d::after_signal other = signal_check(d, v, 505, SIGKILL, started, 0);
    EXPECT_TRUE(other.jetsam_file.empty());
    // Nothing of pid 504: it looks again every 2 s until wait_s, then gives up.
    const rule_d::after_signal nothing = signal_check(d, v, 504, SIGKILL, started, 5);
    EXPECT_EQ(pauses, 3);
    EXPECT_EQ(rule_d::judge_signal(nothing).what, rule_d::verdict_kind::stopped);
    // Reports older than the start are not read.
    EXPECT_TRUE(signal_check(d, v, 501, SIGABRT, rule_d::utc_of(now + 3600), 0).crashes.empty());
    // A folder that cannot be read leaves "no report" unresolved.
    report_dirs gone = d;
    gone.user = t.path + "/missing";
    const rule_d::after_signal blind = signal_check(gone, v, 504, SIGKILL, started, 0);
    EXPECT_FALSE(blind.unread.empty());
    EXPECT_EQ(rule_d::judge_signal(blind).what, rule_d::verdict_kind::unresolved);

    // The launcher lost too, and no restart: the processes' reports, by pid and name.
    rule_d::after_loss loss;
    std::string why;
    ASSERT_TRUE(loss_check(
        d, v, attempt,
        {{"started_utc", started}, {"pid", "501"}, {"ppid", "500"}, {"watchdog_s", "60.000"}}, loss,
        why))
        << why;
    EXPECT_EQ(loss.slot_pid, 501);
    EXPECT_EQ(loss.launcher_pid, 500);
    EXPECT_EQ(loss.slack, 660);
    EXPECT_GE(loss.last_write, now - 5);
    EXPECT_EQ(loss.first_boot, 0);
    EXPECT_EQ(rule_d::judge_loss(loss).what, rule_d::verdict_kind::d); // fcp_slot's own crash
    // A restart after the start, with an orderly shutdown before it and no update: stopped.
    v.boot = [now] { return now - 60; };
    v.records = [now](std::vector<boot_record> &out) {
        out = {{false, now - 80}, {true, now - 60}};
        return true;
    };
    write_file(d.install_log, "");
    ASSERT_TRUE(loss_check(d, v, attempt, {{"started_utc", started}}, loss, why)) << why;
    EXPECT_EQ(loss.first_boot, now - 60);
    EXPECT_EQ(loss.orderly, now - 80);
    EXPECT_EQ(loss.shutdown_reason, "wdog,reset_in_1 ap_restart");
    EXPECT_EQ(rule_d::judge_loss(loss).what, rule_d::verdict_kind::stopped);
    // A panic report, its name kept only in the system's own pattern.
    write_file(d.system + "/panic-full-2026-12-17-210000.0002.panic",
               "{\"bug_type\":\"210\",\"timestamp\":\"" + rule_d::utc_of(now - 70).substr(0, 10) +
                   " " + rule_d::utc_of(now - 70).substr(11, 8) + ".00 +0000\"}\n{}");
    write_file(d.system + "/Kernel_2026-12-17-210000_Someones-Mac.panic", "x");
    ASSERT_TRUE(loss_check(d, v, attempt, {{"started_utc", started}}, loss, why)) << why;
    ASSERT_EQ(loss.panics.size(), 2u);
    EXPECT_EQ(loss.panics[0].name, "a panic report");
    EXPECT_EQ(loss.panics[0].time, 0);
    EXPECT_EQ(loss.panics[1].name, "panic-full-2026-12-17-210000.0002.panic");
    EXPECT_EQ(loss.panics[1].time, now - 70);
    // Two boots since the start: the kernel's reason is not that restart's.
    v.records = [now](std::vector<boot_record> &out) {
        out = {{true, now - 600}, {true, now - 60}};
        return true;
    };
    ASSERT_TRUE(loss_check(d, v, attempt, {{"started_utc", started}}, loss, why)) << why;
    EXPECT_EQ(loss.first_boot, now - 600);
    EXPECT_EQ(loss.boots, 2);
    EXPECT_EQ(loss.orderly, 0);
    EXPECT_TRUE(loss.shutdown_reason.empty());
    // No start time, or no boot time: no check.
    EXPECT_FALSE(loss_check(d, v, attempt, {{"pid", "501"}}, loss, why));
    EXPECT_NE(why.find("started_utc"), std::string::npos);
    v.boot = [] { return 0LL; };
    EXPECT_FALSE(loss_check(d, v, attempt, {{"started_utc", started}}, loss, why));
    // A process that still runs: this test's own pid is neither fcp_slot nor fcp_launch.
    EXPECT_EQ(still_running({{"pid", std::to_string(getpid())}, {"ppid", "0"}}), "");
    EXPECT_EQ(still_running({}), "");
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
