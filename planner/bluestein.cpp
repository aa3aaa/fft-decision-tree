// A stub until M2 PR P6 writes the Bluestein lowering: every entry point throws not_implemented.
#include "fcp/planner/bluestein.hpp"
#include "fcp/planner/errors.hpp"

#include <cstdint>

namespace fcp::planner {

format::plan bluestein(std::uint64_t, const bluestein_options &)
{
    throw not_implemented("fcp::planner::bluestein: not implemented yet (M2 PR P6)");
}

tree bluestein_tree(std::uint64_t, const bluestein_options &)
{
    throw not_implemented("fcp::planner::bluestein_tree: not implemented yet (M2 PR P6)");
}

} // namespace fcp::planner
