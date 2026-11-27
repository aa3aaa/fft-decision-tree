// A skeleton until M2 PR P3 writes the plan-tree IR.
#include "fcp/planner/tree.hpp"

#include <string>
#include <string_view>

namespace fcp::planner {

std::string to_text(const tree &)
{
    return {};
}

tree from_text(std::string_view)
{
    return {};
}

unsigned accuracy_depth(const tree &)
{
    return 0;
}

} // namespace fcp::planner
