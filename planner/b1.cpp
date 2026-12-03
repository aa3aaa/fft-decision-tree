// A stub until M2 PR P13 writes B1: every entry point throws not_implemented.
#include "fcp/planner/b1.hpp"
#include "fcp/planner/errors.hpp"

#include <cstdint>

namespace fcp::planner {

costed_tree b1_tree(std::uint64_t)
{
    throw not_implemented("fcp::planner::b1_tree: not implemented yet (M2 PR P13)");
}

planned_tree b1(std::uint64_t, bool, bool)
{
    throw not_implemented("fcp::planner::b1: not implemented yet (M2 PR P13)");
}

} // namespace fcp::planner
