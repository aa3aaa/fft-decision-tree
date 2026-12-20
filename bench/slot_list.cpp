// fcp_slotlist's logic (bench/slot_list.hpp).
#include "slot_list.hpp"

#include "accuracy_file.hpp"
#include "audit.hpp"
#include "b2.hpp"
#include "digest.hpp"
#include "plan_space.hpp"
#include "rng.hpp"
#include "vdsp.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/b0.hpp"
#include "fcp/planner/b1.hpp"
#include "fcp/planner/b1prime.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/tree.hpp"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <set>
#include <stdexcept>

namespace fcp::bench::slot {

namespace {

using planner::model::b2_options;
using planner::model::dp_state;
using planner::model::theta;

std::string at(const std::string &role, std::uint64_t n)
{
    return role + " at n " + std::to_string(n);
}

std::string audit_role(unsigned place)
{
    char buf[16];
    std::snprintf(buf, sizeof buf, "audit_%02u", place);
    return buf;
}

// Collects one length's lines, and the notes for roles left without one.
class length_lines {
  public:
    length_lines(std::uint64_t n, made_list &out) : n_(n), out_(out) {}

    // A planner's line: its chosen tree as text, checked to lower to the planner's own bytes.
    // `plan` returns the tree and its plan, or throws planner::unlowerable for no plan at n.
    void planner(const std::string &role,
                 const std::function<std::pair<planner::tree, format::plan>()> &plan)
    {
        std::pair<planner::tree, format::plan> p;
        try {
            p = plan();
        } catch (const planner::unlowerable &e) {
            out_.notes.push_back(at(role, n_) + ": no plan (" + e.what() + ")");
            return;
        }
        list_row r{n_, role, planner::to_text(p.first), ""};
        const std::string own = sha256_hex(format::serialize(p.second));
        r.sha256 = sha256_hex(blob_of(r));
        if (r.sha256 != own) {
            throw std::logic_error("the tree of " + at(role, n_) +
                                   ", written as text and read back, lowers to other bytes than "
                                   "the planner's plan");
        }
        out_.rows.push_back(std::move(r));
    }

    // An audit plan's line: the tree is the plan, lowered as fcp_slot lowers it.
    void audit(const std::string &role, const planner::tree &t)
    {
        list_row r{n_, role, planner::to_text(t), ""};
        try {
            r.sha256 = sha256_hex(blob_of(r));
        } catch (const planner::unlowerable &e) {
            out_.notes.push_back(at(role, n_) + ": no plan (" + e.what() + ")");
            return;
        }
        out_.rows.push_back(std::move(r));
    }

    void vdsp(vdsp_rule rule)
    {
        const bool fft = rule == vdsp_rule::fft_else_dft && vdsp::accepts(n_, vdsp::entry::fft);
        const bool dft = !fft && vdsp::accepts(n_, vdsp::entry::dft);
        if (!fft && !dft) {
            out_.notes.push_back(at(kVdspKey, n_) + ": vDSP takes neither entry point here" +
                                 (rule == vdsp_rule::dft ? " (dft asked)" : ""));
            return;
        }
        out_.rows.push_back(
            {n_, kVdspKey,
             "vdsp:" + std::string(vdsp::name(fft ? vdsp::entry::fft : vdsp::entry::dft)), "-"});
    }

  private:
    std::uint64_t n_;
    made_list &out_;
};

std::pair<planner::tree, format::plan> pair_of(planner::planned_tree p)
{
    return {std::move(p.chosen), std::move(p.plan)};
}

std::pair<planner::tree, format::plan> pair_of(planner::model::b2_plan p)
{
    return {std::move(p.chosen), std::move(p.plan)};
}

} // namespace

bool parse_vdsp_rule(const std::string &s, vdsp_rule &out)
{
    if (s == "none") {
        out = vdsp_rule::none;
    } else if (s == "dft") {
        out = vdsp_rule::dft;
    } else if (s == "fft-else-dft") {
        out = vdsp_rule::fft_else_dft;
    } else {
        return false;
    }
    return true;
}

std::string name_of(vdsp_rule r)
{
    switch (r) {
    case vdsp_rule::none:
        return "none";
    case vdsp_rule::dft:
        return "dft";
    case vdsp_rule::fft_else_dft:
        return "fft-else-dft";
    }
    return "?";
}

std::string request_refusal(const length_table &t, const list_request &q)
{
    if (!t.ok()) {
        return "the lengths table does not parse";
    }
    if (is_part(q.slot)) {
        return name_of(q.slot) + " plans B3m and B4 in parts and takes no list";
    }
    if (q.lengths.empty()) {
        return "no length";
    }
    if (q.eval) {
        std::vector<std::uint64_t> asked = q.lengths;
        std::sort(asked.begin(), asked.end());
        if (asked != eval_lengths(t, q.slot)) {
            return "a list of record has exactly " + name_of(q.slot) + "'s lengths, each once";
        }
        if (q.partial || q.null_control) {
            return "a list of record leaves nothing out, and the null control is a rehearsal";
        }
    }
    std::set<std::uint64_t> seen;
    for (const std::uint64_t n : q.lengths) {
        if (!q.eval && t.of(n) != split::train) {
            return "n " + std::to_string(n) +
                   " is not a train length: lists are made for rehearsals only, and no fitted "
                   "planner runs on a test length before step 1 of docs/prereg.md §2";
        }
        if (!seen.insert(n).second) {
            return "n " + std::to_string(n) + " is listed twice";
        }
    }
    if (q.audit > kAuditPlans) {
        return "at most " + std::to_string(kAuditPlans) + " audit places";
    }
    const bool gate = is_gate(q.slot);
    if (gate && q.audit > 0) {
        return name_of(q.slot) + " times no audit plan";
    }
    if (gate && q.vdsp != vdsp_rule::none) {
        return name_of(q.slot) + " does not time vDSP";
    }
    if (q.null_control) {
        if (q.slot != slot_id::s1 || q.partial) {
            return "the null control is a whole rehearsal of S1";
        }
        for (std::size_t f = 0; f < 3; ++f) {
            if (!q.b2[f] || q.b1fit[f]) {
                return "the null control takes the θ of B2_1..3, and none of B1′-fit's, whose "
                       "place B2_f's second copy takes";
            }
        }
        return "";
    }
    if (!q.partial) {
        for (std::size_t f = 0; f < 3; ++f) {
            if (!q.b2[f] || !q.b1fit[f]) {
                return "a full list needs the θ of B2_1..3 and of B1′-fit_1..3 (--partial leaves "
                       "planners out)";
            }
        }
        if (!gate && q.audit != kAuditPlans) {
            return name_of(q.slot) + "'s full list has all " + std::to_string(kAuditPlans) +
                   " audit places (--partial leaves some out)";
        }
        if (!gate && q.vdsp == vdsp_rule::none) {
            return name_of(q.slot) +
                   "'s full list names vDSP wherever it is taken: give a --vdsp rule (--partial "
                   "leaves it out)";
        }
    }
    return "";
}

std::vector<named_planner> planners_of(const list_request &q)
{
    const bool gate = is_gate(q.slot);
    std::vector<named_planner> out;
    if (!gate) {
        out.push_back(
            {"b0", [](std::uint64_t n) { return pair_of(planner::b0(n, false, false)); }});
        out.push_back(
            {"b1", [](std::uint64_t n) { return pair_of(planner::b1(n, false, false)); }});
        out.push_back({"b1prime",
                       [](std::uint64_t n) { return pair_of(planner::b1prime(n, false, false)); }});
    }
    for (std::size_t f = 0; f < 3; ++f) {
        if (const std::optional<theta> &th = q.b1fit[f]) {
            out.push_back({"b1fit_" + std::to_string(f + 1), [th = *th](std::uint64_t n) {
                               return pair_of(planner::model::b1prime_fit(n, th, false, false));
                           }});
        }
    }
    for (std::size_t f = 0; f < 3; ++f) {
        if (const std::optional<theta> &th = q.b2[f]) {
            out.push_back({"b2_" + std::to_string(f + 1), [th = *th](std::uint64_t n) {
                               return pair_of(planner::model::b2(n, th, false, false));
                           }});
        }
    }
    if (!gate && q.b2[0]) {
        // B2⁻, with B2_1's coefficients (docs/prereg.md §2, the model-v1 planners).
        out.push_back({"b2minus", [th = *q.b2[0]](std::uint64_t n) {
                           b2_options o;
                           o.state = dp_state::length;
                           return pair_of(planner::model::b2(n, th, false, false, o));
                       }});
    }
    return out;
}

made_list make_list(const length_table &t, const list_request &q)
{
    const std::string why = request_refusal(t, q);
    if (!why.empty()) {
        throw std::invalid_argument(why);
    }
    std::vector<std::uint64_t> lengths = q.lengths;
    std::sort(lengths.begin(), lengths.end());
    made_list out;
    std::optional<planner::space::plan_space> space;
    const std::vector<named_planner> planners = planners_of(q);
    for (const std::uint64_t n : lengths) {
        length_lines lines(n, out);
        const std::size_t first = out.rows.size();
        for (const named_planner &p : planners) {
            lines.planner(p.role, [n, &p] { return p.plan(n); });
        }
        if (q.null_control) {
            // b2_1..3's lines again, as copy_1..3.
            const std::vector<list_row> b2(out.rows.begin() + static_cast<std::ptrdiff_t>(first),
                                           out.rows.end());
            for (list_row r : b2) {
                r.role = std::string("copy_") + r.role.back();
                out.rows.push_back(std::move(r));
            }
        }
        if (q.audit > 0) {
            if (!space) {
                space.emplace();
            }
            // §6: the generator restarts at kAuditSeed for each length, as fcp_audit draws it.
            ref::SplitMix64 g(planner::audit::kAuditSeed);
            for (const planner::audit::audit_plan &p :
                 planner::audit::audit_sample(*space, n, false, [&g] { return g.next(); })) {
                if (p.place < q.audit) {
                    lines.audit(audit_role(p.place), p.t);
                }
            }
        }
        if (q.vdsp != vdsp_rule::none) {
            lines.vdsp(q.vdsp);
        }
    }
    return out;
}

std::string tree_or_why(const named_planner &p, std::uint64_t n)
{
    try {
        return planner::to_text(p.plan(n).first);
    } catch (const planner::unlowerable &e) {
        return std::string("no plan: ") + e.what();
    }
}

std::string accuracy_plans(const length_table &t, const list_request &asked)
{
    list_request q = asked;
    q.audit = kAuditPlans;
    q.vdsp = vdsp_rule::dft;
    q.partial = false;
    if (q.eval && !q.lengths.empty()) {
        throw std::invalid_argument("step 2 checks every test length: it takes no length");
    }
    std::vector<std::uint64_t> all;
    for (const slot_id s : {slot_id::e1, slot_id::t1}) {
        if (q.eval) {
            q.lengths = eval_lengths(t, s);
            all.insert(all.end(), q.lengths.begin(), q.lengths.end());
        }
        q.slot = s;
        if (const std::string why = request_refusal(t, q); !why.empty()) {
            throw std::invalid_argument(why);
        }
    }
    if (q.eval) {
        q.lengths = all;
    }
    std::sort(q.lengths.begin(), q.lengths.end());
    planner::space::plan_space space;
    const std::vector<named_planner> planners = planners_of(q);
    std::string out = "n\trole\ttree\n";
    for (const std::uint64_t n : q.lengths) {
        auto line = [&](const std::string &role, const std::string &tree) {
            out += std::to_string(n) + "\t" + role + "\t" + tree + "\n";
        };
        for (const named_planner &p : planners) {
            line(p.role, tree_or_why(p, n));
        }
        ref::SplitMix64 g(planner::audit::kAuditSeed);
        const std::vector<planner::audit::audit_plan> sample =
            planner::audit::audit_sample(space, n, false, [&g] { return g.next(); });
        for (const planner::audit::audit_plan &p : sample) {
            line(audit_role(p.place), planner::to_text(p.t));
        }
        // n 8 has 34 plans in all, and the file names its other places too (docs/eval.md §6).
        for (auto place = static_cast<unsigned>(sample.size()); place < kAuditPlans; ++place) {
            line(audit_role(place), "no plan: the length has " + std::to_string(sample.size()) +
                                        " plans, and the sample takes each once");
        }
    }
    return out;
}

void add_choices(made_list &m, const std::vector<list_row> &choices)
{
    std::set<std::uint64_t> lengths;
    for (const list_row &r : m.rows) {
        lengths.insert(r.n);
    }
    for (const list_row &r : choices) {
        if (r.role != "b3m" && r.role != "b4") {
            throw std::invalid_argument("the choices have a line of " + at(r.role, r.n) +
                                        ": they are b3m's and b4's");
        }
        if (lengths.count(r.n) == 0) {
            throw std::invalid_argument("the choices have " + at(r.role, r.n) +
                                        ", which is no length of this list");
        }
        m.rows.push_back(r);
    }
    std::stable_sort(m.rows.begin(), m.rows.end(),
                     [](const list_row &a, const list_row &b) { return a.n < b.n; });
}

void drop_failures(made_list &m, const std::vector<accuracy_line> &file, drop_set &drops)
{
    std::set<std::uint64_t> lengths;
    for (const list_row &r : m.rows) {
        lengths.insert(r.n);
    }
    std::map<std::pair<std::uint64_t, std::string>, const accuracy_line *> of;
    for (const accuracy_line &a : file) {
        of[{a.n, a.role}] = &a;
        if (a.verdict != "pass" && lengths.count(a.n) != 0) {
            drops.emplace(a.n, a.role);
        }
    }
    std::vector<list_row> kept;
    for (list_row &r : m.rows) {
        if (r.role == "b3m" || r.role == "b4" || r.role == kVdspKey) {
            kept.push_back(std::move(r));
            continue;
        }
        const auto a = of.find({r.n, r.role});
        if (a == of.end() || a->second->sha256 != r.sha256) {
            throw std::logic_error("accuracy-model-v1.tsv has " +
                                   std::string(a == of.end() ? "no line" : "another plan") +
                                   " for " + at(r.role, r.n));
        }
        if (a->second->verdict == "pass") {
            kept.push_back(std::move(r));
        } else {
            m.notes.push_back(at(r.role, r.n) + ": left out (accuracy: " + a->second->verdict +
                              ")");
        }
    }
    m.rows = std::move(kept);
}

std::string list_text(const std::vector<std::string> &comments, const std::vector<list_row> &rows)
{
    std::string out;
    for (const std::string &c : comments) {
        if (c.find_first_of("\r\n") != std::string::npos) {
            throw std::invalid_argument("a list comment has a line break");
        }
        out += "# " + c + "\n";
    }
    out += "n\trole\ttree\tsha256\n";
    for (const list_row &r : rows) {
        out += std::to_string(r.n) + "\t" + r.role + "\t" + r.tree + "\t" + r.sha256 + "\n";
    }
    return out;
}

} // namespace fcp::bench::slot
