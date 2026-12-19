// The preflight's check against the model freeze (bench/accuracy_file.hpp).
#include "accuracy_file.hpp"

#include "digest.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/errors.hpp"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <utility>

namespace fcp::bench::slot {

namespace {

const std::string kNoPlan = "no plan: ";

std::string at(const std::string &role, std::uint64_t n)
{
    return role + " at n " + std::to_string(n);
}

bool starts(const std::string &s, const std::string &head)
{
    return s.rfind(head, 0) == 0;
}

std::vector<std::string> fields_of(const std::string &line)
{
    std::vector<std::string> out{""};
    for (const char c : line) {
        if (c == '\t') {
            out.emplace_back();
        } else {
            out.back() += c;
        }
    }
    return out;
}

bool number(const std::string &s, double &x)
{
    char *end = nullptr;
    x = std::strtod(s.c_str(), &end);
    return !s.empty() && end == s.c_str() + s.size();
}

std::string audit_role(std::size_t place)
{
    return std::string("audit_") + (place < 10 ? "0" : "") + std::to_string(place);
}

} // namespace

const std::vector<std::string> &planner_roles()
{
    static const std::vector<std::string> roles{"b0",      "b1",   "b1prime", "b1fit_1", "b1fit_2",
                                                "b1fit_3", "b2_1", "b2_2",    "b2_3",    "b2minus"};
    return roles;
}

std::vector<accuracy_line> read_accuracy(std::istream &in)
{
    std::vector<accuracy_line> out;
    std::map<std::pair<std::uint64_t, std::string>, std::string> verdicts; // by (n, SHA-256)
    drop_set seen;
    std::string line;
    std::size_t count = 0;
    bool header = false;
    auto refuse = [&count](const std::string &why) {
        throw std::invalid_argument("accuracy file line " + std::to_string(count) + ": " + why);
    };
    while (std::getline(in, line)) {
        ++count;
        if (count == 1) {
            if (line != kAccuracyHead) {
                refuse("not \"" + std::string(kAccuracyHead) + "\"");
            }
            continue;
        }
        if (line.empty() || line[0] == '#') {
            continue;
        }
        if (!header) {
            if (line != "n\trole\tsha256\tL\tbound\terror\tverdict") {
                refuse("not fcp_accuracy's header");
            }
            header = true;
            continue;
        }
        const std::vector<std::string> f = fields_of(line);
        if (f.size() != 7 || f[0].empty() || f[0].size() > 9 ||
            f[0].find_first_not_of("0123456789") != std::string::npos) {
            refuse("not a row of it");
        }
        const accuracy_line a{std::stoull(f[0]), f[1], f[2], f[6]};
        const bool planner = std::find(planner_roles().begin(), planner_roles().end(), a.role) !=
                             planner_roles().end();
        if (!planner && !(starts(a.role, "audit_") && role_ok(a.role))) {
            refuse("the role \"" + a.role + "\" is no model-v1 planner's and no audit place");
        }
        if (!out.empty() && a.n < out.back().n) {
            refuse("not in ascending n");
        }
        if (!seen.emplace(a.n, a.role).second) {
            refuse(at(a.role, a.n) + " is there twice");
        }
        const bool none = starts(a.verdict, kNoPlan);
        if (!none && a.verdict != "pass" && a.verdict != "fail" &&
            !starts(a.verdict, "rejected: ")) {
            refuse("the verdict \"" + a.verdict + "\"");
        }
        const bool hex = a.sha256.size() == 64 &&
                         a.sha256.find_first_not_of("0123456789abcdef") == std::string::npos;
        if (none ? a.sha256 != "-" : !hex) {
            refuse("the SHA-256 \"" + a.sha256 + "\" with the verdict \"" + a.verdict + "\"");
        }
        double bound = 0, error = 0;
        const bool both = number(f[4], bound) && number(f[5], error);
        if ((a.verdict == "pass" && !(both && error <= bound)) ||
            (a.verdict == "fail" && both && error < bound)) {
            refuse("the error " + f[5] + " and the bound " + f[4] + " do not give \"" + a.verdict +
                   "\"");
        }
        if (!none) {
            const auto v = verdicts.emplace(std::pair{a.n, a.sha256}, a.verdict).first;
            if (v->second != a.verdict) {
                refuse("one plan at n " + std::to_string(a.n) + " has two verdicts");
            }
        }
        out.push_back(a);
    }
    if (in.bad() || !header) {
        throw std::invalid_argument("accuracy file: no header");
    }
    return out;
}

std::vector<std::uint64_t> eval_lengths(const length_table &t, slot_id s)
{
    const split want = name_of(s)[0] == 'T' ? split::test_b : split::test_a;
    std::vector<std::uint64_t> out;
    for (std::uint64_t n = 1; n <= kMaxListedN; ++n) {
        if (t.of(n) == want) {
            out.push_back(n);
        }
    }
    return out;
}

std::string accuracy_refusal(const std::vector<std::uint64_t> &lengths,
                             const std::vector<accuracy_line> &file,
                             const std::vector<list_row> &rows,
                             const std::vector<named_planner> &planners, drop_set &drops,
                             const std::function<void()> &alive)
{
    if (planners.size() != planner_roles().size() ||
        !std::equal(planners.begin(), planners.end(), planner_roles().begin(),
                    [](const named_planner &p, const std::string &r) { return p.role == r; })) {
        return "the check needs all ten model-v1 planners";
    }
    std::map<std::pair<std::uint64_t, std::string>, const accuracy_line *> of;
    for (const accuracy_line &a : file) {
        of[{a.n, a.role}] = &a;
    }
    std::vector<std::string> roles = planner_roles();
    for (std::size_t k = 0; k < kAuditPlans; ++k) {
        roles.push_back(audit_role(k));
    }
    // What needs no planner comes first.
    for (const std::uint64_t n : lengths) {
        for (const std::string &role : roles) {
            const auto a = of.find({n, role});
            if (a == of.end()) {
                return "accuracy-model-v1.tsv has no line for " + at(role, n);
            }
            if (a->second->verdict != "pass") {
                drops.emplace(n, role);
            }
        }
    }
    std::map<std::pair<std::uint64_t, std::string>, std::string> failed; // by (n, SHA-256)
    for (const accuracy_line &a : file) {
        if (a.verdict != "pass" && a.sha256 != "-") {
            failed[{a.n, a.sha256}] = a.verdict;
        }
    }
    for (const list_row &r : rows) {
        if (r.role == "b3m" || r.role == "b4" || r.role == "vdsp") {
            // No line of their own, but the same bytes may have one (§4: never timed).
            if (const auto f = failed.find({r.n, r.sha256}); f != failed.end()) {
                return at(r.role, r.n) + " is listed, but accuracy-model-v1.tsv says \"" +
                       f->second + "\" of the same plan";
            }
            continue;
        }
        const auto a = of.find({r.n, r.role});
        if (a == of.end()) {
            return at(r.role, r.n) + " is listed, but not in accuracy-model-v1.tsv";
        }
        if (a->second->verdict != "pass") {
            return at(r.role, r.n) + " is listed, but accuracy-model-v1.tsv says \"" +
                   a->second->verdict + "\"";
        }
        if (a->second->sha256 != r.sha256) {
            return "the listed plan of " + at(r.role, r.n) + " is not accuracy-model-v1.tsv's";
        }
    }
    for (const std::uint64_t n : lengths) {
        for (const named_planner &p : planners) {
            std::string sha = "-";
            try {
                sha = sha256_hex(format::serialize(p.plan(n).second));
            } catch (const planner::unlowerable &) {
                // no plan here: "-", as the file has it
            }
            if (const std::string &want = of.at({n, p.role})->sha256; sha != want) {
                return at(p.role, n) + " plans " + (sha == "-" ? "nothing" : sha) +
                       ", but accuracy-model-v1.tsv has " + (want == "-" ? "no plan" : want);
            }
        }
        if (alive) {
            alive();
        }
    }
    return "";
}

} // namespace fcp::bench::slot
