// The plan-tree IR (M2, PR P3): the algorithm a planner chose for one transform, before it is
// lowered to a plan (compose.hpp). A tree says which family runs at every node and with what
// split, convolution length and options; it says nothing about placement (in place or not) or
// direction, which are arguments of the lowering. A tree with its direction and placement is to
// name exactly one plan (every lowering keeps to that), so a plan list can rebuild a blob from
// its tree. So under IN_PLACE, a tree that stockham() writes, with an odd number of passes, ends
// with its last pass in place (stockham-ct.md section 5, ending (a): M1's default,
// odd_last::in_place); any other odd split takes a second scratch buffer there (composition.md
// section 3). M1's other ending, (b), the last pass into scratch and a COPY back
// (odd_last::copy), is no tree's lowering: no candidate of docs/plan.md section 3 is that ending,
// so a planner of trees never writes it. validate.hpp checks a tree and its plan.
#pragma once

#include "fcp/plan.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fcp::planner {

// The candidate kinds of docs/plan.md section 3 ("Candidates per node"), numbered as there. A
// node's kind is its candidate kind; Rader's form is part of it (5 or 6).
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

// One node. The fields each kind uses, and its children (the sub-transforms), are:
//
//   codelet       n in {2, 3, 4, 5, 7, 8, 16}: one codelet op. No children.
//   direct        n in [1, 64]: one GENERIC DFT op of radix n (for n = 1, the identity: one
//                 COPY). This is the generic r leaf and the whole-plan direct DFT alike
//                 (direct.hpp), and it is GENERIC even when n has a codelet. No children.
//   cooley_tukey  radices: the ordered split r_1 ... r_k, k >= 2, product n, run as Stockham
//                 passes (stockham-ct.md); order: DIT (TW_IN) or DIF (TW_OUT). A pass is the DFT
//                 of length its radix. By default that is one op, a leaf: the codelet for a
//                 fixed radix, the GENERIC DFT (direct) for any other radix <= 64. A child
//                 replaces it, of length that radix: a direct leaf of a fixed radix (the pass
//                 run GENERIC: stockham_options::generic_pass) or a tree that is not a leaf (a
//                 nested Rader block, rader.md section 6.3). A radix above 64 needs one.
//                 Children, so that each tree has one form: none, when every pass is the
//                 default; one, when only the twiddle-free pass (pass 1 under DIT, pass k under
//                 DIF) is not; k, one per pass in pass order with the defaults written out, when
//                 a twiddled pass is not.
//   good_thomas   variant: scratch, direct or rotated (good-thomas.md). Children: k >= 2, one
//                 per factor, n1 first; the factors are the children's n, pairwise coprime,
//                 with product n.
//   rader_*       n = p, an odd prime; m: the correlation length M, p - 1 in form (a) (kind 5),
//                 a 7-smooth length in [2p - 3, next power of two] in form (b) (kind 6);
//                 kernel_depth: K (below); fuse: the kernel CMUL folded into the second
//                 transform's pass 1 (rader.md section 6.4), which is then a DIT cooley_tukey
//                 node whose pass 1 is its codelet, the default. Children: exactly two, the
//                 first and the second transform of length M (the forward inner transform and
//                 the inverse one of the convolution; both run in the plan's direction, rader.md
//                 section 2). lower_rader.py's `child` option is the kind of the Rader nodes
//                 nested inside them, which each level states for itself.
//   bluestein     m: the convolution length M, 7-smooth in [2n - 1, next power of two];
//                 kernel_depth: K. Children: exactly two, the first and the second transform of
//                 length M (bluestein.md).
//   adapter       adapter: which one (docs/plan.md section 3, candidate 8). Children: exactly
//                 one, of the same n.
//
// kernel_depth is the K of the accuracy depth (accuracy_depth below): the depth of the tree of
// the planner's own FFT that computes the kernel spectrum of length M (kernel_fft.hpp,
// kernel_fft_depth), recorded by the Rader and Bluestein lowerings. It is empty until recorded.
//
// Every field a kind does not use holds its default value. The make functions below build each
// kind; they check nothing (validate_tree does), so a test can build a malformed tree with them.
struct tree {
    candidate kind = candidate::direct;
    std::uint64_t n = 1;           // the node's transform length (p for Rader)
    std::vector<unsigned> radices; // cooley_tukey: the ordered split, product n
    split_order order = split_order::dit;
    gt_variant variant = gt_variant::scratch;
    std::uint64_t m = 0;                  // rader_* and bluestein: the convolution length M
    std::optional<unsigned> kernel_depth; // rader_* and bluestein: K, once recorded
    bool fuse = false;                    // rader_*: the kernel CMUL folded into a TW_IN pass
    adapter_kind adapter = adapter_kind::to_scratch;
    std::vector<tree> children;

    friend bool operator==(const tree &, const tree &) = default;
};

// A planner's answer for one transform: the tree it chose and that tree lowered.
struct planned_tree {
    tree chosen;
    format::plan plan;
};

// The name of the first field of t that its kind does not use and that is not at its default
// ("radices", "order", "variant", "m", "kernel_depth", "fuse", "adapter"), or an empty view. It
// looks at t alone, not its children. to_text and validate_tree both refuse such a node.
std::string_view stray_field(const tree &t);

// Whether t is the leaf a cooley_tukey pass of radix t.n runs by default: the codelet, or the
// direct DFT of a length without one.
bool is_default_pass(const tree &t);

// ---- Building trees --------------------------------------------------------------------------

tree codelet_node(std::uint64_t r);
tree direct_node(std::uint64_t n);
// n is the product of the radices (std::invalid_argument if it passes 2^64).
tree stockham_node(std::vector<unsigned> radices, split_order order,
                   std::optional<tree> pass_child = std::nullopt);
// The cooley_tukey node whose pass i runs per_pass[i], leaves included, in the canonical form
// above: no child or one when the twiddled passes are all the default, else all k. Throws
// std::invalid_argument unless there is one tree per radix.
tree stockham_passes_node(std::vector<unsigned> radices, split_order order,
                          std::vector<tree> per_pass);
// n is the product of the factors' n (std::invalid_argument if it passes 2^64).
tree gt_node(gt_variant variant, std::vector<tree> factors);
// Form (a): m = p - 1.
tree rader_a_node(std::uint64_t p, tree first, tree second,
                  std::optional<unsigned> kernel_depth = std::nullopt, bool fuse = false);
tree rader_b_node(std::uint64_t p, std::uint64_t m, tree first, tree second,
                  std::optional<unsigned> kernel_depth = std::nullopt, bool fuse = false);
tree bluestein_node(std::uint64_t n, std::uint64_t m, tree first, tree second,
                    std::optional<unsigned> kernel_depth = std::nullopt);
tree adapter_node(adapter_kind kind, tree child);

// The tree of the plan stockham(n, radices, opt) writes (planner.hpp), with opt.tw given as
// `order` and opt.generic_pass as `generic_pass`. Placement is not part of a tree, and the tree
// means the default odd-k ending (above): the plan written with opt.odd = copy has this tree
// too, but is not its lowering. n = 1 with no radices is `direct 1`; one radix is a leaf
// (codelet r for a fixed radix, unless generic_pass makes it GENERIC, and direct r otherwise);
// two or more are a cooley_tukey node, with a direct child at the twiddle-free pass when
// generic_pass makes a fixed radix GENERIC there. Throws std::invalid_argument when the radices
// do not multiply to n.
tree stockham_tree(std::uint64_t n, std::span<const unsigned> radices, split_order order,
                   bool generic_pass);

// ---- The canonical text form -----------------------------------------------------------------
//
// One line, used for the B0 pin, the plan lists of docs/prereg.md and the audit strata. Every
// node is its head, then each child as " (" child ")", in order:
//
//   node      = head *( " (" node ")" )
//   head      = "codelet " N
//             / "direct " N
//             / "stockham " N " " order " [" [ N *( " " N ) ] "]"
//             / "gt " N " " variant
//             / "rader " N " " form " M=" N [ " K=" N ] [ " fuse" ]
//             / "bluestein " N " M=" N [ " K=" N ]
//             / "adapter " N " " adapter
//   order     = "dit" / "dif"
//   variant   = "scratch" / "direct" / "rotated"
//   form      = "a" / "b"                      ; candidate 5 / 6
//   adapter   = "to_scratch" / "in_place_by_copy"
//   N         = "0" / %x31-39 *DIGIT           ; decimal, no sign, no leading zero
//
// The first N of every head is the node's n; [..] lists the radices, M= is m, K= the recorded
// kernel_depth (absent while it is not recorded). Single spaces exactly as written, nothing
// before or after. Examples:
//
//  stockham 1024 dit [16 16 4]
//  gt 768 scratch (codelet 3) (stockham 256 dit [16 16])
//  bluestein 1031 M=2100 K=12 (stockham 2100 dit [7 5 5 4 3]) (stockham 2100 dit [7 5 5 4 3])
//  stockham 178 dit [89 2] (rader 89 a M=88 (stockham 88 dit [11 8]) (stockham 88 dit [11 8]))
//
// (the last: a nested Rader block as pass 1, with its two transforms; K= is absent because K is
// not recorded yet).
//
// The text is the tree, field for field: from_text(to_text(t)) == t for every tree to_text
// accepts, and to_text(from_text(s)) == s for every s from_text accepts. It is syntax only: a
// malformed tree (a wrong product, say) prints and parses, and validate_tree rejects it.
//
// to_text throws std::invalid_argument for a tree it cannot print exactly: a kind or enum value
// outside the lists above, or a field its kind does not use that is not at its default.
// from_text throws std::invalid_argument for text outside the grammar, a number above its
// field's range (2^64 - 1 for n and M, 2^32 - 1 for a radix and K), or nesting deeper than 256.
std::string to_text(const tree &t);
tree from_text(std::string_view text);

// ---- The accuracy depth L --------------------------------------------------------------------
//
// The L of the hard bound ||yhat - y||_2 / ||y||_2 <= 8*u*L (docs/plan.md section 3, Accuracy):
// "L sums ceil(log2 len) over the transform nodes on the plan's longest path, counting each
// convolution's three transforms." Decision D3 (M2) makes it exact: L = d(root), with
//
//   d(node)     = ceil(log2 n) + extra(node)
//   extra(node) = 0                                for a leaf (codelet, direct: one op);
//               = max over the children of extra   for a factorisation (cooley_tukey's passes,
//                                                  good_thomas's factors), 0 without children,
//                                                  because ceil(log2 n) already covers the factor
//                                                  lengths;
//               = d(first) + K + d(second)         for a convolution (rader_*, bluestein), K its
//                                                  kernel_depth: the forward inner transform, the
//                                                  kernel transform and the inverse one;
//               = extra(child)                     for an adapter, which passes d through.
//
// So a Stockham tree of length n has L = ceil(log2 n), M1's value (planner.hpp's
// accuracy_depth(n)), and Rader with a smooth M and K = ceil(log2 M) has
// ceil(log2 p) + 3*ceil(log2 M). A nested convolution sits inside both transforms of its parent,
// so it counts twice along the path. That is D3 as written: a convolution's error is the sum of
// its three transforms' errors, and a block nested in both adds to each. It roughly doubles L at
// each level of a Rader chain: with K = ceil(log2 M) at every level, rader.md's all-(a) chains have
// L = 786 for 4079 and 1506 for 2879 (tests/tree_test.cpp), where counting each nested level once
// would give 196 and 228. With the K the Rader lowering records (kernel_fft_depth), 4079 has
// L = 1200 (tests/rader_test.cpp). The author confirmed the literal reading: the bound is loose for
// long chains, and L follows the plan's longest path as written.
//
// Throws std::invalid_argument for a node with n == 0, a convolution without exactly two
// children or without a recorded K, an adapter without exactly one child, or an L above
// 2^32 - 1.
unsigned accuracy_depth(const tree &t);

} // namespace fcp::planner
