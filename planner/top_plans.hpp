// The plans of a length with the least cost, in order, ties to the lower rank: the search behind
// Stage B's top 16 (docs/fit.md section 4, docs/planners/top-plans.md). A best-first search over
// the plan space of planner/plan_space.hpp, one choice at a time in rank order, with a cost of
// whole trees and a lower bound for trees with places still open. B1′'s op count is here; B2's
// prediction is in b2_top.hpp. Nothing here times anything. Planner-internal.
#pragma once

#include "natural.hpp"
#include "plan_space.hpp"

#include "fcp/planner/tree.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace fcp::planner::top {

// Costs are exact integers: B1′'s op count, or B2's prediction in θ's fixed point (b2.hpp).
__extension__ typedef unsigned __int128 cost_t;
inline constexpr cost_t kNoPlan = ~cost_t{0};

// What is still open at one place of a partial tree.
enum class open : std::uint8_t {
    none,    // a node, chosen; its children are in kids, each chosen or open
    any,     // any tree the slot takes
    kind,    // a tree of kind k at the slot with its maps, not an adapter
    rest,    // a split's passes after those chosen: product b, the last writing through the
             // destination's map when dst
    gt_rest, // a Good-Thomas node's factors after those chosen: product b
    second,  // a convolution's second transform of length b: any tree, or for Rader a fused one
};

// A tree with places still open. For open::none, node holds the node's own fields and its
// children are in kids (node.children stays empty):
//   - a split: node.radices the radices of its chosen passes, one kid per chosen pass, and a last
//     kid open::rest while passes are left;
//   - a Good-Thomas node: one kid per chosen factor, and a last kid open::gt_rest while factors are
//     left;
//   - a convolution: kids[0] its first transform, kids[1] its second (open::second until chosen;
//     node.fuse then says whether the second is fused, as a split whose pass 1 is a codelet);
//   - an adapter: kids[0] its child.
struct partial {
    open what = open::none;
    tree node;
    std::vector<partial> kids;
    space::slot s;                   // open::any, open::kind
    candidate k = candidate::direct; // open::kind; open::second: the convolution's kind
    std::uint64_t b = 0;             // open::rest, open::gt_rest, open::second (its M)
    bool dst = false;                // open::rest
};

// True when nothing in p is open.
bool is_whole(const partial &p);
// The tree of a whole partial tree; std::logic_error when a place is open.
tree to_tree(const partial &p);
// A whole tree as a partial one with nothing open.
partial whole(const tree &t);
// The length of the tree at p.
std::uint64_t length_of(const partial &p);
// A split's passes in pass order, the defaults written out (tree.hpp keeps 0, 1 or k children).
std::vector<tree> passes_of(const tree &t);
// True when t may complete p: false only when it cannot. Exact for the open places but rest,
// gt_rest and second, which admit any tree of their place.
bool admits(const partial &p, const tree &t);

// The order the search takes: cost() for a whole tree with a plan, and bound() for a partial
// tree, at most the cost of every whole tree that completes it (kNoPlan when none can have a plan).
// Both are asked only for trees of the length the search was started for.
class ranking {
  public:
    virtual ~ranking() = default;
    virtual cost_t bound(const partial &p) = 0;
    virtual cost_t cost(const tree &t) = 0;
};

struct found {
    tree chosen; // K not recorded
    cost_t cost = 0;
    space::natural rank;
};

struct search_options {
    // Skip a tree that has no plan in format v1, and a tree whose plan (forward, out of place) has
    // the bytes of one found before it. Off: every tree of the space, for the tests of the order.
    bool plans_only = true;
    // The search stops with std::runtime_error after this many steps (trees taken from its queue).
    std::uint64_t max_steps = 200'000;
};

struct search_stats {
    std::uint64_t steps = 0;     // partial and whole trees taken from the queue
    std::uint64_t queued = 0;    // trees put in the queue
    std::uint64_t no_plan = 0;   // whole trees without a plan in format v1
    std::uint64_t same_plan = 0; // whole trees whose plan was found before
    std::uint64_t excluded = 0;  // whole trees the caller excluded
    std::uint64_t unbounded = 0; // partial trees whose bound was kNoPlan, dropped
};

// The `count` trees of n, out of place, with the least cost under r, ties to the lower rank in
// space (plan_space::rank), in that order: fewer when n has fewer. A tree exclude() holds true for
// is passed over. Exact: every tree of the space is either returned, or costs more than the last
// one returned, or costs the same and has a higher rank (docs/planners/top-plans.md sections 1
// and 2).
std::vector<found> least(space::plan_space &space, std::uint64_t n, ranking &r, std::size_t count,
                         const std::function<bool(const tree &)> &exclude = {},
                         const search_options &o = {}, search_stats *stats = nullptr);

// B1′'s op count (docs/planners/b1prime.md): add + mul + 2·fma of tree_count, for any tree of the
// space. Its bound is exact: the least count over the trees that complete a partial tree.
class b1prime_ranking final : public ranking {
  public:
    b1prime_ranking();
    ~b1prime_ranking() override;
    cost_t bound(const partial &p) override;
    cost_t cost(const tree &t) override;

  private:
    struct impl;
    std::unique_ptr<impl> m_;
};

} // namespace fcp::planner::top
