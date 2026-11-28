// The IR validator (M2, PR P3; docs/plan.md section 3). A first sketch.
//
// It asserts planner invariants, not safety: fcp_load does those, so a bug injected in M3 still
// reaches the verifier. Each check throws std::logic_error naming the first violation.
#pragma once

#include "fcp/plan.hpp"
#include "fcp/planner/tree.hpp"

namespace fcp::planner {

// Tree well-formedness: products, coprime factors, primes, each M in its allowed set.
void validate_tree(const tree &t);

// validate_tree, plus: the plan's header has t.n and the requested flags, and every op meets the
// innermost-stride rule of docs/plan.md section 3, staged DFT ops (GENERIC, or any INDEXED slot)
// exempted as the executor stages them (core/load.c, decision D15).
void validate(const tree &t, const format::plan &p, bool inverse, bool in_place);

} // namespace fcp::planner
