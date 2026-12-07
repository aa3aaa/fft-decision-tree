// fcp explain (docs/planners/b2.md section 6): what B2 predicts for the plan it chose, split by
// op, by coefficient group and by feature, and θ as text. Planner-internal: tools/explain and the
// tests use it.
#pragma once

#include "b2.hpp"
#include "features.hpp"

#include <istream>
#include <string>

namespace fcp::planner::model {

// θ from text: one coefficient a line, `name value`, with the names features() gives, each name
// once and none missing. Blank lines and text from '#' on are ignored. Throws
// std::invalid_argument naming the line for anything else, and what check_theta throws.
theta parse_theta(std::istream &in);

// θ as parse_theta reads it, in feature order, each value with 17 significant digits so that it
// reads back to the same double.
std::string theta_text(const theta &t);

struct explain_options {
    bool per_op = false; // a line for each op of the plan
};

// The report for p, the plan that b2() or b1prime_fit() made with θ t and params: its tree, its
// prediction (exactly, as the DP sums it), the share of each group and the term of each feature
// with φ above 0, and with o.per_op each op's own prediction.
std::string explain(const b2_plan &p, const theta &t, const feature_params &params,
                    const explain_options &o = {});

} // namespace fcp::planner::model
