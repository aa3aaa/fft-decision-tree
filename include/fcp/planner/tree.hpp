// The plan-tree IR (M2, PR P3): the algorithm a planner chose for one transform, before it is
// lowered to a plan (compose.hpp). A first sketch; P3 settles the fields and the text form.
#pragma once

#include "fcp/plan.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace fcp::planner {

// The candidate kinds of docs/plan.md section 3 ("Candidates per node"), numbered as there.
enum class candidate : std::uint8_t {
    codelet = 1,        // a fixed-radix codelet, N in {2, 3, 4, 5, 7, 8, 16}
    direct = 2,         // the generic direct DFT, N <= 64
    cooley_tukey = 3,   // an ordered split, DIT or DIF (Stockham passes)
    good_thomas = 4,    // a coprime split (prime-factor algorithm)
    rader_unpadded = 5, // Rader, form (a): correlation length p - 1
    rader_padded = 6,   // Rader, form (b): padded to a 7-smooth M in [2p - 3, next power of two]
    bluestein = 7,      // Bluestein, M 7-smooth in [2N - 1, next power of two]
    adapter = 8,        // copy to contiguous scratch, or in place through out of place and a copy
};

enum class split_order : std::uint8_t { dit, dif };                // cooley_tukey
enum class gt_variant : std::uint8_t { scratch, direct, rotated }; // good_thomas
enum class adapter_kind : std::uint8_t { to_scratch, in_place_by_copy };

// One node. Children are the sub-transforms: the pass-1 child of a Cooley-Tukey node, the
// factors of a Good-Thomas node, the inner transforms of a Rader or Bluestein node, the wrapped
// node of an adapter.
struct tree {
    candidate kind = candidate::codelet;
    std::uint64_t n = 1;           // the node's transform length
    std::vector<unsigned> radices; // cooley_tukey: the ordered split, product n
    split_order order = split_order::dit;
    gt_variant variant = gt_variant::scratch;
    std::uint64_t m = 0; // rader_padded and bluestein: the convolution length M
    bool fuse = false;   // rader: the kernel CMUL folded into the second DFT's first pass
    adapter_kind adapter = adapter_kind::to_scratch;
    std::vector<tree> children;
};

// A planner's answer for one transform: the tree it chose and that tree lowered.
struct planned_tree {
    tree chosen;
    format::plan plan;
};

// The canonical text form, and its parser (std::invalid_argument for malformed text). Used for
// the B0 pin, the plan lists of docs/prereg.md and the audit strata.
std::string to_text(const tree &t);
tree from_text(std::string_view text);

// The L of the accuracy bound 8*u*L for a tree, by decision D3 (M2).
unsigned accuracy_depth(const tree &t);

} // namespace fcp::planner
