// The inside of B1' (planner/b1prime.cpp), for its tests: the counts it adds up, and the DP.
// docs/planners/b1prime.md derives both. Planner-internal.
#pragma once

#include "fcp/planner/counts.hpp"
#include "fcp/planner/tree.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <unordered_map>

namespace fcp::planner {

// The count of every step the closed forms are built from. b1prime() uses executed_rules(); a test
// perturbs one field to see that something depends on it.
struct count_rules {
    std::array<op_count, 17> codelet{};  // [r]: the codelet of fixed radix r, untwiddled
    std::array<op_count, 17> twiddled{}; // [r]: the same with TW_IN or TW_OUT
    op_count generic_term;               // a direct DFT of r > 1 has r^2 of them
    op_count cmul;                       // one element of a CMUL
    op_count addb;                       // one element of an ADDB
};

// What the core runs (counts.hpp).
count_rules executed_rules();

// The closed forms, for a tree validate_tree accepts.
op_count tree_count(const tree &t, const count_rules &rules);

// The cheapest tree of every length asked for, by the objective of tree_count under `rules`. The
// state is the length alone: one entry per length, kept for the next call.
class count_dp {
  public:
    // Throws std::logic_error unless a twiddled codelet costs exactly its codelet and r CMULs in
    // the objective, for every radix: the DP is exact only then.
    explicit count_dp(const count_rules &rules);

    std::uint64_t cost(std::uint64_t n); // the minimum, n >= 1
    tree best(std::uint64_t n);          // the tree that attains it, K not recorded

  private:
    struct choice {
        std::uint64_t cost = 0;
        candidate kind = candidate::direct;
        std::uint64_t part = 0; // the first factor of a split, the M of a convolution
    };
    // The best of each group of candidates, in the order ties are broken; empty where there is
    // none.
    struct entry {
        std::optional<choice> leaf, split, good_thomas, convolution;
    };

    const entry &at(std::uint64_t n);
    choice any(std::uint64_t n);                 // any tree
    std::optional<choice> pass(std::uint64_t n); // a pass of a split: no split
    choice first_factor(std::uint64_t n);        // the first factor of Good-Thomas: no Good-Thomas
    choice later_passes(std::uint64_t n);        // one pass, or a split into several
    tree build(std::uint64_t n, const choice &c);

    count_rules rules_;
    std::unordered_map<std::uint64_t, entry> entries_; // looked up, never iterated
};

} // namespace fcp::planner
