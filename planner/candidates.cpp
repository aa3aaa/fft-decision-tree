// A stub until M2 PR P10 writes the candidates: every function throws not_implemented.
#include "candidates.hpp"

#include "fcp/planner/errors.hpp"

namespace fcp::planner {

namespace {

[[noreturn]] void pending()
{
    throw not_implemented("fcp::planner candidates: not implemented yet (M2 PR P10)");
}

} // namespace

std::vector<std::uint64_t> proper_divisors(std::uint64_t)
{
    pending();
}

bool offers_padded(std::uint64_t)
{
    pending();
}

std::vector<std::uint64_t> convolution_lengths(candidate, std::uint64_t)
{
    pending();
}

tree join_split(std::vector<tree>)
{
    pending();
}

tree join_gt(std::vector<tree>)
{
    pending();
}

bool can_fuse(const tree &)
{
    pending();
}

tree join_rader(candidate, std::uint64_t, std::uint64_t, const tree &)
{
    pending();
}

tree join_bluestein(std::uint64_t, std::uint64_t, const tree &)
{
    pending();
}

} // namespace fcp::planner
