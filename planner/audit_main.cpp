// fcp_audit (planner/audit.hpp, docs/prereg.md section 6): the audit sample of every length of a
// split, or of given lengths, as a table.
//
//   fcp_audit --set train|testA|testB|stress [--in-place]
//   fcp_audit N... [--in-place]
//
// Section 6 draws it for the test lengths. It does not depend on the model and times nothing, so
// it may run on them (docs/prereg.md section 2); a single length named on its own must not be a
// test length (deviation 1). The generator restarts at 'FCPAUDI1' for each length.
//
// Output, on stdout: the header "n place stratum rank lowerable tree", tab-separated, then one row
// per plan, lengths ascending and places in the order dealt. stratum is the candidate kind 1 to 7,
// rank is decimal, lowerable is yes or no (compose.hpp: no means the plan leaves the sample, and
// is reported), and tree is the canonical text with no K recorded. Exit status: 0 done, 2 a usage
// error or a refusal.
#include "audit.hpp"
#include "plan_space.hpp"

#include "fcp/planner/compose.hpp"
#include "fcp/planner/tree.hpp"
#include "prereg_lengths.hpp"
#include "rng.hpp"

#include <cstdio>
#include <exception>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {

using namespace fcp::planner;

int usage(const char *why)
{
    std::fprintf(stderr,
                 "fcp_audit: %s\n"
                 "usage: fcp_audit --set train|testA|testB|stress [--in-place]\n"
                 "       fcp_audit N... [--in-place]\n",
                 why);
    return 2;
}

std::optional<std::uint64_t> parse_n(std::string_view s)
{
    if (s.empty() || s.size() > 9 || s[0] == '0') {
        return std::nullopt;
    }
    std::uint64_t v = 0;
    for (const char ch : s) {
        if (ch < '0' || ch > '9') {
            return std::nullopt;
        }
        v = 10 * v + static_cast<std::uint64_t>(ch - '0');
    }
    return v;
}

std::optional<fcp::prereg::split> parse_split(std::string_view s)
{
    using fcp::prereg::split;
    if (s == "train") {
        return split::train;
    }
    if (s == "testA") {
        return split::test_a;
    }
    if (s == "testB") {
        return split::test_b;
    }
    if (s == "stress") {
        return split::stress;
    }
    return std::nullopt;
}

} // namespace

int main(int argc, char **argv)
{
    std::optional<fcp::prereg::split> set;
    std::set<std::uint64_t> named;
    bool in_place = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        if (a == "--set" && i + 1 < argc) {
            set = parse_split(argv[++i]);
            if (!set) {
                return usage("--set takes train, testA, testB or stress");
            }
        } else if (a == "--in-place") {
            in_place = true;
        } else if (const auto n = parse_n(a)) {
            named.insert(*n);
        } else {
            return usage(("unknown argument " + std::string(a)).c_str());
        }
    }
    if (set.has_value() == !named.empty()) {
        return usage("give --set or lengths, not both");
    }

    std::vector<std::uint64_t> lengths;
    if (set) {
        for (const auto &[n, sp] : fcp::prereg::lengths()) {
            if (sp == *set) {
                lengths.push_back(n);
            }
        }
    } else {
        for (const std::uint64_t n : named) {
            if (fcp::prereg::is_test_length(n)) {
                return usage(("refused: " + std::to_string(n) +
                              " is a test length; use --set (docs/prereg.md section 2)")
                                 .c_str());
            }
            lengths.push_back(n);
        }
    }

    try {
        space::plan_space s;
        std::string out = "n\tplace\tstratum\trank\tlowerable\ttree\n";
        for (const std::uint64_t n : lengths) {
            fcp::ref::SplitMix64 g(audit::kAuditSeed);
            for (const audit::audit_plan &p :
                 audit::audit_sample(s, n, in_place, [&g] { return g.next(); })) {
                out += std::to_string(n) + '\t' + std::to_string(p.place) + '\t' +
                       std::to_string(static_cast<unsigned>(p.stratum)) + '\t' + p.rank.decimal() +
                       '\t' + (lowerable(p.t, in_place) ? "yes" : "no") + '\t' + to_text(p.t) +
                       '\n';
            }
        }
        std::fputs(out.c_str(), stdout);
    } catch (const std::exception &e) {
        std::fprintf(stderr, "fcp_audit: %s\n", e.what());
        return 2;
    }
    return 0;
}
