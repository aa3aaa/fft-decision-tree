// B0 (M2, PR P14; docs/plan.md section 4): the report's decision tree, a model-v1 planner
// (docs/prereg.md section 2). It asks the same questions at every node, and no cost decides
// anything. docs/planners/b0.md states the rules, and tests/b0_test.cpp pins the whole tree, worked
// out from those rules by hand, at the 20 train lengths docs/prereg.md names.
#pragma once

#include "fcp/planner/tree.hpp"

#include <cstdint>

namespace fcp::planner {

// False since PR P14. The registry (baselines.hpp) lists B0 as pending while it is true.
inline constexpr bool kB0Pending = false;

// B0's tree for n, K recorded (with_kernel_depths). It depends on neither direction nor placement.
// n = 1 gives `direct 1`. Throws std::invalid_argument for n = 0 or n > 2^28, before any work, and
// unlowerable (errors.hpp) when the tree needs a convolution longer than 2^28, which no n <= 2^27
// does.
tree b0_tree(std::uint64_t n);

// That tree, lowered in the given direction and placement. Throws unlowerable when its plan passes
// a cap of format v1.
planned_tree b0(std::uint64_t n, bool inverse, bool in_place);

} // namespace fcp::planner
