// A skeleton until M2 PR P7 writes the lowering of whole trees.
#include "fcp/planner/compose.hpp"

namespace fcp::planner {

format::plan lower(const tree &, bool, bool)
{
    return {};
}

bool lowerable(const tree &)
{
    return false;
}

} // namespace fcp::planner
