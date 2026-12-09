// The plans B2 searches, counted, enumerated by rank and drawn uniformly
// (docs/planners/plan-space.md): the counting DP and plan enumeration of docs/plan.md section 3 and
// docs/prereg.md section 6, which Stage B's random plans, B4's plan count and the audit sample use.
// No θ and no timing: nothing here depends on the model, so it may run on any length
// (docs/prereg.md section 2, "Untimed work on test lengths"). Planner-internal.
#pragma once

#include "natural.hpp"

#include "fcp/planner/tree.hpp"

#include <cstdint>
#include <functional>
#include <memory>

namespace fcp::planner::space {

// The trees a place takes (docs/planners/b2.md section 4): any tree (the root, a convolution's
// transforms), a split's pass (no split), a Good-Thomas factor (no Good-Thomas node).
enum class position : std::uint8_t { any, pass, factor };

// One place: its length, what it takes, whether its source or destination goes through an index
// map, and whether it is the root of an IN_PLACE plan. These decide which trees it takes; the
// strides do not.
struct slot {
    std::uint64_t n = 1;
    position pos = position::any;
    bool src_mapped = false;
    bool dst_mapped = false;
    bool in_place = false;
};

// The plans of a length are the trees B2 searches at its root (docs/planners/b2.md sections 4
// and 5), each of which lowers to one plan in a given placement. In rank order, a place's trees
// come by candidate kind (docs/plan.md section 3, 1 to 7), an adapter taking its child's kind and
// coming after that kind's other trees (to_scratch, then in_place_by_copy); within a kind as
// docs/planners/plan-space.md section 3 lists. So at the root the audit sample's strata are runs of
// ranks.
class plan_space {
  public:
    plan_space();
    ~plan_space();
    plan_space(const plan_space &) = delete;
    plan_space &operator=(const plan_space &) = delete;

    // The plans of length n, 1 <= n <= 2^20 (B2's domain; std::invalid_argument otherwise).
    natural count(std::uint64_t n, bool in_place);
    // Those whose root kind is k (an adapter root takes its child's), for k a candidate 1 to 7;
    // std::invalid_argument for the adapter.
    natural count(std::uint64_t n, bool in_place, candidate k);
    // The rank of the first plan of kind k: the plans of kinds before k.
    natural first_rank(std::uint64_t n, bool in_place, candidate k);

    // The plan of rank r < count(n, in_place); std::out_of_range otherwise. No kernel_depth is
    // recorded: lowering records it.
    tree at(std::uint64_t n, bool in_place, const natural &r);
    // The rank of t among the plans of t.n, kernel_depth ignored; std::invalid_argument when t is
    // not one of them (another variant, a nested split, a non-canonical node, ...).
    natural rank(const tree &t, bool in_place);

    // The same for any place, as the recursion sees it.
    natural count(const slot &s);
    tree at(const slot &s, const natural &r);
    natural rank(const tree &t, const slot &s);

    // The parts of a place below its kind, for the search of planner/top_plans.cpp, which opens a
    // tree one choice at a time in rank order (docs/planners/top-plans.md section 2).
    //
    // The trees of kind k, not adapters, at length n in position pos with these maps (k a
    // candidate 1 to 7), and the one of rank r among them.
    natural own_count(std::uint64_t n, position pos, candidate k, bool src, bool dst);
    tree own_at(candidate k, std::uint64_t n, bool src, bool dst, const natural &r);
    // A split's passes after its first, b their product, the last writing through the
    // destination's map when dst; the passes of rank r among them, appended to radices and passes.
    natural rest_count(std::uint64_t b, bool dst);
    void rest_at(std::uint64_t b, bool dst, const natural &r, std::vector<unsigned> &radices,
                 std::vector<tree> &passes);
    // A Good-Thomas node's factors after its first, b their product, and those of rank r,
    // appended.
    natural gt_rest_count(std::uint64_t b);
    void gt_rest_at(std::uint64_t b, const natural &r, std::vector<tree> &factors);
    // A Rader node's fused second transforms of length M, and the one of rank r.
    natural fused_count(std::uint64_t M);
    tree fused_at(std::uint64_t M, const natural &r);

  private:
    struct impl;
    std::unique_ptr<impl> m_;
};

// A rank below c >= 1, drawn as docs/prereg.md section 6 draws the audit sample's ranks: k 64-bit
// words from next(), the first the least significant, k the number of words that hold c - 1 (at
// least 1); x is kept if x < 2^(64k) - (2^(64k) mod c), and the rank is x mod c. Else k new words.
// With k = 1 this is ref::SplitMix64::below. std::invalid_argument for c = 0.
natural uniform_below(const natural &c, const std::function<std::uint64_t()> &next);

} // namespace fcp::planner::space
