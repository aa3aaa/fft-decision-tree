// The candidates of docs/plan.md section 3 for one length, which B1' enumerates (the fitted DP
// will), and the trees B1' makes of them. B1 takes the divisors and the joins from here, B0 the
// joins. Planner-internal.
//
// Candidates 1 and 2 (the leaves) need no list: is_fixed_radix(n) and n <= kRadixMax. An ordered
// split is [first factor, rest], so 3 and 4 need the divisors of n; 5 to 7 need their convolution
// lengths. A planner composes the rest by recursion. The adapters (8) wrap a tree as it is.
#pragma once

#include "fcp/planner/tree.hpp"

#include <cstdint>
#include <vector>

namespace fcp::planner {

// The d with d | n and 1 < d < n, the largest first.
std::vector<std::uint64_t> proper_divisors(std::uint64_t n);

// Whether n is offered the padded candidates 6 and 7: it has a prime factor above 7. A padded
// length is 7-smooth and so never offers them itself, which is why the recursion has no cycle.
bool offers_padded(std::uint64_t n);

// The convolution lengths M offered to n, ascending:
//   rader_unpadded  n - 1, for an odd prime n;
//   rader_padded    the 7-smooth lengths in [2n - 3, next power of two], for an odd prime n that
//                   offers_padded;
//   bluestein       the 7-smooth lengths in [2n - 1, next power of two], for any n, composite
//                   included, that offers_padded;
// and none for any other n. A length above 2^28 is left out, since no plan holds it. Throws
// std::invalid_argument for another kind.
std::vector<std::uint64_t> convolution_lengths(candidate kind, std::uint64_t n);

// The joins below make B1''s choice among trees that tie in its objective (docs/planners/b1prime.md
// section 3): DIT, a flat Good-Thomas in the variant scratch, one tree for both transforms, the
// kernel folded in where it can be. A planner that needs another one takes tree.hpp's nodes: a
// pinned binary Good-Thomas (B0), or DIF, where the choices no longer tie (the fitted DP).

// The DIT split whose pass i runs passes[i], a leaf or any other tree of that radix's length.
tree join_split(std::vector<tree> passes);

// The coprime split with these factors (variant scratch), a factor that is one itself replaced by
// its own factors.
tree join_gt(std::vector<tree> factors);

// Whether a Rader node may fold its kernel into this second transform (tree.hpp): a DIT split whose
// pass 1 is a codelet.
bool can_fuse(const tree &second);

// The convolution with the same tree for both transforms, its kernel folded in where can_fuse.
// `form` is rader_unpadded or rader_padded. K is not recorded.
tree join_rader(candidate form, std::uint64_t p, std::uint64_t m, const tree &transform);
tree join_bluestein(std::uint64_t n, std::uint64_t m, const tree &transform);

} // namespace fcp::planner
