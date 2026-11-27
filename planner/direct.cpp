// A stub until M2 PR P1 writes the direct DFT plan: every entry point throws not_implemented.
#include "fcp/planner/direct.hpp"
#include "fcp/planner/errors.hpp"

#include <cstdint>

namespace fcp::planner {

format::plan direct(std::uint64_t, bool, bool)
{
    throw not_implemented("fcp::planner::direct: not implemented yet (M2 PR P1)");
}

} // namespace fcp::planner
