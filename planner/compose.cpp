// A stub until M2 PR P7 writes the lowering of whole trees: every entry point throws
// not_implemented.
#include "fcp/planner/compose.hpp"
#include "fcp/planner/errors.hpp"

namespace fcp::planner {

format::plan lower(const tree &, bool, bool)
{
    throw not_implemented("fcp::planner::lower: not implemented yet (M2 PR P7)");
}

bool lowerable(const tree &)
{
    throw not_implemented("fcp::planner::lowerable: not implemented yet (M2 PR P7)");
}

} // namespace fcp::planner
