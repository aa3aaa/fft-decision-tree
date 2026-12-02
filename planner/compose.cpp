// A stub until the next commits of M2 PR P7 write the lowering of whole trees: every entry point
// throws not_implemented.
#include "fcp/planner/compose.hpp"
#include "compose_size.hpp"
#include "fcp/planner/errors.hpp"

namespace fcp::planner {

format::plan emit_general(const tree &, bool, bool, const builder_limits &)
{
    throw not_implemented("fcp::planner::emit_general: not implemented yet (M2 PR P7)");
}

format::plan lower(const tree &, bool, bool)
{
    throw not_implemented("fcp::planner::lower: not implemented yet (M2 PR P7)");
}

} // namespace fcp::planner
