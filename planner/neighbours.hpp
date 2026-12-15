// Stage B's neighbours (docs/fit.md section 4, docs/planners/neighbours.md): for each fit seed and
// train length, 10 one-edit neighbours of the top 16, out of place. Decision 2 of the author's
// M4 calls, (i) a subtree redraw, with the three rules of 9 Dec:
//   - a neighbour takes a top plan uniformly among those with a node below the root (a top plan
//     with none is skipped), then one of its places below the root uniformly, then a uniform tree
//     of the trees that place takes, which replaces the subtree there;
//   - a split's passes count as places, each pass whether or not the tree writes it as a child;
//   - at a fused Rader node's second transform the place takes the fused transforms
//     (plan_space::fused_*), and at an unfused one the unfused trees: no edit switches fuse.
// So a neighbour is always a tree of the plan space, which the draw checks (plan_space::rank). As
// for the random plans (random_plans.hpp), a tree with no plan in format v1, or with the bytes of
// a plan already in the seed's sample, is drawn again, and a place that takes kMaxTries draws
// without a usable plan stays empty with the places after it. The neighbours are drawn after the
// seed's random plans, with the same generator.
//
// Model-free and untimed. Like the random plans it may run on any length; Stage B's caller keeps
// to train lengths. Planner-internal.
#pragma once

#include "natural.hpp"
#include "plan_space.hpp"
#include "random_plans.hpp"

#include "fcp/planner/tree.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace fcp::planner::sample {

inline constexpr std::size_t kNeighbours = 10;

// A place below the root of a tree, out of place, and the trees it takes.
struct place {
    enum class takes : std::uint8_t {
        // the trees of `at` (plan_space::count and at): a split's pass, a Good-Thomas factor, a
        // convolution's transform other than a fused second one, a tree an adapter is not around;
        slot,
        // a fused Rader node's second transform: plan_space::fused_count(at.n) and fused_at;
        fused,
        // the tree inside an adapter: the trees of the kinds 1 to 7 at `at`, which holds the maps
        // the adapter leaves its child (plan_space::own_count and own_at), not adapters;
        inner,
        // pass 1 of a fused second transform: its codelet, the one tree there.
        fused_pass,
    };
    // How to get there from the root: at a split, the index of a pass (0 to k - 1, whether or not
    // the tree writes it as a child); at any other node, the index of a child.
    std::vector<std::size_t> path;
    takes what = takes::slot;
    space::slot at;
    tree now; // the tree at the place, kernel_depth as the tree has it
};

// The places below the root of t, a tree of length t.n out of place, parents before their
// children and children in order. std::invalid_argument for a split that is not in the canonical
// form tree.hpp gives it, or a node without the children its kind takes.
std::vector<place> places_of(const tree &t);

// t with the tree at p replaced by u, and every kernel_depth cleared. A split is written again in
// its canonical form. std::invalid_argument for a p whose path does not lead to a node of t equal
// to p.now (kernel_depth ignored), or a u whose length is not that place's.
tree replaced(const tree &t, const place &p, const tree &u);

// The number of trees p takes.
space::natural count_at(space::plan_space &s, const place &p);
// The tree of rank r < count_at(s, p) among them, in plan_space's order.
tree tree_at(space::plan_space &s, const place &p, const space::natural &r);

struct neighbour {
    random_plan plan;      // id f<f>n01, f<f>n02, ... in place order (U4 may change it); rank and
                           // tree as plan_space has them, hash and size of its plan
    std::size_t from = 0;  // the index in `tops` of the top plan it edits
    std::size_t place = 0; // the index in places_of(tops[from]) of the place it redraws
};

struct neighbour_stats {
    std::uint64_t draws = 0;   // trees drawn
    std::uint64_t no_plan = 0; // drawn again for having no plan
    std::uint64_t repeats = 0; // drawn again for bytes already in the sample (the top plan itself
                               // when the redraw gives back the tree that was there)
    std::size_t empty = 0;     // places left empty
};

// Seed f's neighbours of n: `count` places in turn. Each draw takes, with words from `next`:
//   1. j = uniform_below(J), the j-th of the J plans of `tops` with a place below the root;
//   2. i = uniform_below(P), the i-th of that plan's P places (places_of);
//   3. r = uniform_below(count_at(place i)), and the neighbour replaced(top, place i,
//      tree_at(place i, r)).
// A neighbour with no plan out of place, or whose plan has the bytes of a plan of `tops`, `taken`
// or an earlier place, is drawn again. `tops` are the seed's top 16 and `taken` its random plans:
// trees of n with plans out of place. For Stage B `next` continues the generator the seed's random
// plans drew from. The draw stops at the first place that takes max_tries draws without a usable
// plan, and at once when no top plan has a place. std::invalid_argument for an f outside 1 to 3
// or a top plan that is not a tree of n out of place in the plan space; otherwise throws what
// plan_space throws for an n outside [1, 2^20] and what lower throws for a tree of tops or taken
// with no plan.
std::vector<neighbour> neighbours(space::plan_space &s, std::uint64_t n, int f,
                                  const std::vector<tree> &tops, const std::vector<tree> &taken,
                                  const std::function<std::uint64_t()> &next,
                                  neighbour_stats *stats = nullptr, std::size_t count = kNeighbours,
                                  std::uint64_t max_tries = kMaxTries);

} // namespace fcp::planner::sample
