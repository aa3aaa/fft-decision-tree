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
    // Two high halves of a pair: each is replaced, and no lone half is written.
    ASSERT_TRUE(parse_json("\"\\ud83d\\ud83d\"", v, why)) << why;
    EXPECT_EQ(v.str, "\xef\xbf\xbd\xef\xbf\xbd");
}

TEST(RuleDJson, KeepsReportTextFitForARecord)
{
    // A pid too large for a pid reads as none: the report is refused, or its sender unknown.
    crash_report r;
    EXPECT_FALSE(parse_crash_report("{}\n{\"procName\":\"fcp_slot\",\"pid\":1e300}", r));
    ASSERT_TRUE(parse_crash_report("{}\n{\"procName\":\"fcp\\tslot\\n\",\"pid\":12,"
                                   "\"termination\":{\"byPid\":-1e300}}",
                                   r));
    EXPECT_EQ(r.pid, 12);
    EXPECT_EQ(r.by_pid, 0);
    EXPECT_EQ(r.proc, "fcp?slot?"); // no tab or line break reaches a key-value line
    EXPECT_EQ(clean("a\tb\x7f"), "a?b?");
    EXPECT_EQ(clean("caf\xc3\xa9"), "caf\xc3\xa9");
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

TEST(RuleDReports, ReadsTheKernelsMemoryKillsTimesAndTheInstallLog)
{
    const std::string log =
        "2026-12-17 21:00:00.1 Df kernel[0:1] memorystatus: killing_specific_process pid 77 "
        "[other] (per-process-limit 0 0s) 30KB\n"
        "2026-12-17 21:00:01.1 Df kernel[0:1] memorystatus: killing_idle_process pid 78 "
        "[fcp_slot] (vm-pageshortage 0 0s) 30KB\n"
        "2026-12-17 21:00:02.1 Df kernel[0:1] something else pid 79 [fcp_slot] (x)\n";
    std::string reason;
    EXPECT_TRUE(memory_kill_line(log, 78, "fcp_slot", reason));
    EXPECT_EQ(reason, "vm-pageshortage");
    EXPECT_FALSE(memory_kill_line(log, 77, "fcp_slot", reason)); // another process's pid
    EXPECT_FALSE(memory_kill_line(log, 79, "fcp_slot", reason)); // not a memory kill
    EXPECT_FALSE(memory_kill_line(log, 7, "fcp_slot", reason));  // "pid 7" is not "pid 78"
    EXPECT_FALSE(memory_kill_line("", 78, "fcp_slot", reason));

    long long when = 0, expect = 0;
    ASSERT_TRUE(parse_utc("2026-12-17T10:05:11Z", expect));
    ASSERT_TRUE(report_time("{\"bug_type\":\"210\",\"timestamp\":\"2026-12-17 21:05:11.00 "
                            "+1100\"}\n{}",
                            when));
    EXPECT_EQ(when, expect);
    ASSERT_TRUE(report_time("{\"timestamp\":\"2026-12-17 10:05:11 +0000\"}", when));
    EXPECT_EQ(when, expect);
    EXPECT_FALSE(report_time("{\"bug_type\":\"210\"}\n{}", when));
    EXPECT_FALSE(report_time("not a report", when));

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

    const std::string install =
        "2026-12-17 20:00:00+11 h softwareupdated[1]: Previous System Version : 1.0 (1A1), "
        "Current System Version : 1.0 (1A1)\n"
        "2026-12-17 23:00:00+11 h softwareupdated[2]: Previous System Version : 1.0 (1A1), "
        "Current System Version : 1.1 (1B2)\n";
    long long nine = 0, eleven = 0, midnight = 0;
    ASSERT_TRUE(parse_utc("2026-12-17T09:00:00Z", nine)); // 20:00 at +11
    ASSERT_TRUE(parse_utc("2026-12-17T11:00:00Z", eleven));
    ASSERT_TRUE(parse_utc("2026-12-17T13:00:00Z", midnight));
    EXPECT_FALSE(update_between(install, nine, eleven)); // the same version
    EXPECT_TRUE(update_between(install, nine, midnight));
    EXPECT_FALSE(update_between(install, midnight, midnight + 3600));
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
    // A source that could not be read: no report is no evidence.
    e.unread = {"the system's reports"};
    v = judge_signal(e);
    EXPECT_EQ(v.what, verdict_kind::unresolved);
    EXPECT_NE(v.why.find("the system's reports"), std::string::npos) << v.why;
    // The kernel's memory-kill line in the log.
    e.log_kill = "vm-pageshortage";
    EXPECT_EQ(judge_signal(e).what, verdict_kind::d);
    e.log_kill.clear();
    e.unread.clear();
    e.jetsam_file = "JetsamEvent-x.ips";
    e.jetsam_reason = "per-process-limit";
    EXPECT_EQ(judge_signal(e).what, verdict_kind::d);
    const auto lines = lines_of(e, judge_signal(e));
    ASSERT_GE(lines.size(), 2u);
    EXPECT_EQ(lines[0], (std::pair<std::string, std::string>{"check", "signal"}));
    EXPECT_EQ(lines[1].second, "d");
    EXPECT_EQ(lines.back(), (std::pair<std::string, std::string>{"log_memory_kill", "none"}));
    // SIGQUIT (Ctrl-\\) is a person's, as SIGINT is, even with a crash report.
    after_signal quit;
    quit.pid = 7;
    quit.signal = SIGQUIT;
    EXPECT_EQ(judge_signal(quit).what, verdict_kind::stopped);
    crash_report q = crash_of(7, 7, "fcp_slot");
    q.signal = "SIGQUIT";
    quit.crashes = {q};
    EXPECT_EQ(judge_signal(quit).what, verdict_kind::stopped);
}

TEST(RuleDVerdicts, ALostLauncherIsJudgedFromTheRestartOrTheReports)
{
    after_loss e;
    e.start = 1000;
    e.last_write = 1900;
    e.slack = 600;
    e.first_boot = 2000; // restarted
    e.boots = 1;
    // No shutdown record before the boot: a power, battery or thermal stop, or the button held
    // down, which the records cannot tell apart.
    verdict v = judge_loss(e);
    EXPECT_EQ(v.what, verdict_kind::unresolved);
    EXPECT_NE(v.why.find("not known for that boot"), std::string::npos) << v.why;
    e.shutdown_reason = "made-up reason";
    EXPECT_NE(judge_loss(e).why.find("made-up reason"), std::string::npos);
    // An orderly shutdown: an update's restart, else a person's.
    e.orderly = 1950;
    EXPECT_EQ(judge_loss(e).what, verdict_kind::stopped);
    e.update = true;
    v = judge_loss(e);
    EXPECT_EQ(v.what, verdict_kind::d);
    EXPECT_NE(v.why.find("a restart for an update"), std::string::npos) << v.why;
    // ... but not when the attempt had been silent long before it.
    e.last_write = 1300;
    v = judge_loss(e);
    EXPECT_EQ(v.what, verdict_kind::unresolved);
    EXPECT_NE(v.why.find("more than 600 s before it"), std::string::npos) << v.why;
    e.last_write = 1900;
    // A panic between the start and the boot, near the last write: (d).
    e.panics = {{"panic-full-x.panic", 1960}};
    EXPECT_EQ(judge_loss(e).what, verdict_kind::d);
    e.panics = {{"panic-full-x.panic", 2900}};      // after the boot: another stop's
    EXPECT_EQ(judge_loss(e).what, verdict_kind::d); // still the update's restart
    e.panics = {{"panic-full-x.panic", 1960}};
    e.last_write = 1200;
    EXPECT_EQ(judge_loss(e).what, verdict_kind::unresolved);
    e.panics = {{"a panic report", 0}}; // its time cannot be read
    EXPECT_EQ(judge_loss(e).what, verdict_kind::unresolved);

    after_loss same;
    same.start = 2000;
    same.last_write = 2100;
    same.slot_pid = 7;
    same.launcher_pid = 6;
    EXPECT_EQ(judge_loss(same).what, verdict_kind::stopped);
    same.crashes = {crash_of(5, 5, "fcp_slot")}; // not either pid
    EXPECT_EQ(judge_loss(same).what, verdict_kind::stopped);
    same.unread = {"the user's crash reports"};
    EXPECT_EQ(judge_loss(same).what, verdict_kind::unresolved);
    same.unread.clear();
    crash_report launcher = crash_of(6, 6, "fcp_launch");
    launcher.proc = "fcp_launch";
    same.crashes = {launcher};
    v = judge_loss(same);
    EXPECT_EQ(v.what, verdict_kind::d);
    EXPECT_NE(v.why.find("fcp_launch crashed"), std::string::npos) << v.why;
    // fcp_slot's report naming the launcher as SIGABRT's sender: the watchdog.
    same.crashes = {crash_of(7, 6, "fcp_launch")};
    v = judge_loss(same);
    EXPECT_EQ(v.what, verdict_kind::d);
    EXPECT_NE(v.why.find("watchdog"), std::string::npos) << v.why;
    same.crashes.clear();
    same.jetsam_file = "JetsamEvent-x.ips";
    same.jetsam_name = "fcp_launch";
    same.jetsam_reason = "vm-pageshortage";
    EXPECT_EQ(judge_loss(same).what, verdict_kind::d);

    const auto lines = lines_of(e, judge_loss(e));
    ASSERT_GE(lines.size(), 4u);
    EXPECT_EQ(lines[0], (std::pair<std::string, std::string>{"check", "launcher lost"}));
    EXPECT_EQ(lines[1].second, "unresolved");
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
