// Rader's algorithm for prime lengths (M2, PR P5): the C++ form of tools/lowerings/lower_rader.py,
// derived in docs/lowerings/rader.md. rader() writes the bytes the model writes for the same
// arguments, except COMPLEX table values: the roots, twiddles and kernel spectra of the two come
// from different computations (tests/rader_test.cpp holds the roots and twiddles to 4e-15 and
// the kernels to 1e-13 in norm).
//
// With g the smallest primitive root of p, the p - 1 outputs X[g^t] are x[0] plus a cyclic
// correlation of x[g^m] with omega_p^(g^u), computed by two DFTs of one length N2 in the plan's
// direction and a kernel spectrum K stored in the plan (rader.md section 2).
#pragma once

#include "fcp/plan.hpp"
#include "fcp/planner/tree.hpp"

#include <cstdint>
#include <vector>

namespace fcp::planner {

enum class rader_form : std::uint8_t {
    a, // unpadded: N2 = p - 1
    b, // padded: N2 = M, 7-smooth, with the periodic kernel
};

struct rader_options {
    rader_form form = rader_form::a;
    bool inverse = false;
    bool in_place = false;
    // Fold the kernel CMUL into the second transform's pass 1 (TW_IN, rader.md section 6.4). It
    // applies at every level, nested blocks included, whose N2 is above 64 and has a fixed-radix
    // pass 1, and changes nothing at the others: a plan with no such level is the unfused one.
    bool fuse = false;
    // Form (b)'s M, a 7-smooth length in [2p - 3, the next power of two]; 0: the smallest one.
    // Form (a) has no M, and takes only 0.
    std::uint64_t m = 0;
    // The form of the nested blocks, which do the prime factors of N2 above 64; a padded one has
    // the smallest M. No effect without a nested block, so none in form (b), whose M is 7-smooth.
    rader_form child = rader_form::a;
};

// ---- The index maps (rader.md sections 2 and 4) -----------------------------------------------
//
// With g = primitive_root(p) (numtheory.hpp):
//   rader_input_map:  G[m] = g^m mod p for m < p - 1, where the correlation's input a_m is in IN.
//                     A bijection onto [1, p).
//   rader_output_map: P[0] = 0 and P[1 + t] = g^t mod p for t < p - 1, where element i of the
//                     assembled vector (A_0, D_0, D_1, ...) goes in OUT. A bijection of [0, p).
// They are the plan's tables G and P at the top level. A nested block's tables hold the same two
// maps for its own prime, on B vectors. Each throws std::invalid_argument unless p is an odd
// prime below 2^32.
std::vector<std::uint32_t> rader_input_map(std::uint64_t p);
std::vector<std::uint32_t> rader_output_map(std::uint64_t p);

// ---- The lowering -----------------------------------------------------------------------------

// The plan for the length-p DFT, p an odd prime.
//
// Throws std::invalid_argument for a p that is not an odd prime below 2^32 (p = 2 is the radix-2
// codelet), for an M that form (b) cannot use (below 2p - 3, not 7-smooth, or above the next power
// of two, where docs/plan.md section 3 has no candidate and validate_tree refuses the tree; the
// model takes any 7-smooth M >= 2p - 3), for an m in form (a), and for a form out of range.
//
// Throws unlowerable (errors.hpp) where format v1 cannot hold the plan:
//   - scope: a transform length with two prime factors above 64, at any level, since only pass 1
//     can be a nested block. The smallest such p is 11927 (p - 1 = 2*67*89), with either child
//     form;
//   - buffers: more than 14 SCRATCH buffers. d levels take at most 1 + 2d, and one fewer when the
//     innermost one is of form (a), fused, with two passes. So six levels of form (a) always fit,
//     seven fit only with that fusion, and eight never do. The smallest p refused is 34549
//     (p - 1 = 12*2879, seven levels), fused or not; child form (b) lowers it;
//   - work_elems: N2 >= 2^28, or a work area past 2^28 elements;
//   - the builder's other caps.
format::plan rader(std::uint64_t p, const rader_options &opt);

// The tree rader(p, opt) lowers (tree.hpp): rader p a or b, with M = N2, the recorded K =
// kernel_fft_depth(N2), fuse set where the kernel is folded, and both transforms as one tree: a
// leaf for N2 <= 64 (codelet N2 for a fixed radix, else direct N2), otherwise stockham N2 dit
// with the pass list of rader.md section 6.2, whose pass 1 has a nested Rader block's tree as its
// child when its radix is a prime above 64. Direction and placement are not part of a tree, so
// opt.inverse and opt.in_place do not change it. Throws what rader throws for p, M, the forms,
// two prime factors above 64 and N2 >= 2^28; the limits that depend on the whole plan (buffers,
// work_elems) are not the tree's, so a tree can exist for which rader throws unlowerable.
tree rader_tree(std::uint64_t p, const rader_options &opt);

} // namespace fcp::planner
