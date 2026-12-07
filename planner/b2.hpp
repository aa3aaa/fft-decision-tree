// B2, B2⁻ and B1′-fit (docs/planners/b2.md): the DP over contexts that minimises B2's prediction
// Σ θ_f · φ_f (features.hpp) over the candidates of docs/plan.md section 3, and the tree it finds
// lowered with lower(). Planner-internal: the tests, fcp_explain and the fits use it.
//
// The fitted planners are not run on a test length before step 1 of docs/prereg.md section 2:
// every test and tool that calls these with a θ uses train or unlisted lengths only.
#pragma once

#include "fcp/plan.hpp"
#include "fcp/planner/tree.hpp"
#include "features.hpp"

#include <array>
#include <cstdint>

namespace fcp::planner::model {

// A cost in θ's fixed-point unit (below): an exact integer, so equal sums are equal to the last
// bit, a tie is a true tie, and the DP's sum over a tree's nodes is the plan's dot product.
__extension__ typedef unsigned __int128 cost_t;

// θ in fixed point: θ_f = q[f] * 2^exp, q[f] = llround(θ_f * 2^-exp), with exp the least for which
// the largest q is at most 2^52 (exp = 0 when every θ_f is 0). A plan's prediction is
// cost(t, φ) * 2^exp, in θ's unit.
struct fixed_theta {
    std::array<std::uint64_t, kFeatures> q{};
    int exp = 0;
    friend bool operator==(const fixed_theta &, const fixed_theta &) = default;
};

// Throws what check_theta throws.
fixed_theta to_fixed(const theta &t);

// Σ_f q[f] * φ_f.
cost_t cost(const fixed_theta &t, const fvec &phi);

// cost * 2^exp, rounded to a double: the prediction in θ's unit.
double predicted(const fixed_theta &t, cost_t c);

// B2's DP state (docs/planners/b2.md section 4): the node's context (B2), or its length alone
// (B2⁻: below the root every subtree is the one its length gets in the canonical context, costed
// where it runs).
enum class dp_state : std::uint8_t { context, length };

struct b2_options {
    dp_state state = dp_state::context;
    feature_params params;
};

// What the DP finds for one length: its tree (K not recorded) and its minimum.
struct dp_tree {
    tree chosen;
    cost_t cost = 0;
};

// The DP alone, without lowering: the tree whose plan lower(t, *, in_place) has the least
// prediction among the candidates, and that prediction. Throws std::invalid_argument for n outside
// [1, 2^20].
dp_tree b2_tree(std::uint64_t n, const fixed_theta &t, bool in_place, const b2_options &o = {});

struct b2_plan {
    tree chosen;       // K recorded (with_kernel_depths)
    format::plan plan; // lower(chosen, inverse, in_place)
    fvec phi;          // the features of plan's ops (shapes_of)
    cost_t cost = 0;   // the DP's minimum, which the additivity check holds equal to cost(t, phi)
};

// B2 (or B2⁻, by o.state) for n, lowered. Throws std::invalid_argument for n outside [1, 2^20] or
// a θ that check_theta refuses; unlowerable when lower() refuses the tree the DP chose (the
// planner then has no plan at n and looks for no second best: docs/prereg-deviations.md); and
// std::logic_error when the additivity check fails.
b2_plan b2(std::uint64_t n, const theta &t, bool inverse, bool in_place, const b2_options &o = {});

// θ with every coefficient B1′-fit does not keep (feature_info::b1prime_fit) set to 0.
theta b1prime_fit_theta(const theta &t);

// B1′-fit: B2's DP with θ as B1′-fit has it. Throws std::invalid_argument unless every coefficient
// it does not keep is 0, and otherwise what b2 throws.
b2_plan b1prime_fit(std::uint64_t n, const theta &t, bool inverse, bool in_place,
                    const feature_params &params = {});

} // namespace fcp::planner::model
