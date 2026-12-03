// A stub until M2 PR P14 writes B0: every entry point throws not_implemented.
#include "fcp/planner/b0.hpp"
#include "fcp/planner/errors.hpp"

#include <cstdint>

namespace fcp::planner {

tree b0_tree(std::uint64_t)
{
    throw not_implemented("fcp::planner::b0_tree: not implemented yet (M2 PR P14)");
}

planned_tree b0(std::uint64_t, bool, bool)
{
    throw not_implemented("fcp::planner::b0: not implemented yet (M2 PR P14)");
}

} // namespace fcp::planner
