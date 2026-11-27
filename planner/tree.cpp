// A stub until M2 PR P3 writes the plan-tree IR: every entry point throws not_implemented.
#include "fcp/planner/tree.hpp"
#include "fcp/planner/errors.hpp"

#include <string>
#include <string_view>

namespace fcp::planner {

std::string to_text(const tree &)
{
    throw not_implemented("fcp::planner::to_text: not implemented yet (M2 PR P3)");
}

tree from_text(std::string_view)
{
    throw not_implemented("fcp::planner::from_text: not implemented yet (M2 PR P3)");
}

unsigned accuracy_depth(const tree &)
{
    throw not_implemented("fcp::planner::accuracy_depth: not implemented yet (M2 PR P3)");
}

} // namespace fcp::planner
