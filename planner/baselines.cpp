// A skeleton until the registry below is written (this PR's next commit).
#include "fcp/planner/baselines.hpp"

#include <stdexcept>
#include <string>

namespace fcp::planner {

std::span<const baseline> baselines()
{
    return {};
}

const baseline &find_baseline(std::string_view name)
{
    throw std::out_of_range("fcp::planner: no baseline named " + std::string(name));
}

std::string baseline_tally::report() const
{
    return {};
}

baseline_tally plan_each(const baseline &, std::span<const std::uint64_t>, bool, bool,
                         const std::function<void(std::uint64_t, const planned_tree &)> &)
{
    return {};
}

} // namespace fcp::planner
