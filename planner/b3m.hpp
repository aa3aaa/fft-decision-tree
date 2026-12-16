// B3m, the measured baseline (docs/planners/b3m.md): B2's DP over contexts (b2.cpp) with each cost
// B2 predicts measured instead (docs/prereg-deviations.md entry 9). It times the pieces of B2's
// candidates, each once per distinct list of op shapes, and at the root the trees good_thomas(),
// good_thomas_ct() and rader() write, whole. What times them is a piece_timer: the harness's
// in-context timer, or a test's stand-in. Planner-internal: the timing tools and the tests use it.
//
// B3m plans test lengths only in E0 and T0 (docs/prereg.md section 2). Every test and every other
// caller runs it on train or unlisted lengths, in rehearsal mode where the timer is the harness's.
#pragma once

#include "dp_costs.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/tree.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace fcp::planner::model {

// What times B3m's pieces. A time is an integer in the timer's own unit (the harness's: ps), so
// that sums over a tree are exact and a tie is a true tie.
class piece_timer {
  public:
    virtual ~piece_timer() = default;
    // The time of piece p in its context, whose ops are s as node_ops.hpp writes them; empty when
    // it has none (no plan for it, or no batch left to take it from).
    virtual std::optional<cost_t> piece(const piece_ref &p, const shape_list &s) = 0;
    // The time of t whole at the root, its plan lower(t, inverse, in_place); empty for none.
    virtual std::optional<cost_t> whole(const tree &t, bool inverse, bool in_place) = 0;
};

// A piece, or a root tree timed whole, that had no time. Every candidate it is part of was left
// out.
struct no_time {
    piece_ref piece;  // piece.kind is piece_kind::other for a root tree
    std::string tree; // a root tree: to_text of it
    std::size_t ops = 0;
};

struct b3m_result {
    bool planned = false;         // chosen has a time and lower() takes it
    tree chosen;                  // K recorded; empty when no candidate at the root had a time
    format::plan plan;            // lower(chosen, inverse, in_place), when planned
    cost_t time = 0;              // the DP's minimum: the sum of chosen's times; kNoCost for none
    std::string none;             // why there is no plan, when not planned
    std::size_t pieces = 0;       // distinct lists of op shapes the timer was asked about
    std::size_t wholes = 0;       // root trees the timer was asked about
    std::vector<no_time> untimed; // in the order the DP met them
};

// The DP's costs for B3m and B4: each piece's time asked of the timer once per distinct list of op
// shapes (shapes_key), each root tree's once (by to_text), and each that has none listed once.
class measured_costs final : public dp_costs {
  public:
    explicit measured_costs(piece_timer &t) : timer_(t) {}
    cost_t piece(const piece_ref &p, const shape_list &s) override;
    cost_t whole(const tree &t, bool inverse, bool in_place) override;

    std::size_t pieces() const
    {
        return pieces_.size();
    }
    std::size_t wholes() const
    {
        return wholes_.size();
    }
    std::vector<no_time> &left_out()
    {
        return out_;
    }

  private:
    piece_timer &timer_;
    std::unordered_map<std::string, cost_t> pieces_;
    std::map<std::string, cost_t> wholes_;
    std::vector<no_time> out_;
};

// The DP's rules for B3m (dp_costs.hpp): B3m's convolution lengths, rader()'s trees timed without
// a bound, ties at the root to the smaller plan bytes of this direction, and each piece with its
// node's maps (piece_plans.hpp).
dp_rules b3m_rules(bool inverse);

// B3m for n. Its choice is the tree of least summed time; lowerable() is asked about it, and when
// it refuses, B3m has no plan at n (docs/prereg-deviations.md entry 6). B3m looks for no second
// best. Throws std::invalid_argument for n outside [1, 2^20], and what the timer throws.
b3m_result b3m(std::uint64_t n, bool inverse, bool in_place, piece_timer &timer);

// The key under which B3m times a piece once: its op shapes, field by field.
std::string shapes_key(const shape_list &s);

} // namespace fcp::planner::model
