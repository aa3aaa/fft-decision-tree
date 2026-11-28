// A stub until M2 PR P5 writes the Rader lowering: every entry point throws not_implemented.
#include "fcp/planner/rader.hpp"
#include "fcp/planner/errors.hpp"

#include <cstdint>

namespace fcp::planner {

format::plan rader(std::uint64_t, const rader_options &)
{
    throw not_implemented("fcp::planner::rader: not implemented yet (M2 PR P5)");
}

} // namespace fcp::planner
