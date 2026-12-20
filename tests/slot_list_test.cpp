// fcp_slotlist's logic (bench/slot_list.hpp): the lists it makes, checked as fcp_slot checks them.
// Train and unlisted lengths only, with made-up θ: it plans and lowers, and times nothing.
#include "slot_list.hpp"

#include "audit.hpp"
#include "b2.hpp"
#include "digest.hpp"
#include "plan_space.hpp"
#include "rng.hpp"
#include "vdsp.hpp"

#include "fcp/planner/b0.hpp"
#include "fcp/planner/b1prime.hpp"
#include "fcp/planner/tree.hpp"

#include <gtest/gtest.h>

#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::bench;
using namespace fcp::bench::slot;
using planner::model::theta;

const length_table &table()
{
    return length_table::builtin();
}

std::vector<std::uint64_t> train_from(std::uint64_t lo, std::size_t count)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t n = lo; out.size() < count && n <= (std::uint64_t{1} << 20); ++n) {
        if (table().of(n) == split::train) {
            out.push_back(n);
        }
    }
    return out;
}

std::uint64_t first_unlisted(std::uint64_t lo)
{
    std::uint64_t n = lo;
    while (table().of(n) != split::unlisted) {
        ++n;
    }
    return n;
}

theta filled(double v)
{
    theta t{};
    t.fill(v);
    return t;
}

list_request full_request(slot_id s, std::vector<std::uint64_t> lengths)
{
    list_request q;
    q.slot = s;
    q.lengths = std::move(lengths);
    for (std::size_t f = 0; f < 3; ++f) {
        q.b2[f] = filled(1.0 + static_cast<double>(f));
        q.b1fit[f] = planner::model::b1prime_fit_theta(filled(1.0 + static_cast<double>(f)));
    }
    if (!is_gate(s)) {
        q.audit = kAuditPlans;
        q.vdsp = vdsp_rule::fft_else_dft;
    }
    return q;
}

std::vector<std::string> roles_at(const made_list &m, std::uint64_t n)
{
    std::vector<std::string> out;
    for (const list_row &r : m.rows) {
        if (r.n == n) {
            out.push_back(r.role);
        }
    }
    return out;
}

void expect_checked(const made_list &m, slot_id s)
{
    for (const list_row &r : m.rows) {
        if (r.role != kVdspKey) {
            EXPECT_EQ(r.sha256, sha256_hex(blob_of(r))) << r.role << " at " << r.n;
        }
    }
    EXPECT_EQ(check_list(table(), s, mode::rehearsal, m.rows), "");
}

TEST(SlotListMaker, RefusesBeforeAnyPlanner)
{
    const std::uint64_t n = train_from(10, 1).at(0);
    list_request q = full_request(slot_id::s1, {n});
    EXPECT_EQ(request_refusal(table(), q), "");

    list_request none = q;
    none.lengths.clear();
    EXPECT_EQ(request_refusal(table(), none), "no length");

    list_request unlisted = q;
    unlisted.lengths = {first_unlisted(10)};
    EXPECT_NE(request_refusal(table(), unlisted).find("is not a train length"), std::string::npos);
    EXPECT_THROW(make_list(table(), unlisted), std::invalid_argument);

    list_request twice = q;
    twice.lengths = {n, n};
    EXPECT_NE(request_refusal(table(), twice).find("listed twice"), std::string::npos);

    for (const slot_id part : {slot_id::e0, slot_id::t0}) {
        list_request e0 = q;
        e0.slot = part;
        EXPECT_NE(request_refusal(table(), e0).find("takes no list"), std::string::npos);
    }

    list_request gate_audit = q;
    gate_audit.audit = 1;
    EXPECT_NE(request_refusal(table(), gate_audit).find("times no audit plan"), std::string::npos);
    list_request gate_vdsp = q;
    gate_vdsp.vdsp = vdsp_rule::dft;
    EXPECT_NE(request_refusal(table(), gate_vdsp).find("does not time vDSP"), std::string::npos);

    list_request no_theta = q;
    no_theta.b1fit[2].reset();
    EXPECT_NE(request_refusal(table(), no_theta).find("needs the θ"), std::string::npos);
    no_theta.partial = true;
    EXPECT_EQ(request_refusal(table(), no_theta), "");

    list_request eval = full_request(slot_id::e1, {n});
    EXPECT_EQ(request_refusal(table(), eval), "");
    list_request too_many = eval;
    too_many.audit = kAuditPlans + 1;
    EXPECT_NE(request_refusal(table(), too_many).find("at most 64"), std::string::npos);
    list_request few = eval;
    few.audit = 3;
    EXPECT_NE(request_refusal(table(), few).find("all 64 audit places"), std::string::npos);
    list_request no_vdsp = eval;
    no_vdsp.vdsp = vdsp_rule::none;
    EXPECT_NE(request_refusal(table(), no_vdsp).find("--vdsp"), std::string::npos);
    few.partial = no_vdsp.partial = true;
    EXPECT_EQ(request_refusal(table(), few), "");
    EXPECT_EQ(request_refusal(table(), no_vdsp), "");
}

TEST(SlotListMaker, AGateListHasTheSixFittedPlanners)
{
    const std::vector<std::uint64_t> ns = train_from(10, 2);
    const made_list m = make_list(table(), full_request(slot_id::s2, ns));
    for (const std::uint64_t n : ns) {
        EXPECT_EQ(roles_at(m, n), (std::vector<std::string>{"b1fit_1", "b1fit_2", "b1fit_3", "b2_1",
                                                            "b2_2", "b2_3"}))
            << n;
    }
    EXPECT_TRUE(m.notes.empty());
    expect_checked(m, slot_id::s2);
    // fcp_slot's candidates: the plans with the same bytes share one, and the twin is b2_1's.
    for (const auto &[n, rows] : by_length(m.rows)) {
        const std::vector<candidate_spec> c = candidates_of(rows);
        ASSERT_FALSE(c.empty());
        EXPECT_EQ(c.back().key, kTwinKey);
        EXPECT_EQ(c.back().tree, rows[3].tree);
    }
}

TEST(SlotListMaker, TheNullControlsListHasB2sPlansTwice)
{
    const std::vector<std::uint64_t> ns = train_from(10, 3);
    list_request q = full_request(slot_id::s1, ns);
    q.null_control = true;
    EXPECT_NE(request_refusal(table(), q).find("none of B1′-fit's"), std::string::npos);
    q.b1fit = {};
    EXPECT_EQ(request_refusal(table(), q), "");
    const made_list m = make_list(table(), q);
    expect_checked(m, slot_id::s1);
    for (const auto &[n, rows] : by_length(m.rows)) {
        ASSERT_EQ(roles_at(m, n),
                  (std::vector<std::string>{"b2_1", "b2_2", "b2_3", "copy_1", "copy_2", "copy_3"}));
        for (std::size_t f = 0; f < 3; ++f) {
            EXPECT_EQ(rows[f + 3].tree, rows[f].tree);
            EXPECT_EQ(rows[f + 3].sha256, rows[f].sha256);
        }
    }
    list_request bad = q;
    bad.slot = slot_id::s2;
    EXPECT_NE(request_refusal(table(), bad).find("rehearsal of S1"), std::string::npos);
    bad = q;
    bad.partial = true;
    EXPECT_NE(request_refusal(table(), bad).find("rehearsal of S1"), std::string::npos);
    bad = q;
    bad.b2[1].reset();
    EXPECT_NE(request_refusal(table(), bad).find("B2_1..3"), std::string::npos);
    bad = q;
    bad.audit = 1;
    EXPECT_NE(request_refusal(table(), bad), "");
    bad = q;
    bad.lengths = {first_unlisted(10)};
    EXPECT_NE(request_refusal(table(), bad).find("is not a train length"), std::string::npos);
}

TEST(SlotListMaker, ThePlannersAreTheListsInItsOrder)
{
    // E0's and T0's parts time these calls (bench/part.hpp); a list holds their trees.
    const std::uint64_t n = train_from(100, 1).at(0);
    for (const slot_id s : {slot_id::e1, slot_id::s1, slot_id::e0}) {
        list_request q = full_request(s, {n});
        const std::vector<named_planner> planners = planners_of(q);
        std::vector<std::string> roles;
        for (const named_planner &p : planners) {
            roles.push_back(p.role);
        }
        const std::vector<std::string> fitted{"b1fit_1", "b1fit_2", "b1fit_3",
                                              "b2_1",    "b2_2",    "b2_3"};
        std::vector<std::string> want = fitted;
        if (!is_gate(s)) {
            want.insert(want.begin(), {"b0", "b1", "b1prime"});
            want.push_back("b2minus");
        }
        EXPECT_EQ(roles, want) << name_of(s);
        if (s != slot_id::e1) {
            continue;
        }
        q.audit = 0;
        q.vdsp = vdsp_rule::none;
        q.partial = true;
        const made_list m = make_list(table(), q);
        ASSERT_EQ(m.rows.size(), planners.size());
        for (std::size_t i = 0; i < planners.size(); ++i) {
            EXPECT_EQ(m.rows[i].tree, planner::to_text(planners[i].plan(n).first)) << roles[i];
        }
    }
    list_request no_b2 = full_request(slot_id::e1, {n});
    no_b2.b2[0].reset();
    for (const named_planner &p : planners_of(no_b2)) {
        EXPECT_NE(p.role, "b2minus"); // B2⁻ plans with B2_1's θ
    }
}

TEST(SlotListMaker, EachPlannerLineIsThePlannersOwnTree)
{
    const std::uint64_t n = train_from(100, 1).at(0);
    list_request q = full_request(slot_id::e1, {n});
    q.audit = 0;
    q.vdsp = vdsp_rule::none;
    q.partial = true;
    const made_list m = make_list(table(), q);
    std::map<std::string, std::string> tree;
    for (const list_row &r : m.rows) {
        tree[r.role] = r.tree;
    }
    EXPECT_EQ(roles_at(m, n),
              (std::vector<std::string>{"b0", "b1", "b1prime", "b1fit_1", "b1fit_2", "b1fit_3",
                                        "b2_1", "b2_2", "b2_3", "b2minus"}));
    EXPECT_EQ(tree["b0"], planner::to_text(planner::b0(n, false, false).chosen));
    EXPECT_EQ(tree["b1prime"], planner::to_text(planner::b1prime(n, false, false).chosen));
    EXPECT_EQ(tree["b2_2"], planner::to_text(planner::model::b2(n, *q.b2[1], false, false).chosen));
    EXPECT_EQ(tree["b1fit_3"],
              planner::to_text(planner::model::b1prime_fit(n, *q.b1fit[2], false, false).chosen));
    // B2⁻ has B2_1's coefficients and the length as its state.
    planner::model::b2_options o;
    o.state = planner::model::dp_state::length;
    EXPECT_EQ(tree["b2minus"],
              planner::to_text(planner::model::b2(n, *q.b2[0], false, false, o).chosen));
    expect_checked(m, slot_id::e1);
}

TEST(SlotListMaker, TheAuditPlacesAreFcpAuditsSample)
{
    const std::uint64_t n = train_from(24, 1).at(0);
    list_request q = full_request(slot_id::t1, {n});
    q.vdsp = vdsp_rule::none;
    q.partial = true;
    const made_list m = make_list(table(), q);
    planner::space::plan_space s;
    ref::SplitMix64 g(planner::audit::kAuditSeed);
    std::vector<std::string> want;
    for (const planner::audit::audit_plan &p :
         planner::audit::audit_sample(s, n, false, [&g] { return g.next(); })) {
        want.push_back(planner::to_text(p.t));
    }
    std::vector<std::string> got;
    for (const list_row &r : m.rows) {
        if (r.role.rfind("audit_", 0) == 0) {
            char buf[16];
            std::snprintf(buf, sizeof buf, "audit_%02zu", got.size());
            EXPECT_EQ(r.role, buf);
            got.push_back(r.tree);
        }
    }
    // Every place is listed or noted as having no plan.
    std::size_t noted = 0;
    for (const std::string &note : m.notes) {
        noted += note.rfind("audit_", 0) == 0 ? 1 : 0;
    }
    EXPECT_EQ(got.size() + noted, want.size());
    if (noted == 0) {
        EXPECT_EQ(got, want);
    }
    expect_checked(m, slot_id::t1);

    // --audit K keeps places 0 to K-1.
    q.audit = 2;
    const made_list two = make_list(table(), q);
    std::vector<std::string> audits;
    for (const list_row &r : two.rows) {
        if (r.role.rfind("audit_", 0) == 0) {
            audits.push_back(r.role);
        }
    }
    EXPECT_EQ(audits, (std::vector<std::string>{"audit_00", "audit_01"}));
}

TEST(SlotListMaker, VdspTakesTheRulesEntryPointOrANote)
{
    // The first train power of two, and the first train length vDSP takes by neither entry point.
    std::uint64_t pow2 = 0, neither = 0;
    for (std::uint64_t n = 8; n <= (std::uint64_t{1} << 20) && (pow2 == 0 || neither == 0); ++n) {
        if (table().of(n) != split::train) {
            continue;
        }
        if (pow2 == 0 && (n & (n - 1)) == 0) {
            pow2 = n;
        }
        if (neither == 0 && !vdsp::accepts(n, vdsp::entry::fft) &&
            !vdsp::accepts(n, vdsp::entry::dft)) {
            neither = n;
        }
    }
    ASSERT_NE(pow2, 0u);
    for (const vdsp_rule rule : {vdsp_rule::fft_else_dft, vdsp_rule::dft}) {
        list_request q;
        q.slot = slot_id::e2;
        q.lengths = {pow2};
        q.vdsp = rule;
        q.partial = true;
        const made_list m = make_list(table(), q);
        const bool fft = rule == vdsp_rule::fft_else_dft && vdsp::accepts(pow2, vdsp::entry::fft);
        const bool dft = !fft && vdsp::accepts(pow2, vdsp::entry::dft);
        const list_row &last = m.rows.back();
        if (fft || dft) {
            EXPECT_EQ(last.role, kVdspKey);
            EXPECT_EQ(last.tree, fft ? "vdsp:fft" : "vdsp:dft");
            EXPECT_EQ(last.sha256, "-");
        } else {
            EXPECT_NE(last.role, kVdspKey);
        }
        expect_checked(m, slot_id::e2);
    }
    if (neither != 0) {
        list_request q;
        q.slot = slot_id::e3;
        q.lengths = {neither};
        q.vdsp = vdsp_rule::fft_else_dft;
        q.partial = true;
        const made_list m = make_list(table(), q);
        EXPECT_NE(m.rows.back().role, kVdspKey);
        ASSERT_EQ(m.notes.size(), 1u);
        EXPECT_EQ(m.notes[0].rfind("vdsp at n " + std::to_string(neither), 0), 0u) << m.notes[0];
    }
}

TEST(SlotListMaker, TheTextReadsBackAsTheList)
{
    const std::vector<std::uint64_t> ns = train_from(10, 2);
    list_request q;
    q.slot = slot_id::e1;
    q.lengths = {ns[1], ns[0]}; // any order: the list is by ascending length
    q.b2[0] = filled(1.0);
    q.audit = 2;
    q.vdsp = vdsp_rule::fft_else_dft;
    q.partial = true;
    const made_list m = make_list(table(), q);
    ASSERT_FALSE(m.rows.empty());
    EXPECT_EQ(m.rows.front().n, ns[0]);
    EXPECT_EQ(m.rows.back().n, ns[1]);
    const std::string text = list_text({"made by a test", "two comments"}, m.rows);
    EXPECT_EQ(text.rfind("# made by a test\n# two comments\nn\trole\ttree\tsha256\n", 0), 0u);
    std::istringstream in(text);
    const std::vector<list_row> back = read_list(in);
    ASSERT_EQ(back.size(), m.rows.size());
    for (std::size_t k = 0; k < back.size(); ++k) {
        EXPECT_EQ(back[k].n, m.rows[k].n);
        EXPECT_EQ(back[k].role, m.rows[k].role);
        EXPECT_EQ(back[k].tree, m.rows[k].tree);
        EXPECT_EQ(back[k].sha256, m.rows[k].sha256);
    }
    expect_checked(m, slot_id::e1);
    EXPECT_THROW(list_text({"a\nb"}, m.rows), std::invalid_argument);
}

TEST(SlotListMaker, VdspRuleNames)
{
    for (const vdsp_rule r : {vdsp_rule::none, vdsp_rule::dft, vdsp_rule::fft_else_dft}) {
        vdsp_rule back = vdsp_rule::none;
        ASSERT_TRUE(parse_vdsp_rule(name_of(r), back));
        EXPECT_EQ(back, r);
    }
    vdsp_rule x = vdsp_rule::dft;
    EXPECT_FALSE(parse_vdsp_rule("fft", x));
    EXPECT_EQ(x, vdsp_rule::dft);
}

} // namespace
