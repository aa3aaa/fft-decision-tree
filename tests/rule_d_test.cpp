// Rule (d)'s check (bench/rule_d.hpp): its JSON reader, its readers of the system's reports and
// log lines (on made-up text), and its verdicts. Nothing here reads the system.
#include "rule_d.hpp"

#include <gtest/gtest.h>

#include <csignal>
#include <string>
#include <vector>

namespace {

using namespace fcp::bench::rule_d;

TEST(RuleDJson, ReadsWhatReportsHold)
{
    json v;
    std::string why;
    ASSERT_TRUE(parse_json(" {\"a\": [1, -2.5e3, true, false, null], \"b\": {\"c\": \"x\\ty\"},"
                           " \"u\": \"\\u00e9\\ud83d\\ude00\", \"e\": {}, \"f\": []} ",
                           v, why))
        << why;
    ASSERT_EQ(v.k, json::kind::object);
    const json *a = v.get("a");
    ASSERT_NE(a, nullptr);
    ASSERT_EQ(a->items.size(), 5u);
    EXPECT_EQ(a->items[0].num, 1);
    EXPECT_EQ(a->items[1].num, -2500);
    EXPECT_TRUE(a->items[2].b);
    EXPECT_EQ(a->items[4].k, json::kind::null);
    EXPECT_EQ(v.get("b")->get("c")->str, "x\ty");
    EXPECT_EQ(v.get("u")->str, "\xc3\xa9\xf0\x9f\x98\x80");
    EXPECT_EQ(v.get("missing"), nullptr);
    EXPECT_EQ(a->get("x"), nullptr); // not an object
    for (const std::string bad : {"", "{", "[1,]", "{\"a\" 1}", "\"open", "tru", "1 2", "-", "1.",
                                  "{1:2}", "\"a\\q\"", "\"\\u12\"", "[\"\x01\"]"}) {
        EXPECT_FALSE(parse_json(bad, v, why)) << bad;
        EXPECT_FALSE(why.empty());
    }
    // Deep nesting is refused, not followed down the stack.
    EXPECT_FALSE(parse_json(std::string(100, '[') + std::string(100, ']'), v, why));
    EXPECT_NE(why.find("nesting"), std::string::npos) << why;
    EXPECT_TRUE(parse_json(std::string(60, '[') + std::string(60, ']'), v, why)) << why;
}

TEST(RuleDReports, ReadsCrashAndMemoryKillReports)
{
    const std::string crash =
        "{\"app_name\":\"fcp_slot\",\"bug_type\":\"309\"}\n"
        "{\"procName\":\"fcp_slot\",\"pid\":4242,\"exception\":{\"type\":\"EXC_BAD_ACCESS\","
        "\"signal\":\"SIGSEGV\"},\"termination\":{\"code\":11,\"byProc\":\"exc handler\","
        "\"byPid\":4242},\"threads\":[{\"frames\":[]}]}";
    crash_report r;
    ASSERT_TRUE(parse_crash_report(crash, r));
    EXPECT_EQ(r.proc, "fcp_slot");
    EXPECT_EQ(r.pid, 4242);
    EXPECT_EQ(r.signal, "SIGSEGV");
    EXPECT_EQ(r.exception, "EXC_BAD_ACCESS");
    EXPECT_EQ(r.by_proc, "exc handler");
    EXPECT_EQ(r.by_pid, 4242);
    EXPECT_FALSE(parse_crash_report("{}", r));           // no body
    EXPECT_FALSE(parse_crash_report("{}\n{}", r));       // no process
    EXPECT_FALSE(parse_crash_report("{}\n{\"pid\"", r)); // cut short

    const std::string jet = "{\"bug_type\":\"298\"}\n{\"processes\":[{\"pid\":10,\"name\":"
                            "\"a\"},{\"pid\":11,\"name\":\"fcp_slot\",\"reason\":"
                            "\"vm-pageshortage\"}]}";
    std::string name, reason;
    EXPECT_TRUE(jetsam_reason(jet, 11, name, reason));
    EXPECT_EQ(name, "fcp_slot");
    EXPECT_EQ(reason, "vm-pageshortage");
    EXPECT_FALSE(jetsam_reason(jet, 10, name, reason)); // listed, but not killed
    EXPECT_FALSE(jetsam_reason(jet, 12, name, reason));
    EXPECT_FALSE(jetsam_reason(jet, 0, name, reason));
}

TEST(RuleDReports, ReadsTheShutdownCauseAndTheInstallLog)
{
    int cause = 0;
    EXPECT_TRUE(
        shutdown_cause("x\n2026-12-09 09:57:40.1 kernel: Previous shutdown cause: 5\n", cause));
    EXPECT_EQ(cause, 5);
    EXPECT_TRUE(shutdown_cause("Previous shutdown cause:  -128", cause));
    EXPECT_EQ(cause, -128);
    EXPECT_FALSE(shutdown_cause("Previous shutdown cause: none", cause));
    EXPECT_FALSE(shutdown_cause("", cause));
    EXPECT_EQ(kind_of(5), cause_kind::software);
    EXPECT_EQ(kind_of(3), cause_kind::button);
    EXPECT_EQ(kind_of(0), cause_kind::power);
    EXPECT_EQ(kind_of(-60), cause_kind::battery);
    EXPECT_EQ(kind_of(-95), cause_kind::thermal);
    EXPECT_EQ(kind_of(-128), cause_kind::other);
    EXPECT_EQ(meaning_of(-128), "a cause this check does not know");

    long long t = 0;
    ASSERT_TRUE(parse_utc("2026-12-17T12:47:39Z", t));
    EXPECT_EQ(utc_of(t), "2026-12-17T12:47:39Z");
    EXPECT_FALSE(parse_utc("2026-12-17 12:47:39Z", t));
    EXPECT_FALSE(parse_utc("2026-13-17T12:47:39Z", t));
    EXPECT_FALSE(parse_utc("2026-12-17T12:47:39", t));
    long long local = 0;
    ASSERT_TRUE(install_log_time("2026-12-17 23:47:39+11 host softwareupdated[1]: x", local));
    EXPECT_EQ(local, t);
    ASSERT_TRUE(install_log_time("2026-12-17 07:17:39-0530 host x", local));
    EXPECT_EQ(local, t);
    EXPECT_FALSE(install_log_time("Dec 17 23:47:39 host x", local));

    const std::string log =
        "2026-12-17 20:00:00+11 h softwareupdated[1]: Previous System Version : 26.6.2 (25G83), "
        "Current System Version : 26.6.2 (25G83)\n"
        "2026-12-17 23:00:00+11 h softwareupdated[2]: Previous System Version : 26.6.2 (25G83), "
        "Current System Version : 26.7 (25H5)\n";
    long long nine = 0, eleven = 0, midnight = 0;
    ASSERT_TRUE(parse_utc("2026-12-17T09:00:00Z", nine)); // 20:00 at +11
    ASSERT_TRUE(parse_utc("2026-12-17T11:00:00Z", eleven));
    ASSERT_TRUE(parse_utc("2026-12-17T13:00:00Z", midnight));
    EXPECT_FALSE(update_between(log, nine, eleven)); // the same version
    EXPECT_TRUE(update_between(log, nine, midnight));
    EXPECT_FALSE(update_between(log, midnight, midnight + 3600));
    EXPECT_FALSE(update_between("", nine, midnight));
}

crash_report crash_of(long pid, long by_pid, const std::string &by_proc)
{
    crash_report r;
    r.file = "x.ips";
    r.proc = "fcp_slot";
    r.pid = pid;
    r.signal = "SIGABRT";
    r.by_pid = by_pid;
    r.by_proc = by_proc;
    return r;
}

TEST(RuleDVerdicts, ASignalIsTheSystemsOnlyAsItsReportsShow)
{
    after_signal e;
    e.pid = 7;
    e.signal = SIGABRT;
    // A report of another pid is not this one's.
    e.crashes = {crash_of(8, 8, "fcp_slot")};
    EXPECT_EQ(judge_signal(e).what, verdict_kind::unresolved); // a crash signal, no report
    e.crashes.push_back(crash_of(7, 7, "fcp_slot"));
    verdict v = judge_signal(e);
    EXPECT_EQ(v.what, verdict_kind::d);
    EXPECT_NE(v.why.find("names itself"), std::string::npos) << v.why;
    e.crashes = {crash_of(7, 99, "zsh")};
    v = judge_signal(e);
    EXPECT_EQ(v.what, verdict_kind::stopped);
    EXPECT_NE(v.why.find("names zsh (pid 99) as the sender"), std::string::npos) << v.why;
    e.crashes = {crash_of(7, 0, "")};
    EXPECT_EQ(judge_signal(e).what, verdict_kind::unresolved);
    e.crashes.clear();
    e.signal = SIGKILL;
    v = judge_signal(e);
    EXPECT_EQ(v.what, verdict_kind::stopped);
    EXPECT_NE(v.why.find("SIGKILL"), std::string::npos) << v.why;
    e.jetsam_file = "JetsamEvent-x.ips";
    e.jetsam_reason = "per-process-limit";
    EXPECT_EQ(judge_signal(e).what, verdict_kind::d);
    const auto lines = lines_of(e, judge_signal(e));
    ASSERT_GE(lines.size(), 2u);
    EXPECT_EQ(lines[0], (std::pair<std::string, std::string>{"check", "signal"}));
    EXPECT_EQ(lines[1].second, "d");
    EXPECT_EQ(lines.back(),
              (std::pair<std::string, std::string>{"jetsam_reason", "per-process-limit"}));
}

TEST(RuleDVerdicts, ALostLauncherIsJudgedFromTheRestartOrTheReports)
{
    after_loss e;
    e.start = 1000;
    e.boot = 2000;                                           // restarted
    EXPECT_EQ(judge_loss(e).what, verdict_kind::unresolved); // no cause found
    e.cause_found = true;
    for (const int c : {0, -60, -95}) {
        e.cause = c;
        EXPECT_EQ(judge_loss(e).what, verdict_kind::d) << c;
    }
    e.cause = 5;
    EXPECT_EQ(judge_loss(e).what, verdict_kind::stopped);
    e.update = true;
    verdict v = judge_loss(e);
    EXPECT_EQ(v.what, verdict_kind::d);
    EXPECT_NE(v.why.find("a restart for an update"), std::string::npos) << v.why;
    e.cause = 3;
    EXPECT_EQ(judge_loss(e).what, verdict_kind::stopped);
    e.cause = -128;
    EXPECT_EQ(judge_loss(e).what, verdict_kind::unresolved);
    e.panics = {"panic-full-x.panic"};
    EXPECT_EQ(judge_loss(e).what, verdict_kind::d);

    after_loss same;
    same.start = 2000;
    same.boot = 1000; // no restart
    same.slot_pid = 7;
    same.launcher_pid = 6;
    EXPECT_EQ(judge_loss(same).what, verdict_kind::stopped);
    same.crashes = {crash_of(5, 5, "fcp_slot")}; // not either pid
    EXPECT_EQ(judge_loss(same).what, verdict_kind::stopped);
    crash_report launcher = crash_of(6, 6, "fcp_launch");
    launcher.proc = "fcp_launch";
    same.crashes = {launcher};
    v = judge_loss(same);
    EXPECT_EQ(v.what, verdict_kind::d);
    EXPECT_NE(v.why.find("fcp_launch crashed"), std::string::npos) << v.why;
    same.crashes.clear();
    same.jetsam_file = "JetsamEvent-x.ips";
    same.jetsam_name = "fcp_launch";
    same.jetsam_reason = "vm-pageshortage";
    EXPECT_EQ(judge_loss(same).what, verdict_kind::d);

    const auto lines = lines_of(e, judge_loss(e));
    ASSERT_GE(lines.size(), 4u);
    EXPECT_EQ(lines[0], (std::pair<std::string, std::string>{"check", "launcher lost"}));
    EXPECT_EQ(lines[1].second, "d");
    EXPECT_EQ(lines[3],
              (std::pair<std::string, std::string>{"attempt_started_utc", "1970-01-01T00:16:40Z"}));

    verdict_kind k{};
    EXPECT_TRUE(parse_verdict("stopped", k));
    EXPECT_EQ(k, verdict_kind::stopped);
    EXPECT_FALSE(parse_verdict("valid", k));
    EXPECT_TRUE(is_crash_signal(SIGSEGV) && is_crash_signal(SIGABRT));
    EXPECT_FALSE(is_crash_signal(SIGKILL) || is_crash_signal(SIGTERM) || is_crash_signal(SIGINT));
}

} // namespace
