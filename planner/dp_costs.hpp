// What B2's DP (b2.cpp) adds up, as an interface: B2, B2⁻ and B1′-fit cost a piece by θ·φ of its
// ops (docs/planners/b2.md), B3m by its time in its context (docs/planners/b3m.md). The DP, its
// states and its candidates are the same for all of them. Planner-internal.
#pragma once

#include "b2.hpp"
#include "node_ops.hpp"

#include "fcp/planner/tree.hpp"

#include <cstdint>
#include <vector>

namespace fcp::planner::model {

// A cost that is not there: a piece with none leaves out every candidate it is a piece of.
inline constexpr cost_t kNoCost = ~cost_t{0};

// A node's own map on a place it hands a child (compose.cpp), which composes on the map the place
// had: Good-Thomas's input map (on its first factor's src) or output map (on its last factor's
// dst), or Rader's input map (on its first transform's src, unpadded).
struct map_step {
    enum class kind : std::uint8_t { gt_in, gt_out, rader_in };
    kind k = kind::gt_in;
    std::uint64_t n = 0;                // the node's length
    std::uint64_t v = 1;                // gt_in, rader_in: the node's V = B*m; gt_out: its B
    std::vector<std::uint64_t> factors; // gt_in, gt_out: the node's factors, in order
    friend bool operator==(const map_step &, const map_step &) = default;
};

// The maps on a place, the root's side first: position i of the place is position
// f_1(f_2(...f_k(i))) of the buffer the first step's node had there. Empty: no map.
using map_path = std::vector<map_step>;

// One piece of the DP: the node_ops.hpp call that writes its ops (docs/prereg-deviations.md
// entry 9 lists them for B3m).
enum class piece_kind : std::uint8_t {
    leaf,         // leaf_ops(leaf, c)
    codelet_dit,  // codelet_dit(r, l, after, c.B, c.m, edge)
    cmul_dit,     // cmul_dit(r, l, after, c.B, c.m)
    codelet_dif,  // codelet_dif(r, l, after, c.B, c.m, edge)
    cmul_dif,     // cmul_dif(r, l, after, c.B, c.m)
    kernel_pass,  // codelet_kernel(r, after, c.B): pass 1 of a fused second transform, context c
    rader,        // rader_pre(q, M, padded, c), rader_mid(q, M, fused, c), rader_post(q, M, c)
    bluestein,    // bluestein_pre(M, c), bluestein_mid(M, c), bluestein_post(M, c); q = c.n
    adapter_copy, // adapter_copy(adapter, c)
    m1_pass,      // m1_pass(r, l, after, order, m1, on_out) of a root of length c.n
    other,        // what B2 alone costs: B2⁻'s trees where they run, the bound on rader()'s trees,
                  // and the top-plans bounds
};

struct piece_ref {
    piece_kind kind = piece_kind::other;
    context c;                                       // the node's context; m1_pass: the root's
    candidate leaf = candidate::direct;              // leaf
    adapter_kind adapter = adapter_kind::to_scratch; // adapter_copy
    unsigned r = 0;                                  // the passes and m1_pass: the radix
    std::uint64_t l = 1;                             // the product of the radices before the pass
    std::uint64_t after = 1;                         // and after it; m1_pass: its m
    bool edge = false;                               // codelet_dit, codelet_dif
    std::uint64_t q = 0;                             // rader, bluestein: the node's length
    std::uint64_t M = 0;                             // rader, bluestein: the convolution's length
    bool padded = false;                             // rader
    bool fused = false;                              // rader
    split_order order = split_order::dit;            // m1_pass
    m1_kind m1 = m1_kind::plain;                     // m1_pass
    bool on_out = false;                             // m1_pass
    // With dp_rules::map_paths (B3m and B4; docs/planners/b3m.md section 6), set by the DP when it
    // asks for the piece's cost: the maps of its node's src and dst, as the DP first reached the
    // node's context; and for kernel_pass, q: the length of the Rader node whose second transform
    // the DP is costing.
    map_path src_map, dst_map;
};

class dp_costs {
  public:
    virtual ~dp_costs() = default;
    // The cost of piece p, whose ops are s as node_ops.hpp writes them; kNoCost for none.
    virtual cost_t piece(const piece_ref &p, const shape_list &s) = 0;
    // The cost of t whole at the root, whose plan is lower(t, inverse, in_place) (an entry point's
    // tree, docs/planners/b2.md section 5); kNoCost for none.
    virtual cost_t whole(const tree &t, bool inverse, bool in_place) = 0;
};

// B2's costs: Σ θ_f · φ_f of the ops (b2.hpp), the same in both directions.
class theta_costs final : public dp_costs {
  public:
    theta_costs(const fixed_theta &t, const feature_params &params) : theta_(t), params_(params) {}
    cost_t piece(const piece_ref &p, const shape_list &s) override;
    cost_t whole(const tree &t, bool inverse, bool in_place) override;

  private:
    fixed_theta theta_;
    feature_params params_;
};

// Where the DP departs from B2's, for B3m (docs/planners/b3m.md section 3).
struct dp_rules {
    b2_options options;
    // Padded Rader and Bluestein take b3m_lengths(), not every M of convolution_lengths().
    bool b3m_lengths = false;
    // rader()'s trees whose lower bound cannot win are not costed whole (B2's shortcut).
    bool bound_rader_trees = true;
    // At the root, a tie between candidates goes to the lexicographically smaller plan bytes of
    // lower(t, inverse, in_place) (with_kernel_depths), not to B2's order.
    bool root_ties_by_bytes = false;
    bool inverse = false; // the direction whose bytes break those ties
    // Each piece_ref the costs see carries its node's maps (piece_ref::src_map, dst_map).
    bool map_paths = false;
};

// The convolution lengths M B3m and B4 consider (docs/prereg.md section 6): for padded Rader and
// Bluestein, the 4 smallest of convolution_lengths(kind, n), all 7-smooth, and the smallest power
// of two among them, or all of them if there are fewer; for unpadded Rader, its one M.
std::vector<std::uint64_t> b3m_lengths(candidate kind, std::uint64_t n);

// What the DP finds with these costs and rules: its tree (K not recorded) and its minimum, which
// is kNoCost when no candidate at the root has a cost (tree then empty). Throws
// std::invalid_argument for n outside [1, 2^20].
dp_tree dp_minimum(std::uint64_t n, bool in_place, dp_costs &costs, const dp_rules &rules);

// One top-level choice at the root, for B4 (docs/prereg-deviations.md entry 11,
// docs/planners/b4.md section 2): the root's kind and, by kind, a split's order and first radix
// (M1's trees included), a Good-Thomas node's ordered factors, a convolution's M, or an adapter's
// kind. The rest of the tree is the DP's.
struct root_key {
    candidate kind = candidate::direct;
    split_order order = split_order::dit; // cooley_tukey
    std::uint64_t first = 0;              // cooley_tukey: the first radix; a convolution: M
    std::vector<std::uint64_t> factors;   // good_thomas: the factors' lengths in order
    adapter_kind adapter = adapter_kind::to_scratch; // adapter

    friend bool operator==(const root_key &, const root_key &) = default;
    friend auto operator<=>(const root_key &, const root_key &) = default;
};

// The top-level choice of a tree at the root.
root_key key_of(const tree &t);

// The DP's best tree (K not recorded) with one top-level choice, and its cost.
struct root_choice {
    root_key key;
    tree chosen;
    cost_t cost = kNoCost;
};

// For each top-level choice at n that has a cost, the best tree with it: the root's candidates of
// dp_minimum, each kept under its key instead of against all others, ties within a key as the
// root's. Ordered by key. A choice's cost is its pieces' as the DP adds them up, or the whole
// tree's for a tree an entry point names. Throws std::invalid_argument for n outside [1, 2^20].
std::vector<root_choice> dp_root_choices(std::uint64_t n, bool in_place, dp_costs &costs,
                                         const dp_rules &rules);

} // namespace fcp::planner::model
