// A stub until M2 PR P3 writes the plan-tree IR: every entry point throws not_implemented.
#include "fcp/planner/tree.hpp"
#include "fcp/planner/errors.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace fcp::planner {

namespace {

[[noreturn]] void stub(const char *what)
{
    throw not_implemented(std::string("fcp::planner::") + what +
                          ": not implemented yet (M2 PR P3)");
}

} // namespace

tree codelet_node(std::uint64_t)
{
    stub("codelet_node");
}
tree direct_node(std::uint64_t)
{
    stub("direct_node");
}
tree stockham_node(std::vector<unsigned>, split_order, std::optional<tree>)
{
    stub("stockham_node");
}
tree gt_node(gt_variant, std::vector<tree>)
{
    stub("gt_node");
}
tree rader_a_node(std::uint64_t, tree, tree, std::optional<unsigned>, bool)
{
    stub("rader_a_node");
}
tree rader_b_node(std::uint64_t, std::uint64_t, tree, tree, std::optional<unsigned>, bool)
{
    stub("rader_b_node");
}
tree bluestein_node(std::uint64_t, std::uint64_t, tree, tree, std::optional<unsigned>)
{
    stub("bluestein_node");
}
tree adapter_node(adapter_kind, tree)
{
    stub("adapter_node");
}
tree stockham_tree(std::uint64_t, std::span<const unsigned>, split_order, bool)
{
    stub("stockham_tree");
}

std::string to_text(const tree &)
{
    stub("to_text");
}

tree from_text(std::string_view)
{
    stub("from_text");
}

unsigned accuracy_depth(const tree &)
{
    stub("accuracy_depth");
}

} // namespace fcp::planner
