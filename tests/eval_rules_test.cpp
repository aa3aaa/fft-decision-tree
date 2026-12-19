// Eval mode's rules for starting a slot (bench/eval_rules.hpp), on made-up records. Nothing here
// runs a slot, reads git or times anything, and the part lengths are made up.
#include "eval_rules.hpp"

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace fcp::bench;
using namespace fcp::bench::launch;
using eval::attempt;
using eval::progress;
using eval::world;
using slot::slot_id;

constexpr long long kHour = 3600, kDay = 24 * kHour;

std::string id(char c, std::size_t n)
{
    return std::string(n, c);
}

// Day d of the test's calendar, as the Mac names it.
std::string day(long long t)
{
    const long long d = t / kDay;
    return "2027-01-" + std::string(d < 9 ? "0" : "") + std::to_string(d + 1);
}

// Every tag there, two part lengths on each side, and no attempt.
world start()
{
    world w;
    w.on_github = {id('a', 40), id('b', 40), id('c', 40), ""};
    w.test_a = {100, 200};
    w.test_b = {300, 400};
    w.local_date = day;
    return w;
}

struct clock_of {
    long long t = kHour; // the next attempt's end
    int k = 0;
};

// An attempt that ends at c.t and is pushed an hour later; the next ends two hours later.
void add(world &w, clock_of &c, slot_id s, outcome what, std::uint64_t n = 0,
         long long push_after = kHour)
{
    attempt a;
    a.result = {s, ++c.k, n, what, what == outcome::valid ? "" : "why"};
    a.ended = c.t;
    a.pushed = c.t + push_after;
    w.attempts.push_back(a);
    c.t += 2 * kHour;
}

// Valid sessions of every slot before s, the Mac restarted at each new day.
world before(slot_id s, clock_of &c)
{
    world w = start();
    for (const slot_id o : eval::kOrder) {
        if (o == s) {
            break;
        }
        if (slot::is_part(o)) {
            for (const std::uint64_t n : o == slot_id::e0 ? w.test_a : w.test_b) {
                add(w, c, o, outcome::valid, n);
            }
        } else {
            add(w, c, o, outcome::valid);
        }
    }
    const std::string day_now = day(c.t);
    while (day(c.t) == day_now) {
        c.t += kHour;
    }
    w.boot = c.t;
    c.t += kHour;
    return w;
}

void refused(const std::string &got, const std::string &want)
{
    EXPECT_NE(got.find(want), std::string::npos) << "wanted: " << want << "\ngot: " << got;
}

TEST(EvalRules, EverySlotStartsOnceThoseBeforeItHaveTheirSession)
{
    for (const slot_id s : eval::kOrder) {
        clock_of c;
        const world w = before(s, c);
        EXPECT_EQ(eval::start_refusal(s, w), "") << slot::name_of(s);
        // No other slot may start then: an earlier one has its session, a later one has to wait.
        for (const slot_id o : eval::kOrder) {
            if (o != s) {
                EXPECT_NE(eval::start_refusal(o, w), "")
                    << slot::name_of(o) << " while " << slot::name_of(s) << " is next";
            }
        }
    }
}

TEST(EvalRules, TheTagsOfEachSlot)
{
    clock_of c;
    world w = before(slot_id::s1, c);
    w.on_github = {id('a', 40), "", "", ""};
    EXPECT_EQ(eval::start_refusal(slot_id::s1, w), "");
    w.on_github.model_v1.clear();
    refused(eval::start_refusal(slot_id::s1, w), "model-v1");

    clock_of ce;
    w = before(slot_id::e0, ce);
    w.on_github.eval_v1.clear();
    EXPECT_EQ(eval::start_refusal(slot_id::e0, w), ""); // E0's plans are what eval-v1 tags
    for (const slot_id s : {slot_id::e1, slot_id::e2, slot_id::e3}) {
        clock_of cs;
        w = before(s, cs);
        w.on_github.eval_v1.clear();
        refused(eval::start_refusal(s, w), "eval-v1");
        w = before(s, cs);
        w.on_github.analysis_frozen.clear();
        EXPECT_EQ(eval::start_refusal(s, w), "");
    }
    for (const slot_id s : {slot_id::t0, slot_id::t1, slot_id::t2, slot_id::t3}) {
        clock_of cs;
        w = before(s, cs);
        w.on_github.analysis_frozen.clear();
        refused(eval::start_refusal(s, w), "analysis-frozen");
    }
    w.on_github = {id('a', 40), id('b', 40), id('c', 40), id('d', 40)};
    refused(eval::start_refusal(slot_id::t3, w), "freeze-end");
}

TEST(EvalRules, ThreeVoidAttemptsAStopOrALatePushEndASlot)
{
    clock_of c;
    world w = start();
    add(w, c, slot_id::s1, outcome::void_bc);
    add(w, c, slot_id::s1, outcome::void_d);
    EXPECT_EQ(eval::state_of(slot_id::s1, w).what, progress::open);
    EXPECT_EQ(eval::start_refusal(slot_id::s1, w), "");
    refused(eval::start_refusal(slot_id::s2, w), "S1, which has not finished");
    add(w, c, slot_id::s1, outcome::void_d);
    refused(eval::start_refusal(slot_id::s1, w), "3 attempts are void");
    EXPECT_EQ(eval::start_refusal(slot_id::s2, w), ""); // whatever became of S1

    add(w, c, slot_id::s2, outcome::stopped);
    EXPECT_EQ(eval::state_of(slot_id::s2, w).what, progress::ended);
    refused(eval::start_refusal(slot_id::s2, w), "stopped other than under (d)");

    // A late push ends the retries, at more than 24 hours, and leaves a valid attempt valid.
    for (const auto &[after, what] :
         {std::pair{kDay, progress::open}, std::pair{kDay + 1, progress::ended}}) {
        clock_of cl;
        world l = start();
        add(l, cl, slot_id::s1, outcome::void_d, 0, after);
        EXPECT_EQ(eval::state_of(slot_id::s1, l).what, what) << after;
    }
    clock_of cv;
    world v = start();
    add(v, cv, slot_id::s1, outcome::valid, 0, 3 * kDay);
    EXPECT_EQ(eval::state_of(slot_id::s1, v).what, progress::session);
}

TEST(EvalRules, ASlotDoesNotRunAgainOnceALaterOneHas)
{
    clock_of c;
    world w = start();
    add(w, c, slot_id::s1, outcome::void_d);
    EXPECT_EQ(eval::start_refusal(slot_id::s1, w), "");
    add(w, c, slot_id::s2, outcome::void_d);
    refused(eval::start_refusal(slot_id::s1, w), "S1 comes before S2, which has an attempt");
}

TEST(EvalRules, AnAttemptThatIsNotSettledBlocksEverything)
{
    clock_of c;
    world w = start();
    add(w, c, slot_id::s1, outcome::unresolved);
    refused(eval::start_refusal(slot_id::s1, w), "S1-1 is unresolved");
    refused(eval::start_refusal(slot_id::s2, w), "S1, which is not settled");
    w = start();
    add(w, c, slot_id::s1, outcome::valid);
    w.attempts[0].pushed = 0;
    refused(eval::start_refusal(slot_id::s2, w), "no push time");
    w.attempts[0].pushed = w.attempts[0].ended + 1;
    w.attempts[0].ended = 0;
    refused(eval::start_refusal(slot_id::s2, w), "no end time");
}

TEST(EvalRules, TheThirdSlotNeedsARestartOnALaterDate)
{
    for (const slot_id s : {slot_id::s3, slot_id::e3, slot_id::t3}) {
        clock_of c;
        world w = before(s, c);
        const long long last = w.attempts.back().ended;
        const long long midnight = (last / kDay + 1) * kDay;
        w.boot = midnight;
        EXPECT_EQ(eval::start_refusal(s, w), "") << slot::name_of(s);
        w.boot = midnight - 1; // after the attempt, but the same day
        ASSERT_GT(w.boot, last);
        refused(eval::start_refusal(s, w), "needs a restart");
        w.boot = last - kDay; // not since the attempt
        refused(eval::start_refusal(s, w), "needs a restart");
        // A void attempt of the second slot counts as its last too.
        w.boot = midnight;
        attempt a = w.attempts.back();
        a.result.what = outcome::void_d;
        a.ended = midnight + kHour;
        a.pushed = a.ended + kHour;
        w.attempts.insert(w.attempts.end() - 1, a);
        refused(eval::start_refusal(s, w), "needs a restart");
    }
    // The second slots need none.
    clock_of c;
    world w = before(slot_id::s2, c);
    w.boot = 0;
    EXPECT_EQ(eval::start_refusal(slot_id::s2, w), "");
}

TEST(EvalRules, E0IsFinishedWhenEveryLengthHasItsPartOrItsThreeAttempts)
{
    clock_of c;
    world w = before(slot_id::e0, c);
    add(w, c, slot_id::e0, outcome::valid, 100);
    EXPECT_EQ(eval::state_of(slot_id::e0, w).what, progress::open);
    EXPECT_EQ(eval::start_refusal(slot_id::e0, w), "");
    refused(eval::start_refusal(slot_id::e1, w), "E0, which has not finished");
    for (int k = 0; k < 3; ++k) {
        EXPECT_EQ(eval::state_of(slot_id::e0, w).what, progress::open);
        add(w, c, slot_id::e0, outcome::void_d, 200);
    }
    EXPECT_EQ(eval::state_of(slot_id::e0, w).what, progress::session);
    EXPECT_EQ(eval::start_refusal(slot_id::e1, w), "");

    // A part that stops, or is pushed late, ends E0 there, a valid one too.
    for (const bool stops : {true, false}) {
        clock_of ce;
        world x = before(slot_id::e0, ce);
        add(x, ce, slot_id::e0, stops ? outcome::stopped : outcome::valid, 100,
            stops ? kHour : kDay + 1);
        EXPECT_EQ(eval::state_of(slot_id::e0, x).what, progress::ended);
        EXPECT_EQ(eval::start_refusal(slot_id::e1, x), "");
        EXPECT_TRUE(eval::ended_early(slot_id::e0, x)) << stops;
        EXPECT_FALSE(eval::ended_early(slot_id::t0, x));
    }
    // No valid part at all.
    clock_of cn;
    world none = before(slot_id::e0, cn);
    for (int k = 0; k < 6; ++k) {
        add(none, cn, slot_id::e0, outcome::void_d, k < 3 ? 100 : 200);
    }
    EXPECT_EQ(eval::state_of(slot_id::e0, none).what, progress::ended);
    // Not early: each length had its three attempts, so best_N is taken over the other planners.
    EXPECT_FALSE(eval::ended_early(slot_id::e0, none));
    EXPECT_FALSE(eval::ended_early(slot_id::e0, w));
    // With no list of lengths it is never finished.
    none.test_a.clear();
    EXPECT_EQ(eval::state_of(slot_id::e0, none).what, progress::open);
}

TEST(EvalRules, TimesAreBlindUntilTheWholeSetHasFinished)
{
    clock_of c;
    world w = start();
    refused(eval::blind_refusal(slot_id::s1, w), "blind until S3");
    add(w, c, slot_id::s1, outcome::valid);
    add(w, c, slot_id::s2, outcome::valid);
    refused(eval::blind_refusal(slot_id::s1, w), "blind until S3");
    add(w, c, slot_id::s3, outcome::void_d); // S3 may run again
    refused(eval::blind_refusal(slot_id::s2, w), "blind until S3");
    add(w, c, slot_id::s3, outcome::valid);
    for (const slot_id s : {slot_id::s1, slot_id::s2, slot_id::s3}) {
        EXPECT_EQ(eval::blind_refusal(s, w), "");
    }
    w.attempts[0].pushed = 0; // not known to be pushed
    refused(eval::blind_refusal(slot_id::s3, w), "blind until S3");
    w.attempts[0].pushed = w.attempts[0].ended + 1;

    add(w, c, slot_id::e0, outcome::valid, 100);
    refused(eval::blind_refusal(slot_id::e0, w), "blind until E0");
    add(w, c, slot_id::e0, outcome::valid, 200);
    EXPECT_EQ(eval::blind_refusal(slot_id::e0, w), "");
    refused(eval::blind_refusal(slot_id::e1, w), "blind until E3");
    refused(eval::blind_refusal(slot_id::t2, w), "blind until T3");
}

TEST(EvalFiles, BuildsTsv)
{
    const std::string one = id('1', 64), two = id('2', 64);
    const std::string row1 = "fcp_slot\t1\t" + one + "\tApple clang version 21.0.0\t27.3\n";
    const std::string row2 = "fcp_slot\t2\t" + two + "\tApple clang version 21.0.0\t27.3\n";
    const std::string head = eval::builds_header() + "\n";
    const std::vector<eval::build_row> b = eval::parse_builds(head + row1 + row2);
    for (const slot_id s : eval::kOrder) {
        const bool second = s == slot_id::s2 || s == slot_id::e2 || s == slot_id::t2;
        EXPECT_EQ(eval::build_refusal(b, s, second ? two : one), "");
        refused(eval::build_refusal(b, s, second ? one : two), "not the one builds.tsv lists");
        refused(eval::build_refusal(b, s, id('3', 64)), "not the one builds.tsv lists");
    }
    for (const std::string &bad :
         {std::string(), head, head + row1, head + row1 + row1, row1 + row2,
          head + row1 + row2 + row2, head + row1 + row2.substr(0, row2.size() - 1),
          head + row1 + "fcp_slot\t2\t" + one + "\tc\t27.3\n",
          head + row1 + "fcp_slot\t3\t" + two + "\tc\t27.3\n",
          head + row1 + "fcp_stageb\t2\t" + two + "\tc\t27.3\n",
          head + row1 + "fcp_slot\t2\t" + id('G', 64) + "\tc\t27.3\n",
          head + row1 + "fcp_slot\t2\t" + two + "\tc\n",
          head + row1 + "fcp_slot\t2\t" + two + "\t\t27.3\n"}) {
        EXPECT_THROW(eval::parse_builds(bad), std::invalid_argument) << bad;
    }
}

TEST(EvalFiles, TagsAsLsRemoteListsThem)
{
    // model-v1 is annotated, its commit on the "^{}" line; eval-v1 is not; others are left out.
    const std::string text = id('1', 40) + "\trefs/tags/model-v1\n" + id('2', 40) +
                             "\trefs/tags/model-v1^{}\n" + id('3', 40) + "\trefs/tags/eval-v1\n" +
                             id('4', 40) + "\trefs/tags/model-v1-rc\n" + id('5', 40) +
                             "\trefs/tags/v0.3\n";
    for (const std::string &t :
         {text, id('2', 40) + "\trefs/tags/model-v1^{}\n" + id('1', 40) + "\trefs/tags/model-v1\n" +
                    id('3', 40) + "\trefs/tags/eval-v1\n"}) {
        const eval::tags g = eval::parse_tags(t);
        EXPECT_EQ(g.model_v1, id('2', 40));
        EXPECT_EQ(g.eval_v1, id('3', 40));
        EXPECT_EQ(g.analysis_frozen + g.freeze_end, "");
    }
    EXPECT_EQ(eval::parse_tags("").model_v1, "");
    for (const std::string &bad :
         {std::string("fatal: no remote\n"), id('1', 39) + "\trefs/tags/model-v1\n",
          id('1', 40) + "\trefs/heads/main\n", id('1', 40) + " refs/tags/model-v1\n"}) {
        EXPECT_THROW(eval::parse_tags(bad), std::invalid_argument) << bad;
    }
}

} // namespace
