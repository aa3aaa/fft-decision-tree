// The accuracy check of docs/prereg.md section 4 for one plan given as a tree, as step 2 of the
// model freeze (section 2) runs it to write results/prereg/accuracy-model-v1.tsv: the tree is
// lowered, its blob hashed, loaded by fcp_load and run on the four pre-registered inputs, and its
// largest error compared with 8·u·L. Untimed. fcp_accuracy (plan_accuracy_main.cpp) runs it over a
// plan list; docs/accuracy.md describes both.
#pragma once

#include "check_plan.hpp"
#include "plan_runner.hpp"
#include "reference.hpp"
#include "sha256.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/tree.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::test {

// N up to this uses the naive double-double sum as the reference; above, the double-double FFT
// (docs/prereg.md section 4).
inline constexpr std::uint64_t kNaiveReferenceMax = 16384;

// The reference of n: all four inputs, against the naive sum or the double-double FFT.
inline std::unique_ptr<reference_set> reference_of(std::uint64_t n)
{
    return n <= kNaiveReferenceMax ? std::make_unique<reference_set>(n)
                                   : std::make_unique<reference_set>(n, 4);
}

// How a verdict, and a list's line for a planner with no plan, begins.
inline constexpr const char *kNoPlan = "no plan: ";

struct accuracy_row {
    std::uint64_t n = 0;
    std::string role;
    std::string sha256 = "-"; // of the blob; "-" when the tree has no plan
    unsigned L = 0;           // the accuracy depth; 0 when the tree has no plan
    double bound = std::numeric_limits<double>::quiet_NaN();
    double error = std::numeric_limits<double>::quiet_NaN(); // the largest of the four
    std::string verdict; // "pass", "fail", "no plan: <limit>" or "rejected: <status>"
};

// fcp_accuracy's file: the two lines it opens with, and a row.
inline std::string accuracy_head(bool inverse, bool in_place)
{
    return std::string("# fcp_accuracy (docs/prereg.md section 4): ") +
           (inverse ? "inverse, " : "forward, ") + (in_place ? "in place\n" : "out of place\n") +
           "n\trole\tsha256\tL\tbound\terror\tverdict\n";
}

inline std::string accuracy_text(const accuracy_row &r)
{
    auto num = [](double v) -> std::string {
        if (std::isnan(v)) {
            return "NA";
        }
        char buf[40];
        std::snprintf(buf, sizeof buf, "%.6e", v);
        return buf;
    };
    return std::to_string(r.n) + '\t' + r.role + '\t' + r.sha256 + '\t' +
           (r.L == 0 ? std::string("-") : std::to_string(r.L)) + '\t' + num(r.bound) + '\t' +
           num(r.error) + '\t' + r.verdict + '\n';
}

// pass when the error is at most the bound; fail otherwise, a NaN error included.
inline std::string verdict_of(double error, double bound)
{
    return error <= bound ? "pass" : "fail";
}

// The check of t, a tree of length n, against r (reference_of(n)). Throws std::invalid_argument
// for a tree of another length or one that lower() refuses as malformed.
inline accuracy_row check_tree(std::uint64_t n, const std::string &role, const planner::tree &t,
                               bool inverse, bool in_place, const reference_set &r)
{
    if (t.n != n) {
        throw std::invalid_argument("plan_accuracy: a tree of length " + std::to_string(t.n) +
                                    " given for " + std::to_string(n));
    }
    accuracy_row row;
    row.n = n;
    row.role = role;
    format::plan p;
    try {
        p = planner::lower(t, inverse, in_place);
    } catch (const planner::unlowerable &e) {
        row.verdict = std::string(kNoPlan) + e.what();
        return row;
    }
    const std::vector<std::uint8_t> blob = format::serialize(p);
    row.sha256 = sha256_hex(blob);
    row.L = planner::accuracy_depth(planner::with_kernel_depths(t));
    row.bound = ref::error_bound(row.L);
    const loaded_plan lp(blob);
    const std::string load = load_error(lp, n, inverse, in_place);
    if (!load.empty()) {
        row.verdict = "rejected: " + load;
        return row;
    }
    row.error = max_error(lp, r, inverse);
    row.verdict = verdict_of(row.error, row.bound);
    return row;
}

} // namespace fcp::test
