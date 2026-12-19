// The preflight's check against accuracy-model-v1.tsv (bench/accuracy_file.hpp), on small train and
// unlisted lengths: fcp_accuracy's own rows, read back, then every way a plan or a line can differ.
// It plans, lowers and runs the plans of §4's check; it times nothing.
#include "accuracy_file.hpp"

#include "plan_accuracy.hpp"
#include "slot_fake.hpp"

#include "b2.hpp"
#include "features.hpp"

#include "fcp/planner/errors.hpp"
#include "fcp/planner/tree.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fcp::test {
namespace {

using namespace slot_fake;
using planner::model::theta;

theta filled(double v)
{
    theta t{};
    t.fill(v);
    return t;
}

// The six fits, made up, for an E slot's ten planners.
list_request fits(std::vector<std::uint64_t> lengths)
{
    list_request q;
    q.slot = slot_id::e1;
    q.lengths = std::move(lengths);
    for (std::size_t f = 0; f < 3; ++f) {
        q.b2[f] = filled(1.0 + static_cast<double>(f));
        q.b1fit[f] = planner::model::b1prime_fit_theta(filled(1.0 + static_cast<double>(f)));
    }
    return q;
}

std::vector<std::string> split_on(const std::string &s, char c)
{
    std::vector<std::string> out;
    std::istringstream in(s);
    for (std::string part; std::getline(in, part, c);) {
        out.push_back(part);
    }
    return out;
}

// What fcp_accuracy writes for accuracy_plans's text.
std::string checked(const std::string &plans)
{
    std::string out = accuracy_head(false, false);
    std::unique_ptr<reference_set> ref;
    std::uint64_t ref_n = 0;
    const std::vector<std::string> lines = split_on(plans, '\n');
    for (std::size_t i = 1; i < lines.size(); ++i) {
        const std::vector<std::string> f = split_on(lines[i], '\t');
        accuracy_row r;
        r.n = std::stoull(f.at(0));
        r.role = f.at(1);
        if (f.at(2).rfind(kNoPlan, 0) == 0) {
            r.verdict = f[2];
        } else {
            if (ref_n != r.n) {
                ref = reference_of(r.n);
                ref_n = r.n;
            }
            r = check_tree(r.n, r.role, planner::from_text(f[2]), false, false, *ref);
        }
        out += accuracy_text(r);
    }
    return out;
}

std::vector<accuracy_line> read(const std::string &text)
{
    std::istringstream in(text);
    return read_accuracy(in);
}

std::string why_not(const std::string &text)
{
    try {
        read(text);
    } catch (const std::invalid_argument &e) {
        return e.what();
    }
    return "read";
}

// Two train lengths' file, made once: the plans, and the rows as read.
struct frozen {
    std::vector<std::uint64_t> n = train_from(10, 2);
    list_request q = fits(n);
    std::string plans = accuracy_plans(table(), q);
    std::string text = checked(plans);
    std::vector<accuracy_line> lines = read(text);
    std::vector<list_row> rows; // the E list of it: every line that passed

    frozen()
    {
        const std::vector<std::string> l = split_on(plans, '\n');
        for (std::size_t i = 0; i < lines.size(); ++i) {
            if (lines[i].verdict == "pass") {
                rows.push_back({lines[i].n, lines[i].role, split_on(l.at(i + 1), '\t').at(2),
                                lines[i].sha256});
            }
        }
    }
};

const frozen &made()
{
    static const frozen f;
    return f;
}

TEST(AccuracyFile, TheListMakersPlansAreTheTenPlannersAndTheSample)
{
    const frozen &f = made();
    ASSERT_EQ(f.lines.size(), 2u * (10u + kAuditPlans));
    for (std::size_t i = 0; i < f.lines.size(); ++i) {
        const std::size_t k = i % (10 + kAuditPlans);
        EXPECT_EQ(f.lines[i].n, f.n[i / (10 + kAuditPlans)]);
        EXPECT_EQ(f.lines[i].role, k < 10   ? planner_roles()[k]
                                   : k < 20 ? "audit_0" + std::to_string(k - 10)
                                            : "audit_" + std::to_string(k - 10));
    }
    // The same plans as a slot's list at those lengths.
    list_request e = f.q;
    e.audit = kAuditPlans;
    e.vdsp = vdsp_rule::dft;
    const made_list m = make_list(table(), e);
    std::set<std::string> in_list, in_file;
    for (const list_row &r : m.rows) {
        if (r.role != kVdspKey) {
            in_list.insert(std::to_string(r.n) + r.role + r.tree + r.sha256);
        }
    }
    for (const list_row &r : f.rows) {
        in_file.insert(std::to_string(r.n) + r.role + r.tree + r.sha256);
    }
    EXPECT_EQ(in_list, in_file);

    list_request less = f.q;
    less.b1fit[1].reset();
    EXPECT_THROW(accuracy_plans(table(), less), std::invalid_argument);
    EXPECT_THROW(accuracy_plans(table(), fits({first_unlisted(10)})), std::invalid_argument);
}

TEST(AccuracyFile, ALengthWithFewPlansNamesItsEmptyPlaces)
{
    // Like n 8, which has 34 plans and is in test-B. The other such lengths are 1 to 4, unlisted:
    // 4 is called train here.
    const std::uint64_t n = 4;
    ASSERT_EQ(table().of(n), split::unlisted);
    planner::space::plan_space s;
    const std::uint64_t plans = s.count(n, false).to_u64();
    ASSERT_EQ(plans, 10u);
    const length_table t =
        length_table::parse("n\tclass\tsplit\toctave\n" + std::to_string(n) + "\tx\ttrain\t3\n");
    ASSERT_TRUE(t.ok());
    const std::vector<accuracy_line> lines = read(checked(accuracy_plans(t, fits({n}))));
    ASSERT_EQ(lines.size(), 10u + kAuditPlans);
    for (std::size_t k = 0; k < kAuditPlans; ++k) {
        const bool empty =
            lines[10 + k].verdict.find("the sample takes each once") != std::string::npos;
        EXPECT_EQ(empty, k >= plans) << k;
    }
}

TEST(AccuracyFile, RefusesAFileThatIsNotFcpAccuracys)
{
    const frozen &f = made();
    EXPECT_EQ(why_not(f.text), "read");
    std::vector<std::string> l = split_on(f.text, '\n');
    const auto with = [&](std::size_t i, std::size_t field, const std::string &value) {
        std::vector<std::string> c = l;
        std::vector<std::string> cells = split_on(c.at(i), '\t');
        cells.at(field) = value;
        c[i].clear();
        for (std::size_t k = 0; k < cells.size(); ++k) {
            c[i] += (k == 0 ? "" : "\t") + cells[k];
        }
        std::string out;
        for (const std::string &line : c) {
            out += line + "\n";
        }
        return out;
    };
    const auto refused = [](const std::string &text, const std::string &want) {
        const std::string got = why_not(text);
        EXPECT_NE(got.find(want), std::string::npos) << "wanted: " << want << "\ngot: " << got;
    };
    // Line 2 of l is b0's at the first length, line 3 b1's.
    ASSERT_EQ(split_on(l[2], '\t').at(6), "pass");
    refused(checked("n\trole\ttree\n").replace(0, 2, "##"), "line 1: not \"# fcp_accuracy");
    const std::string body = f.text.substr(accuracy_head(false, false).size());
    refused(accuracy_head(true, false) + body, "line 1");
    refused(accuracy_head(false, true) + body, "line 1");
    refused("", "no header");
    refused(std::string(kAccuracyHead) + "\n", "no header");
    refused(std::string(kAccuracyHead) + "\nn\trole\n", "not fcp_accuracy's header");
    refused(f.text + "12\tb0\n", "not a row of it");
    refused(with(2, 0, "x"), "not a row of it");
    refused(with(2, 1, "b3m"), "no model-v1 planner's and no audit place");
    refused(with(2, 1, "vdsp"), "no model-v1 planner's and no audit place");
    refused(with(2, 1, "audit_64"), "no model-v1 planner's and no audit place");
    refused(with(2, 1, "b1"), "is there twice");
    refused(with(2, 0, std::to_string(f.n[1])), "not in ascending n");
    refused(with(2, 2, "-"), "the SHA-256");
    refused(with(2, 2, std::string(64, 'G')), "the SHA-256");
    refused(with(2, 2, std::string(63, 'a')), "the SHA-256");
    refused(with(2, 6, "no plan: too many tables"), "the SHA-256");
    refused(with(2, 6, "passed"), "the verdict");
    refused(with(2, 6, "fail"), "do not give \"fail\"");
    refused(with(2, 5, "1"), "do not give \"pass\"");
    refused(with(2, 5, "NA"), "do not give \"pass\"");
    refused(with(2, 6, "rejected: FCP_E"), "two verdicts"); // another role has the same plan
    EXPECT_EQ(why_not(with(2, 5, split_on(l[2], '\t').at(4))), "read"); // the error at its bound
}

TEST(AccuracyFile, EveryPlanIsTheFreezes)
{
    const frozen &f = made();
    const std::vector<named_planner> planners = planners_of(f.q);
    const auto check = [&](const std::vector<accuracy_line> &file,
                           const std::vector<list_row> &rows, const std::vector<named_planner> &p,
                           drop_set &drops) { return accuracy_refusal(f.n, file, rows, p, drops); };
    const auto refused = [&](const std::vector<accuracy_line> &file,
                             const std::vector<list_row> &rows, const std::string &want) {
        drop_set drops;
        const std::string got = check(file, rows, planners, drops);
        EXPECT_NE(got.find(want), std::string::npos) << "wanted: " << want << "\ngot: " << got;
    };
    drop_set none;
    int alive = 0;
    EXPECT_EQ(accuracy_refusal(f.n, f.lines, f.rows, planners, none, [&alive] { ++alive; }), "");
    EXPECT_EQ(alive, 2); // once a length
    std::size_t no_plan = 0;
    for (const accuracy_line &a : f.lines) {
        no_plan += a.verdict == "pass" ? 0 : 1;
    }
    EXPECT_EQ(none.size(), no_plan);

    // Every planner's line, at both lengths, with another plan's SHA-256, or none. The list holds
    // no such line here, so only the planning can tell.
    const std::string other(64, 'a');
    for (std::size_t i = 0; i < f.lines.size(); ++i) {
        if (f.lines[i].role.rfind("audit_", 0) == 0) {
            continue;
        }
        std::vector<accuracy_line> file = f.lines;
        std::vector<list_row> rows = f.rows;
        std::erase_if(rows, [&](const list_row &r) { return r.role == file[i].role; });
        file[i].sha256 = other;
        refused(file, rows, "but accuracy-model-v1.tsv has " + other);
        file[i].sha256 = "-";
        file[i].verdict = "no plan: made up";
        refused(file, rows, "but accuracy-model-v1.tsv has no plan");
    }
    // A planner that has no plan now, where the file has one.
    std::vector<named_planner> silent = planners;
    silent[4].plan = [](std::uint64_t) -> std::pair<planner::tree, format::plan> {
        throw planner::unlowerable(planner::v1_limit::ops, "made up");
    };
    drop_set drops;
    EXPECT_NE(check(f.lines, f.rows, silent, drops)
                  .find("b1fit_2 at n " + std::to_string(f.n[0]) + " plans nothing"),
              std::string::npos);
    // Not all ten planners, or not in their order.
    std::vector<named_planner> nine = planners;
    nine.pop_back();
    EXPECT_NE(check(f.lines, f.rows, nine, drops), "");
    std::vector<named_planner> swapped = planners;
    std::swap(swapped[0], swapped[1]);
    EXPECT_NE(check(f.lines, f.rows, swapped, drops), "");

    // A line missing from the file: a planner's or an audit place's, at the second length.
    for (const std::string role : {"b2minus", "audit_63"}) {
        std::vector<accuracy_line> file = f.lines;
        std::erase_if(file,
                      [&](const accuracy_line &a) { return a.n == f.n[1] && a.role == role; });
        refused(file, {}, "no line for " + role + " at n " + std::to_string(f.n[1]));
    }

    // The slot's list.
    std::vector<list_row> rows = f.rows;
    rows.back().sha256 = other;
    refused(f.lines, rows, "the listed plan of " + rows.back().role);
    rows = f.rows;
    rows.push_back({first_unlisted(10), "b0", "x", other});
    refused(f.lines, rows, "is listed, but not in accuracy-model-v1.tsv");
    rows = f.rows; // those with no line in the file are not its business
    rows.push_back({f.n[0], "b3m", "x", other});
    rows.push_back({f.n[0], "b4", "x", other});
    rows.push_back({f.n[0], kVdspKey, "vdsp:dft", "-"});
    EXPECT_EQ(check(f.lines, rows, planners, drops), "");
}

TEST(AccuracyFile, AFailureDropsThePlannerThere)
{
    const frozen &f = made();
    const std::vector<named_planner> planners = planners_of(f.q);
    for (const std::string verdict : {"fail", "rejected: FCP_E"}) {
        std::vector<accuracy_line> file = f.lines;
        accuracy_line &a = file.at(8); // b2_3 at the first length
        ASSERT_EQ(a.role, "b2_3");
        a.verdict = verdict;
        drop_set drops;
        EXPECT_NE(accuracy_refusal(f.n, file, f.rows, planners, drops)
                      .find("b2_3 at n " + std::to_string(a.n) +
                            " is listed, but accuracy-model-v1.tsv says \"" + verdict + "\""),
                  std::string::npos);
        std::vector<list_row> rows = f.rows;
        std::erase_if(rows, [&](const list_row &r) { return r.n == a.n && r.role == "b2_3"; });
        drops.clear();
        // Its plan is still the freeze's, or the attempt does not start.
        EXPECT_EQ(accuracy_refusal(f.n, file, rows, planners, drops), "");
        EXPECT_EQ(drops.count({a.n, "b2_3"}), 1u);
        EXPECT_EQ(drops.count({f.n[1], "b2_3"}), 0u);
        // Nor may the same bytes be timed as B3m's or B4's, which have no line of their own; at
        // another length they are another plan.
        for (const std::string role : {"b3m", "b4"}) {
            std::vector<list_row> same = rows;
            same.push_back({a.n, role, "x", a.sha256});
            if (a.sha256 != "-") {
                EXPECT_NE(accuracy_refusal(f.n, file, same, planners, drops)
                              .find(role + " at n " + std::to_string(a.n) + " is listed, but"),
                          std::string::npos);
            }
            same.back().n = f.n[1];
            EXPECT_EQ(accuracy_refusal(f.n, file, same, planners, drops), "");
            // A plan that passed under a planner's name may well be B3m's too.
            const auto passed = std::find_if(file.begin(), file.end(), [&](const accuracy_line &l) {
                return l.n == a.n && l.verdict == "pass";
            });
            ASSERT_NE(passed, file.end());
            same.back() = {a.n, role, "x", passed->sha256};
            EXPECT_EQ(accuracy_refusal(f.n, file, same, planners, drops), "");
        }
        a.sha256 = std::string(64, 'a');
        EXPECT_NE(accuracy_refusal(f.n, file, rows, planners, drops), "");
    }
}

TEST(AccuracyFile, ASlotsLengthsAreItsSplits)
{
    const std::vector<std::uint64_t> a = eval_lengths(table(), slot_id::s2);
    const std::vector<std::uint64_t> b = eval_lengths(table(), slot_id::t3);
    EXPECT_EQ(a, eval_lengths(table(), slot_id::e1));
    EXPECT_EQ(a.size(), 158u);
    EXPECT_EQ(b.size(), 80u);
    for (const std::uint64_t n : a) {
        EXPECT_EQ(table().of(n), split::test_a);
    }
    for (const std::uint64_t n : b) {
        EXPECT_EQ(table().of(n), split::test_b);
    }
}

} // namespace
} // namespace fcp::test
