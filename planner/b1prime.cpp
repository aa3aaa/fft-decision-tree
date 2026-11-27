// A stub until M2 PR P10 writes B1': every entry point throws not_implemented.
#include "fcp/planner/b1prime.hpp"
#include "fcp/planner/errors.hpp"

#include <cstdint>

namespace fcp::planner {

planned_tree b1prime(std::uint64_t, bool, bool)
{
    throw not_implemented("fcp::planner::b1prime: not implemented yet (M2 PR P10)");
}

} // namespace fcp::planner
