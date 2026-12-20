// What the accuracy file's tests share: six made-up fits, and the file as fcp_accuracy writes it,
// made in memory by its own code (tests/plan_accuracy.hpp). It runs plans, and times nothing.
#pragma once

#include "plan_accuracy.hpp"
#include "slot_fake.hpp"

#include "b2.hpp"
#include "features.hpp"

#include "fcp/planner/tree.hpp"

#include <cstdint>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace fcp::test {

using namespace slot_fake;
using planner::model::theta;

inline theta filled(double v)
{
    theta t{};
    t.fill(v);
    return t;
}

// The six fits, made up, for an E slot's ten planners.
inline list_request fits(std::vector<std::uint64_t> lengths)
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

inline std::vector<std::string> split_on(const std::string &s, char c)
{
    std::vector<std::string> out;
    std::istringstream in(s);
    for (std::string part; std::getline(in, part, c);) {
        out.push_back(part);
    }
    return out;
}

// What fcp_accuracy writes for accuracy_plans's text.
inline std::string checked(const std::string &plans)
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

} // namespace fcp::test
