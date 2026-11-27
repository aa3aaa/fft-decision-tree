// Lowering a whole tree (M2, PR P7): every node kind, nested, in format v1. A first sketch.
//
// The scope (decision D7): top-level mixed-radix Cooley-Tukey with a nested Rader block of
// either form as pass 1; k-factor Good-Thomas with any lowerable child; adapters. Everything else
// is unlowerable in v1, documented in docs/lowerings/composition.md and excluded the same way
// everywhere.
#pragma once

#include "fcp/plan.hpp"
#include "fcp/planner/tree.hpp"

namespace fcp::planner {

// The plan for t. Throws unlowerable (errors.hpp) for a well-formed tree v1 cannot express, and
// std::invalid_argument for a malformed one.
format::plan lower(const tree &t, bool inverse, bool in_place);

// Whether lower(t, ...) succeeds, decided from the tree alone, without calling lower (so a test
// comparing the two is not vacuous). Shared by B1', B1 and the counting DP.
bool lowerable(const tree &t);

} // namespace fcp::planner
