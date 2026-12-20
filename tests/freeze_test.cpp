// The model freeze (bench/freeze.hpp, docs/freeze.md) on a bare repository in a temporary directory
// that stands in for GitHub, with a made-up length table whose "test" lengths are train lengths of
// the real one. It plans, lowers and checks small plans; it times nothing.
#include "freeze.hpp"

#include "accuracy_fake.hpp"
#include "eval_stand_in.hpp"

#include "audit.hpp"
#include "explain.hpp"
#include "plan_space.hpp"
#include "rng.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::test {
namespace {

using namespace fcp::bench::freeze;
namespace launch = fcp::bench::launch;

const limits kLimits{"fft-else-dft", "14400", "3600", "1.5"};

// The checkout, its remote, and what a commit of it holds.
struct frozen_repo {
    launch::stand_in g;
    launch::git_store store;

    frozen_repo()
    {
        store.repo = g.work;
        store.env = launch::kGitEnv;
        store.provenance = FCP_PROVENANCE_SCRIPT;
    }
    void write(const std::string &path, const std::string &text)
    {
        ASSERT_EQ(launch::sh("mkdir -p $(dirname " + path + ")", g.work).exit, 0);
        launch::write_file(g.work + "/" + path, text);
    }
    void commit(const std::string &push = "main")
    {
        ASSERT_EQ(launch::sh("git add -A && git commit -q -m x" +
                                 (push.empty() ? "" : " && git push -q origin HEAD:" + push),
                             g.work)
                      .exit,
                  0);
    }
    void write_step1()
    {
        const list_request q = fits({});
        for (std::size_t f = 0; f < 3; ++f) {
            const std::string k = std::to_string(f + 1) + ".txt", dir = kFitsDir;
            write(dir + "/b2_" + k, planner::model::theta_text(*q.b2[f]));
            write(dir + "/b1fit_" + k, planner::model::theta_text(*q.b1fit[f]));
        }
        write(launch::eval::kArgsFile, args_text(kLimits));
    }
    std::string refusal()
    {
        step1 f;
        std::string why;
        return read_step1(store, f, why) ? "" : why;
    }
    step1 step_one()
    {
        step1 f;
        std::string why;
        EXPECT_TRUE(read_step1(store, f, why)) << why;
        return f;
    }
};

void expect_has(const std::string &got, const std::string &want)
{
    EXPECT_NE(got.find(want), std::string::npos) << "wanted: " << want << "\ngot: " << got;
}

template <class E> std::string thrown_by(const std::function<void()> &f)
{
    try {
        f();
    } catch (const E &e) {
        return e.what();
    }
    return "nothing thrown";
}

// fcp_accuracy's file for step 2's plans over made_up()'s three "test" lengths, made once.
const std::string &accuracy()
{
    static const std::string text = [] {
        list_request q = fits({});
        q.eval = true;
        return checked(accuracy_plans(made_up(), q));
    }();
    return text;
}

std::string replaced(std::string s, const std::string &a, const std::string &b)
{
    const std::size_t at = s.find(a);
    EXPECT_NE(at, std::string::npos) << a;
    return at == std::string::npos ? s : s.replace(at, a.size(), b);
}

TEST(Freeze, NothingPlansATestLengthBeforeStepOneIsOnMain)
{
    if (launch::no_git()) {
        GTEST_SKIP() << "no git";
    }
    frozen_repo r;
    expect_has(r.refusal(), "step 1 of the model freeze (docs/prereg.md section 2) is not done");
    // Written is not committed, committed is not pushed, and a branch is not main.
    r.write_step1();
    expect_has(r.refusal(), "step 1 of the model freeze");
    r.commit("");
    expect_has(r.refusal(), "is not on origin");
    ASSERT_EQ(launch::sh("git push -q origin HEAD:other && git fetch -q origin", r.g.work).exit, 0);
    expect_has(r.refusal(), "is not on origin's main");
    ASSERT_EQ(launch::sh("git push -q origin HEAD:main", r.g.work).exit, 0);
    EXPECT_EQ(r.refusal(), "");
    const step1 f = r.step_one();
    EXPECT_EQ(f.commit, launch::sh("git rev-parse HEAD", r.g.work).out.substr(0, 40));
    EXPECT_EQ(f.b2[1], filled(2.0));
    EXPECT_EQ(f.b1fit[2], planner::model::b1prime_fit_theta(filled(3.0)));
    EXPECT_EQ(f.vdsp, vdsp_rule::fft_else_dft);
    EXPECT_EQ(f.accuracy, kAccuracyFile);
    ASSERT_EQ(f.fits.size(), 6u);
    expect_has(f.fits[0], "b2_1 theta results/prereg/fits/b2_1.txt sha256 ");
    // The working tree is not read: a changed file stops it.
    r.write(std::string(kFitsDir) + "/b2_1.txt", planner::model::theta_text(filled(9.0)));
    expect_has(r.refusal(), "tracked files have changes");
}

TEST(Freeze, EverySlotTakesTheSameFrozenFiles)
{
    if (launch::no_git()) {
        GTEST_SKIP() << "no git";
    }
    frozen_repo r;
    r.write_step1();
    const std::string good = args_text(kLimits);
    const std::string fit = "E2\t--b2_2\tfile\tresults/prereg/fits/b2_2.txt";
    const std::map<std::string, std::string> bad{
        {replaced(good, fit, replaced(fit, "b2_2.txt", "b2_3.txt")), "another slot's"},
        {replaced(good, "T0\t--vdsp\tvalue\tfft-else-dft", "T0\t--vdsp\tvalue\tdft"),
         "another slot's"},
        {replaced(good, fit, "E2\t--b2_2\tfile\tresults/dev/b2_2.txt"),
         "E2's --b2_2 is not under results/prereg/"},
        {replaced(good, "S2\t--list\tfile\tresults/prereg/", "S2\t--list\tfile\tresults/eval/"),
         "S2's --list is not under results/prereg/"},
        {replaced(good, "T3\t--list\tfile\tresults/eval/", "T3\t--list\tfile\tresults/prereg/"),
         "T3's --list is not under results/eval/"},
        {replaced(good, fit + "\n", ""), "E2 has no --b2_2"}};
    for (const auto &[text, why] : bad) {
        r.write(launch::eval::kArgsFile, text);
        r.commit();
        expect_has(r.refusal(), why);
    }
    r.write(launch::eval::kArgsFile, good);
    r.write(std::string(kFitsDir) + "/b1fit_3.txt", "no fit\n");
    r.commit();
    expect_has(r.refusal(), "results/prereg/fits/b1fit_3.txt: ");
    ASSERT_EQ(launch::sh("git rm -q " + std::string(kFitsDir) + "/b1fit_3.txt", r.g.work).exit, 0);
    r.commit();
    expect_has(r.refusal(), "the commit has no results/prereg/fits/b1fit_3.txt");
}

TEST(Freeze, AListOfRecordIsWhatFcpSlotTakes)
{
    if (launch::no_git()) {
        GTEST_SKIP() << "no git";
    }
    frozen_repo r;
    r.write_step1();
    r.commit();
    const length_table &t = made_up();
    const std::vector<std::uint64_t> a = eval_lengths(t, slot_id::s1),
                                     b = eval_lengths(t, slot_id::t1);
    ASSERT_EQ(a.size(), 2u);
    ASSERT_EQ(b.size(), 1u);
    const auto list = [&](slot_id s, const std::vector<list_row> &choices = {}) {
        return list_of_record(r.store, r.step_one(), t, s, choices);
    };
    expect_has(thrown_by<std::invalid_argument>([&] { list(slot_id::s1); }),
               "has no results/prereg/accuracy-model-v1.tsv yet");
    r.write(kAccuracyFile, accuracy());
    r.commit();

    const made_list s = list(slot_id::s1);
    EXPECT_EQ(s.rows.size(), 12u);
    EXPECT_EQ(check_list(t, slot_id::s3, mode::eval, s.rows), "");

    // E's: every candidate that passed, and E0's choices.
    const std::vector<list_row> choices{row_of("b3m", plan_k(a[0], 1)),
                                        row_of("b4", plan_k(a[1], 2))};
    const made_list e = list(slot_id::e1, choices);
    const made_list plain = list(slot_id::e1);
    EXPECT_EQ(e.rows.size(), plain.rows.size() + 2);
    for (const list_row &c : choices) {
        EXPECT_EQ(std::count_if(e.rows.begin(), e.rows.end(),
                                [&](const list_row &x) {
                                    return x.n == c.n && x.role == c.role && x.sha256 == c.sha256;
                                }),
                  1);
    }
    EXPECT_TRUE(std::is_sorted(e.rows.begin(), e.rows.end(),
                               [](const list_row &x, const list_row &y) { return x.n < y.n; }));
    EXPECT_EQ(by_length(list(slot_id::t2).rows).count(b[0]), 1u);
    // Choices that do not belong.
    expect_has(thrown_by<std::invalid_argument>([&] { list(slot_id::s1, choices); }),
               "S1 times neither B3m nor B4");
    expect_has(thrown_by<std::invalid_argument>([&] { list(slot_id::t1, choices); }),
               "which is no length of this list");
    expect_has(thrown_by<std::invalid_argument>(
                   [&] { list(slot_id::e1, {row_of("b0", plan_k(a[0], 1))}); }),
               "they are b3m's and b4's");

    // A plan that failed the accuracy check is left out, with a note, and not missed.
    const std::string role = std::to_string(a[1]) + "\tb2minus\t";
    const std::size_t at = accuracy().find(role), end = accuracy().find('\n', at);
    ASSERT_NE(at, std::string::npos);
    std::vector<std::string> cells = split_on(accuracy().substr(at, end - at), '\t');
    const std::string sha = cells[2];
    // Every line of that plan at that length fails alike.
    std::string failing;
    for (const std::string &line : split_on(accuracy(), '\n')) {
        std::vector<std::string> c = split_on(line, '\t');
        if (c.size() == 7 && c[0] == cells[0] && c[2] == sha) {
            failing += c[0] + "\t" + c[1] + "\t" + c[2] + "\t" + c[3] + "\t" + c[4] +
                       "\t1.000000e+00\tfail\n";
        } else {
            failing += line + "\n";
        }
    }
    r.write(kAccuracyFile, failing);
    r.commit();
    const made_list without = list(slot_id::e1);
    EXPECT_LT(without.rows.size(), plain.rows.size());
    for (const list_row &x : without.rows) {
        EXPECT_FALSE(x.n == a[1] && x.sha256 == sha) << x.role;
    }
    expect_has(without.notes.back() + without.notes.front(), "left out (accuracy: fail)");

    // Another plan than step 2 checked is a bug, not a note.
    std::string other = sha;
    other[0] = other[0] == 'a' ? 'b' : 'a';
    std::string changed = accuracy();
    for (std::size_t k = changed.find(sha); k != std::string::npos; k = changed.find(sha, k)) {
        changed.replace(k, sha.size(), other);
    }
    r.write(kAccuracyFile, changed);
    r.commit();
    expect_has(thrown_by<std::logic_error>([&] { list(slot_id::e1); }), "has another plan for ");
}

TEST(Freeze, TheRequestsOfRecordTakeTheWholeSetOnly)
{
    const length_table &t = made_up();
    const std::vector<std::uint64_t> a = eval_lengths(t, slot_id::e1);
    list_request q = fits(a);
    q.eval = true;
    q.audit = kAuditPlans;
    q.vdsp = vdsp_rule::dft;
    EXPECT_EQ(request_refusal(t, q), "");
    list_request bad = q;
    bad.lengths = {a[0]};
    expect_has(request_refusal(t, bad), "exactly E1's lengths");
    bad.lengths = {a[0], a[1], a[1]};
    expect_has(request_refusal(t, bad), "exactly E1's lengths");
    bad = q;
    bad.slot = slot_id::t1; // test-A's lengths are not T1's
    expect_has(request_refusal(t, bad), "exactly T1's lengths");
    bad = q;
    bad.partial = true;
    expect_has(request_refusal(t, bad), "leaves nothing out");
    bad = q;
    bad.eval = false; // and no rehearsal may name a test length
    expect_has(request_refusal(t, bad), "is not a train length");
    // Step 2's plans: every test length, and no other may be named.
    EXPECT_THROW(accuracy_plans(t, q), std::invalid_argument);
    q.lengths.clear();
    std::map<std::uint64_t, std::size_t> lines;
    for (const accuracy_line &l : [] {
             std::istringstream in(accuracy());
             return read_accuracy(in);
         }()) {
        ++lines[l.n];
    }
    ASSERT_EQ(lines.size(), 3u);
    for (const auto &[n, count] : lines) {
        EXPECT_EQ(count, 10 + kAuditPlans) << n;
    }
}

TEST(Freeze, TheArgumentsAreEverySlots)
{
    const std::vector<launch::eval::slot_arg> a = launch::eval::parse_args_file(args_text(kLimits));
    std::map<std::string, std::string> list;
    for (const launch::eval::slot_arg &x : a) {
        if (x.option == "--list") {
            list[name_of(x.slot)] = x.value;
        }
        if (x.option == "--time-limit-s") {
            EXPECT_EQ(x.value, "14400");
        }
    }
    EXPECT_EQ(list.size(), 9u);
    EXPECT_EQ(list["S2"], kSList);
    EXPECT_EQ(list["E3"], kEList);
    EXPECT_EQ(list["T1"], kTList);
    for (const limits &l :
         {limits{"none", "14400", "3600", ""}, limits{"dft", "", "3600", ""},
          limits{"dft", "14400", "10", ""}, limits{"dft", "14400", "3600", "x"}}) {
        EXPECT_THROW(args_text(l), std::invalid_argument);
    }
}

TEST(Freeze, TheBuildsFileNeedsTwoCopiesAlikeOfEach)
{
    const std::string head = "binary\tpreset\tcopy\tsha256\tclang\tsdk\n";
    const auto out = [&](const std::string &preset, char c, char d, const std::string &sdk) {
        std::string s = head;
        s += "fcp_slot\t" + preset + "\t1\t" + std::string(64, c) + "\tApple clang 21\t" + sdk +
             "\n";
        s += "fcp_slot\t" + preset + "\t2\t" + std::string(64, d) + "\tApple clang 21\t" + sdk +
             "\n";
        return s;
    };
    const std::string one = out("release", '1', '1', "27.3"),
                      two = out("release-b2", '2', '2', "27.3");
    const std::vector<launch::eval::build_row> b =
        launch::eval::parse_builds(builds_text(one, two));
    ASSERT_EQ(b.size(), 2u);
    EXPECT_EQ(b[0].build, 1);
    EXPECT_EQ(b[0].sha256, std::string(64, '1'));
    EXPECT_EQ(b[1].sha256, std::string(64, '2'));
    EXPECT_EQ(b[1].clang + b[1].sdk, "Apple clang 2127.3");
    const auto refused = [](const std::string &x, const std::string &y, const std::string &why) {
        expect_has(thrown_by<std::invalid_argument>([&] { builds_text(x, y); }), why);
    };
    refused(two, one, "not a row of it");
    refused(one, out("release-b2", '2', '3', "27.3"), "two copies differ");
    refused(one, out("release-b2", '1', '1', "27.3"), "two different binaries");
    refused(one, out("release-b2", '2', '2', "27.4"), "another compiler or SDK");
    refused(one, head, "not two copies of fcp_slot");
    refused("", two, "does not open with its header");
}

TEST(Freeze, TheCheckSaysWhatTheTagStillNeeds)
{
    if (launch::no_git()) {
        GTEST_SKIP() << "no git";
    }
    const length_table &t = made_up();
    frozen_repo r;
    const auto left = [&r](const length_table &of = made_up()) {
        std::vector<std::string> out;
        for (const item &i : check_freeze(r.store, of)) {
            if (!i.ok) {
                out.push_back(i.what);
            }
        }
        return out;
    };
    ASSERT_EQ(left().size(), 1u);
    r.write_step1();
    r.commit();
    const std::vector<std::string> first = left();
    ASSERT_EQ(first.size(), 6u);
    const std::vector<std::string> want{"has no results/prereg/accuracy-model-v1.tsv yet",
                                        "has no results/prereg/audit-testA.tsv",
                                        "has no results/prereg/builds.tsv yet",
                                        "has no results/prereg/null-control/gate-times.tsv",
                                        "no valid rehearsal in the commit of S1 E1",
                                        "has no results/prereg/accuracy-model-v1.tsv yet"};
    for (std::size_t i = 0; i < want.size(); ++i) {
        expect_has(first[i], want[i]);
    }

    // Each piece as it comes, and each one wrong first.
    r.write(kAccuracyFile, accuracy());
    r.commit();
    const made_list s = list_of_record(r.store, r.step_one(), t, slot_id::s1, {});
    std::vector<list_row> short_list = s.rows;
    short_list.pop_back();
    r.write(kSList, list_text({}, short_list));
    r.commit();
    expect_has(left().at(0), "has no b2_3");
    r.write(kSList, list_text({"S1 to S3"}, s.rows));
    planner::space::plan_space space;
    for (const auto &[path, of] :
         {std::pair{kAuditA, slot_id::e1}, std::pair{kAuditB, slot_id::t1}}) {
        std::string text = "n\tplace\tstratum\trank\tlowerable\ttree\n";
        for (const std::uint64_t n : eval_lengths(t, of)) {
            ref::SplitMix64 g(planner::audit::kAuditSeed);
            for (const planner::audit::audit_plan &p :
                 planner::audit::audit_sample(space, n, false, [&g] { return g.next(); })) {
                text += std::to_string(n) + "\t" + std::to_string(p.place) + "\t1\t0\tyes\t" +
                        planner::to_text(p.t) + "\n";
            }
        }
        r.write(path, text);
    }
    const auto null_times = [&](double b1fit) {
        std::string text = gate_times_header() + "\n";
        for (const char *session : {"S1", "S2", "S3"}) {
            for (const std::uint64_t n : train_from(10, 12)) {
                text += std::to_string(n) + "\t" + class_of(n) + "\t" + session;
                for (int k = 0; k < 7; ++k) {
                    text += "\t" + std::to_string(k < 3 ? b1fit : k < 6 ? 1000.0 : 1001.0);
                }
                text += "\n";
            }
        }
        return text;
    };
    r.write(kNullTimes, null_times(1100.0));
    r.write(kBuildsFile, launch::kBuilds);
    const auto rehearsal_of = [&](const std::string &series, const std::string &slot, int k,
                                  const std::string &n, bool good) {
        const std::string dir = std::string(launch::kRehearsalRoot) + "/" + series + "/" + slot +
                                "-" + std::to_string(k) + "/";
        r.write(dir + "start.tsv", "key\tvalue\nmode\trehearsal\nslot\t" + slot + "\nattempt\t" +
                                       std::to_string(k) + "\nn\t" + n + "\n");
        r.write(dir + "end.tsv", "key\tvalue\ndone\t1\nexit\t0\n");
        r.write(dir + "void.tsv", good ? "key\tvalue\nvoid_d\tno\nvoid_b_or_c\t0\n"
                                       : "key\tvalue\nvoid_d\tyes\nvoid_b_or_c\t1\n");
    };
    rehearsal_of("null1", "S1", 1, "0", true); // the null control is no rehearsal of an S slot
    rehearsal_of("r1", "S1", 2, "0", false);
    rehearsal_of("r1", "E1", 3, "0", true);
    r.commit();
    // A sample with one tree changed, or one line twice, is not the sample.
    std::string sample;
    {
        std::ifstream in(r.g.work + "/" + kAuditA);
        std::ostringstream ss;
        ss << in.rdbuf();
        sample = ss.str();
    }
    const std::vector<std::string> of_a = split_on(sample, '\n');
    for (const std::string &wrong : {replaced(sample, of_a.at(1),
                                              replaced(of_a.at(1), split_on(of_a.at(1), '\t').at(5),
                                                       split_on(of_a.at(2), '\t').at(5))),
                                     sample + of_a.at(1) + "\n"}) {
        r.write(kAuditA, wrong);
        r.commit();
        expect_has(left().at(0), "results/prereg/audit-testA.tsv is not the audit sample");
    }
    r.write(kAuditA, sample);
    r.commit();
    std::vector<std::string> now = left();
    ASSERT_EQ(now.size(), 2u) << now.front();
    expect_has(now[0], "the null control: 9 of 9 conditions pass over 12 lengths");
    expect_has(now[1], "no valid rehearsal in the commit of S1");
    EXPECT_EQ(now[1].find(" E1"), std::string::npos);
    r.write(kNullTimes, null_times(1000.0));
    rehearsal_of("r2", "S1", 4, "0", true);
    r.commit();
    now = left();
    EXPECT_TRUE(now.empty()) << now.front();

    // E0 is rehearsed at the three largest train lengths of prime_rough: not at 23.
    std::string text = "n\tclass\tsplit\toctave\n";
    for (const std::uint64_t n : eval_lengths(t, slot_id::e1)) {
        text += std::to_string(n) + "\tsmooth\ttestA\t3\n";
    }
    text += std::to_string(eval_lengths(t, slot_id::t1)[0]) + "\tsmooth\ttestB\t3\n";
    for (const char *n : {"23", "839", "27239", "785033"}) {
        text += std::string(n) + "\tprime_rough\ttrain\t3\n";
    }
    const length_table with_e0 = length_table::parse(text);
    rehearsal_of("r2", "E0", 5, "839", true);
    rehearsal_of("r2", "E0", 6, "27239", false);
    r.commit();
    now = left(with_e0);
    ASSERT_EQ(now.size(), 1u);
    EXPECT_EQ(now[0], "no valid rehearsal in the commit of E0:27239 E0:785033");
    ASSERT_EQ(launch::sh("git tag model-v1 && git push -q origin model-v1", r.g.work).exit, 0);
    now = left();
    ASSERT_EQ(now.size(), 1u);
    expect_has(now[0], "model-v1 is already on ");
}

} // namespace
} // namespace fcp::test
