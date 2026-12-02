// Bluestein's algorithm (M2, PR P6): the C++ form of tools/lowerings/lower_bluestein.py, derived
// in docs/lowerings/bluestein.md. bluestein() writes the bytes the model writes for the same
// arguments, except COMPLEX table values: the chirp, roots, twiddles and kernel spectrum of the
// two come from different computations (tests/bluestein_test.cpp holds the kernel to 1e-13 in
// norm and the others to 4e-15).
//
// With the chirp c_j = omega_2n^(j^2 mod 2n) in the plan's direction, X_k = c_k times the linear
// convolution of x_j c_j with conj(c), computed as a cyclic one of length M >= 2n - 1: two DFTs of
// length M in the plan's direction around a product with the kernel spectrum stored in the plan.
// Two transforms of one direction leave the convolution reversed, and the last op undoes that by
// reading element (-k) mod M for output k (bluestein.md section 2).
#pragma once

#include "fcp/plan.hpp"
#include "fcp/planner/tree.hpp"

#include <cstdint>

namespace fcp::planner {

// How the two transforms of length M run. No effect for n = 1, whose M = 1 needs no op.
enum class bluestein_inner : std::uint8_t {
    automatic, // generic for M <= 64, stockham above
    generic,   // one GENERIC DFT op of radix M, also where M has a codelet; needs M <= 64
    stockham,  // one op per fixed-radix pass; at M in {2, 3, 4, 5, 7, 8, 16}, one codelet
};

struct bluestein_options {
    bool inverse = false;
    bool in_place = false;
    // The convolution length M, a 7-smooth length in [2n - 1, the next power of two]; 0: the
    // smallest one.
    std::uint64_t m = 0;
    bluestein_inner inner = bluestein_inner::automatic;
};

// The plan for the length-n DFT, n >= 1: 2k + 4 ops for k ops per transform, or 3 for n = 1
// (bluestein.md section 4).
//
// Throws std::invalid_argument for n = 0 or n >= 2^32 (no format field holds it), for an M outside
// the set above (below 2n - 1, not 7-smooth, or above the next power of two, where docs/plan.md
// section 3 has no candidate and validate_tree refuses the tree; the model takes any 7-smooth
// M >= 2n - 1), for `generic` with M > 64, and for an inner out of range.
//
// Throws unlowerable (errors.hpp) where format v1 cannot hold the plan:
//   - work_elems: 2M > 2^28, the two buffers of the transforms. That is every n > 2^26, at any M;
//   - blob_bytes: a blob past 2^31 bytes, mostly the kernel and the twiddles, at least 32M bytes
//     for M > 64. It binds first. Every n <= 2^24 fits at every M; 2^24 + 1 is the smallest n
//     refused at some M (2^26 for one), 20000001 the smallest refused at the default M
//     (40007520), though it fits at others; and above 23059204 no M fits.
// No other cap of the format is reached. All of this is decided from the arguments, before any
// table is computed.
format::plan bluestein(std::uint64_t n, const bluestein_options &opt);

// The tree bluestein(n, opt) lowers (tree.hpp): bluestein n, with M, the recorded
// K = kernel_fft_depth(M), which is ceil(log2 M) because M is 7-smooth, and both transforms as one
// tree: direct M for a GENERIC op, and otherwise the Stockham tree of the passes (stockham M dit
// with the radices largest first, or codelet M for a single pass). For n = 1 it is bluestein 1 M=1
// K=0 with two children direct 1, the only leaf of length 1; here they stand for no op, because the
// plan for n = 1 has no transform. Direction and placement are not part of a tree, so opt.inverse
// and opt.in_place do not change it. Throws exactly what bluestein throws.
tree bluestein_tree(std::uint64_t n, const bluestein_options &opt);

} // namespace fcp::planner
