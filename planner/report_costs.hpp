// The report's cost formulas, as written: real operations, with 6 for a complex multiplication and
// 2 for a complex addition. docs/planners/b1.md derives each from what it charges. B1 chooses with
// them (b1.cpp), and tests/b1_test.cpp compares them with exact counts. Planner-internal.
//
// All are exact integers, and none overflows for n <= 2^28.
#pragma once

#include <cstdint>
#include <span>

namespace fcp::planner::report {

// One butterfly of radix r, without its twiddles: r(r - 1) complex additions, and no
// multiplication.
std::uint64_t butterfly(std::uint64_t r);

// The twiddles of one radix-r butterfly: r - 1 complex multiplications.
std::uint64_t twiddles(std::uint64_t r);

// One Cooley-Tukey stage of radix r | n: n/r butterflies with their twiddles, n(2r + 4 - 6/r). A
// transform of length n = r_1 ... r_k costs the sum of its k stages.
std::uint64_t stage(std::uint64_t n, std::uint64_t r);

// The direct DFT: n^2 complex multiplications and n(n - 1) complex additions, 8n^2 - 2n.
std::uint64_t direct_dft(std::uint64_t n);

// Good-Thomas over pairwise coprime factors, each a direct DFT: 8n(n_1 + ... + n_k) - 2kn, where n
// is their product.
std::uint64_t good_thomas(std::span<const std::uint64_t> factors);

// The convolution lengths: the smallest power of two >= 2p - 3, and >= 2n - 1.
std::uint64_t rader_length(std::uint64_t p);
std::uint64_t bluestein_length(std::uint64_t n);

// Padded Rader, L = rader_length(p): 10 L log2(L) + 6L + 4p - 4.
std::uint64_t rader_padded(std::uint64_t p);

// Bluestein, M = bluestein_length(n): 10 M log2(M) + 6M + 12n.
std::uint64_t bluestein(std::uint64_t n);

} // namespace fcp::planner::report
