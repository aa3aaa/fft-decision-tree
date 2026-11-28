// A stub until M2 PR P8 writes the exact op counts: every entry point throws not_implemented.
#include "fcp/planner/counts.hpp"
#include "fcp/planner/errors.hpp"

namespace fcp::planner {

namespace {

[[noreturn]] void stub(const char *what)
{
    throw not_implemented(std::string("fcp::planner::") + what +
                          ": not implemented yet (M2 PR P8)");
}

} // namespace

op_count operator+(const op_count &, const op_count &)
{
    stub("operator+(op_count, op_count)");
}

op_count operator*(std::uint64_t, const op_count &)
{
    stub("operator*(uint64_t, op_count)");
}

std::uint64_t objective(const op_count &)
{
    stub("objective");
}

std::span<const codelet_count> codelet_table()
{
    stub("codelet_table");
}

op_count codelet_counts(unsigned, std::uint8_t, bool)
{
    stub("codelet_counts");
}

op_count per_invocation(const format::op &, bool)
{
    stub("per_invocation");
}

op_count op_counts(const format::op &, bool)
{
    stub("op_counts");
}

op_count op_counts(const format::plan &)
{
    stub("op_counts");
}

} // namespace fcp::planner
