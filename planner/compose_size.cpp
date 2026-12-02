// A stub until the next commits of M2 PR P7 write the sizes of a tree's plan and the choice of its
// lowering: every function throws not_implemented.
#include "compose_size.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/errors.hpp"

namespace fcp::planner {

std::optional<v1_limit> first_over(const plan_size &, const plan_caps &)
{
    throw not_implemented("fcp::planner::first_over: not implemented yet (M2 PR P7)");
}

plan_size size_of(const format::plan &)
{
    throw not_implemented("fcp::planner::size_of: not implemented yet (M2 PR P7)");
}

plan_size general_size(const tree &, bool)
{
    throw not_implemented("fcp::planner::general_size: not implemented yet (M2 PR P7)");
}

std::optional<entry_point> named(const tree &)
{
    throw not_implemented("fcp::planner::named: not implemented yet (M2 PR P7)");
}

std::optional<plan_size> entry_size(const entry_point &, const tree &, bool)
{
    throw not_implemented("fcp::planner::entry_size: not implemented yet (M2 PR P7)");
}

lowering_choice choose_lowering(const char *, const tree &, bool)
{
    throw not_implemented("fcp::planner::choose_lowering: not implemented yet (M2 PR P7)");
}

bool lowerable(const tree &, bool)
{
    throw not_implemented("fcp::planner::lowerable: not implemented yet (M2 PR P7)");
}

tree with_kernel_depths(tree)
{
    throw not_implemented("fcp::planner::with_kernel_depths: not implemented yet (M2 PR P7)");
}

} // namespace fcp::planner
