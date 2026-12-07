// fcp_explain (docs/planners/b2.md section 6): the plan B2 chooses for one length under a θ, and
// what it predicts, split by op, by coefficient group and by feature.
//
//   fcp_explain N --theta FILE [--in-place] [--inverse] [--state context|length] [--b1prime-fit]
//               [--ops]
//   fcp_explain --theta-template
//
// It refuses a test length: no fitted planner runs on one before step 1 of docs/prereg.md
// section 2. Exit status: 0 done, 1 no plan or a failed check, 2 a usage error or a refusal.
#include "b2.hpp"
#include "explain.hpp"

#include "fcp/planner/errors.hpp"
#include "prereg_lengths.hpp"

#include <cstdio>
#include <cstdlib>
#include <exception>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>

namespace {

using namespace fcp::planner::model;

int usage(const char *why)
{
    std::fprintf(stderr,
                 "fcp_explain: %s\n"
                 "usage: fcp_explain N --theta FILE [--in-place] [--inverse] "
                 "[--state context|length] [--b1prime-fit] [--ops]\n"
                 "       fcp_explain --theta-template\n",
                 why);
    return 2;
}

std::optional<std::uint64_t> parse_n(std::string_view s)
{
    if (s.empty() || s.size() > 9) {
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

} // namespace

int main(int argc, char **argv)
{
    std::optional<std::uint64_t> n;
    std::string theta_file;
    bool in_place = false;
    bool inverse = false;
    bool fit = false;
    explain_options eo;
    b2_options bo;
    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        if (a == "--theta-template") {
            theta t{};
            t.fill(1.0);
            std::fputs("# theta for fcp_explain: one coefficient a line (docs/planners/b2.md)\n",
                       stdout);
            std::fputs(theta_text(t).c_str(), stdout);
            return 0;
        }
        if (a == "--theta" && i + 1 < argc) {
            theta_file = argv[++i];
        } else if (a == "--in-place") {
            in_place = true;
        } else if (a == "--inverse") {
            inverse = true;
        } else if (a == "--b1prime-fit") {
            fit = true;
        } else if (a == "--ops") {
            eo.per_op = true;
        } else if (a == "--state" && i + 1 < argc) {
            const std::string_view s = argv[++i];
            if (s == "context") {
                bo.state = dp_state::context;
            } else if (s == "length") {
                bo.state = dp_state::length;
            } else {
                return usage("--state takes context or length");
            }
        } else if (!n && (n = parse_n(a))) {
            continue;
        } else {
            return usage(("unexpected argument " + std::string(a)).c_str());
        }
    }
    if (!n) {
        return usage("no length N");
    }
    if (theta_file.empty()) {
        return usage("no --theta FILE (fcp_explain --theta-template writes one to start from)");
    }
    if (fit && bo.state != dp_state::context) {
        return usage("--b1prime-fit has B2's state; --state length does not apply");
    }
    if (fcp::prereg::is_test_length(*n)) {
        std::fprintf(stderr,
                     "fcp_explain: %llu is a pre-registered test length; no fitted planner runs "
                     "on one before step 1 of docs/prereg.md section 2\n",
                     static_cast<unsigned long long>(*n));
        return 2;
    }
    try {
        std::ifstream in(theta_file);
        if (!in) {
            std::fprintf(stderr, "fcp_explain: cannot read %s\n", theta_file.c_str());
            return 2;
        }
        const theta t = parse_theta(in);
        const b2_plan p = fit ? b1prime_fit(*n, t, inverse, in_place, bo.params)
                              : b2(*n, t, inverse, in_place, bo);
        std::printf("fcp explain: n = %llu, %s, %s, %s\n", static_cast<unsigned long long>(*n),
                    in_place ? "in place" : "out of place", inverse ? "inverse" : "forward",
                    fit ? "B1'-fit" : (bo.state == dp_state::context ? "B2" : "B2- (state N)"));
        std::fputs(explain(p, fit ? b1prime_fit_theta(t) : t, bo.params, eo).c_str(), stdout);
        return 0;
    } catch (const fcp::planner::unlowerable &e) {
        std::fprintf(stderr, "fcp_explain: no plan at n = %llu: %s\n",
                     static_cast<unsigned long long>(*n), e.what());
        return 1;
    } catch (const std::invalid_argument &e) {
        std::fprintf(stderr, "fcp_explain: %s\n", e.what());
        return 2;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "fcp_explain: %s\n", e.what());
        return 1;
    }
}
