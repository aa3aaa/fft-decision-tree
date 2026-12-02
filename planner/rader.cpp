// A stub until M2 PR P5 writes the Rader lowering: every entry point throws not_implemented.
#include "fcp/planner/rader.hpp"
#include "fcp/planner/errors.hpp"

#include <cstdint>
#include <vector>

namespace fcp::planner {

std::vector<std::uint32_t> rader_input_map(std::uint64_t)
{
    throw not_implemented("fcp::planner::rader_input_map: not implemented yet (M2 PR P5)");
}

std::vector<std::uint32_t> rader_output_map(std::uint64_t)
{
    throw not_implemented("fcp::planner::rader_output_map: not implemented yet (M2 PR P5)");
}

format::plan rader(std::uint64_t, const rader_options &)
{
    throw not_implemented("fcp::planner::rader: not implemented yet (M2 PR P5)");
}

tree rader_tree(std::uint64_t, const rader_options &)
{
    throw not_implemented("fcp::planner::rader_tree: not implemented yet (M2 PR P5)");
}

} // namespace fcp::planner
