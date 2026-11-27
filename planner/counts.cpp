// A stub until M2 PR P8 writes the exact op counts: every entry point throws not_implemented.
#include "fcp/planner/counts.hpp"
#include "fcp/planner/errors.hpp"

namespace fcp::planner {

op_count op_counts(const format::plan &)
{
    throw not_implemented("fcp::planner::op_counts: not implemented yet (M2 PR P8)");
}

} // namespace fcp::planner
