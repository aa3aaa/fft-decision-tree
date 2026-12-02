// A stub until M2 PR P4 writes the Good-Thomas lowerings: every entry point throws not_implemented.
#include "fcp/planner/goodthomas.hpp"
#include "fcp/planner/errors.hpp"

#include <cstdint>
#include <vector>

namespace fcp::planner {

std::vector<std::uint32_t> ruritanian_map(std::uint64_t, std::uint64_t)
{
    throw not_implemented("fcp::planner::ruritanian_map: not implemented yet (M2 PR P4)");
}

std::vector<std::uint32_t> crt_map(std::uint64_t, std::uint64_t)
{
    throw not_implemented("fcp::planner::crt_map: not implemented yet (M2 PR P4)");
}

format::plan good_thomas(std::uint64_t, std::uint64_t, gt_variant, bool, bool)
{
    throw not_implemented("fcp::planner::good_thomas: not implemented yet (M2 PR P4)");
}

format::plan good_thomas_ct(std::uint64_t, std::uint64_t, std::uint64_t, bool, bool)
{
    throw not_implemented("fcp::planner::good_thomas_ct: not implemented yet (M2 PR P4)");
}

tree good_thomas_tree(std::uint64_t, std::uint64_t, gt_variant)
{
    throw not_implemented("fcp::planner::good_thomas_tree: not implemented yet (M2 PR P4)");
}

tree good_thomas_ct_tree(std::uint64_t, std::uint64_t, std::uint64_t)
{
    throw not_implemented("fcp::planner::good_thomas_ct_tree: not implemented yet (M2 PR P4)");
}

} // namespace fcp::planner
