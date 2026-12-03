#include "report_costs.hpp"

#include "fcp/planner/errors.hpp"

namespace fcp::planner::report {

std::uint64_t butterfly(std::uint64_t)
{
    throw not_implemented("report");
}
std::uint64_t twiddles(std::uint64_t)
{
    throw not_implemented("report");
}
std::uint64_t stage(std::uint64_t, std::uint64_t)
{
    throw not_implemented("report");
}
std::uint64_t direct_dft(std::uint64_t)
{
    throw not_implemented("report");
}
std::uint64_t good_thomas(std::span<const std::uint64_t>)
{
    throw not_implemented("report");
}
std::uint64_t rader_length(std::uint64_t)
{
    throw not_implemented("report");
}
std::uint64_t bluestein_length(std::uint64_t)
{
    throw not_implemented("report");
}
std::uint64_t rader_padded(std::uint64_t)
{
    throw not_implemented("report");
}
std::uint64_t bluestein(std::uint64_t)
{
    throw not_implemented("report");
}

} // namespace fcp::planner::report
