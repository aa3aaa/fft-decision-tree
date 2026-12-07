// fcp_accuracy: the accuracy check of docs/prereg.md section 4 over a plan list (docs/accuracy.md),
// as step 2 of the model freeze runs it to write results/prereg/accuracy-model-v1.tsv. Untimed: it
// prints no duration of any kind.
//
//   fcp_accuracy --plans FILE --out FILE [--inverse] [--in-place]
//
// The plan list is either "n role tree" (tab-separated, the tree in its canonical text) or the
// table fcp_audit writes, whose plans take the role audit_<place>. Its rows must come in
// ascending n, each n's reference computed once. The output has one row per plan: n, role, the
// blob's SHA-256, L, the bound 8·u·L, the largest error over the four inputs, and the verdict
// (pass, fail, "no plan: ..." or "rejected: ..."). It refuses to overwrite --out. Exit status: 0
// done (whatever the verdicts), 2 a usage error, a malformed list or tree, or an output that
// cannot be written.
#include "plan_accuracy.hpp"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace fcp;

int usage(const std::string &why)
{
    std::cerr << "fcp_accuracy: " << why
              << "\nusage: fcp_accuracy --plans FILE --out FILE [--inverse] [--in-place]\n";
    return 2;
}

std::vector<std::string> split_tabs(const std::string &line)
{
    std::vector<std::string> out;
    std::stringstream ss(line);
    std::string f;
    while (std::getline(ss, f, '\t')) {
        out.push_back(f);
    }
    if (!line.empty() && line.back() == '\t') {
        out.emplace_back();
    }
    return out;
}

struct plan_line {
    std::uint64_t n = 0;
    std::string role;
    std::string tree;
};

std::vector<plan_line> read_plans(std::istream &in)
{
    const std::vector<std::string> plain{"n", "role", "tree"};
    const std::vector<std::string> audit{"n", "place", "stratum", "rank", "lowerable", "tree"};
    std::vector<plan_line> out;
    std::string line;
    std::size_t number = 0;
    bool from_audit = false;
    bool header = false;
    while (std::getline(in, line)) {
        ++number;
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const std::vector<std::string> f = split_tabs(line);
        const std::string at = "line " + std::to_string(number) + ": ";
        if (!header) {
            if (f != plain && f != audit) {
                throw std::invalid_argument(at + "not a plan list's header");
            }
            from_audit = f == audit;
            header = true;
            continue;
        }
        if (f.size() != (from_audit ? audit.size() : plain.size()) || f[0].empty() ||
            f[0].size() > 9 || f[0].find_first_not_of("0123456789") != std::string::npos) {
            throw std::invalid_argument(at + "not a plan line");
        }
        plan_line p;
        p.n = std::stoull(f[0]);
        if (from_audit) {
            if (f[1].empty() || f[1].size() > 2 ||
                f[1].find_first_not_of("0123456789") != std::string::npos) {
                throw std::invalid_argument(at + "not an audit place");
            }
            p.role = std::string(f[1].size() == 1 ? "audit_0" : "audit_") + f[1];
        } else {
            p.role = f[1];
        }
        p.tree = f.back();
        if (p.role.empty() || (!out.empty() && p.n < out.back().n)) {
            throw std::invalid_argument(at + "no role, or not in ascending n");
        }
        out.push_back(p);
    }
    if (!header) {
        throw std::invalid_argument("no header");
    }
    return out;
}

std::string num(double v)
{
    if (std::isnan(v)) {
        return "NA";
    }
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.6e", v);
    return buf;
}

} // namespace

int main(int argc, char **argv)
{
    std::string plans, out;
    bool inverse = false, in_place = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--inverse") {
            inverse = true;
        } else if (a == "--in-place") {
            in_place = true;
        } else if ((a == "--plans" || a == "--out") && i + 1 < argc) {
            (a == "--plans" ? plans : out) = argv[++i];
        } else {
            return usage("unknown argument " + a);
        }
    }
    if (plans.empty() || out.empty()) {
        return usage("--plans and --out are required");
    }
    if (std::filesystem::exists(out)) {
        return usage(out + " exists; it is never overwritten");
    }
    try {
        std::ifstream in(plans);
        if (!in) {
            return usage("cannot read " + plans);
        }
        const std::vector<plan_line> list = read_plans(in);
        std::string text = "# fcp_accuracy (docs/prereg.md section 4): ";
        text += inverse ? "inverse, " : "forward, ";
        text += in_place ? "in place\n" : "out of place\n";
        text += "n\trole\tsha256\tL\tbound\terror\tverdict\n";
        std::unique_ptr<test::reference_set> ref;
        std::uint64_t ref_n = 0;
        for (const plan_line &p : list) {
            if (!ref || ref_n != p.n) {
                ref = test::reference_of(p.n);
                ref_n = p.n;
            }
            const test::accuracy_row r =
                test::check_tree(p.n, p.role, planner::from_text(p.tree), inverse, in_place, *ref);
            text += std::to_string(r.n) + '\t' + r.role + '\t' + r.sha256 + '\t' +
                    (r.L == 0 ? std::string("-") : std::to_string(r.L)) + '\t' + num(r.bound) +
                    '\t' + num(r.error) + '\t' + r.verdict + '\n';
        }
        std::ofstream o(out);
        o << text;
        o.close();
        if (!o) {
            return usage("cannot write " + out);
        }
    } catch (const std::exception &e) {
        std::cerr << "fcp_accuracy: " << e.what() << "\n";
        return 2;
    }
    return 0;
}
