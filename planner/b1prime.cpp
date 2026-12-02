// A stub until M2 PR P10 writes B1': every entry point throws not_implemented.
#include "fcp/planner/b1prime.hpp"

#include "b1prime_dp.hpp"
#include "fcp/planner/errors.hpp"

namespace fcp::planner {

namespace {

[[noreturn]] void pending()
{
    throw not_implemented("fcp::planner::b1prime: not implemented yet (M2 PR P10)");
}

} // namespace

count_rules executed_rules()
{
    pending();
}

op_count tree_count(const tree &, const count_rules &)
{
    pending();
}

op_count tree_count(const tree &)
{
    pending();
}

count_dp::count_dp(const count_rules &)
{
    pending();
}

std::uint64_t count_dp::cost(std::uint64_t)
{
    pending();
}

tree count_dp::best(std::uint64_t)
{
    pending();
}

counted_tree b1prime_tree(std::uint64_t)
{
    pending();
}

planned_tree b1prime(std::uint64_t, bool, bool)
{
    pending();
}

} // namespace fcp::planner
