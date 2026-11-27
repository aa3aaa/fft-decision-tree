// A stub until M2 PR P3 writes the IR validator: every entry point throws not_implemented.
#include "fcp/planner/validate.hpp"
#include "fcp/planner/errors.hpp"

namespace fcp::planner {

void validate_tree(const tree &)
{
    throw not_implemented("fcp::planner::validate_tree: not implemented yet (M2 PR P3)");
}

void validate(const tree &, const format::plan &, bool, bool)
{
    throw not_implemented("fcp::planner::validate: not implemented yet (M2 PR P3)");
}

} // namespace fcp::planner
