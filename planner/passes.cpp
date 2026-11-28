// A stub until the pass emitter lands (M2 PR P1): every entry point throws not_implemented.
#include "passes.hpp"

#include "fcp/planner/errors.hpp"

namespace fcp::planner {

std::vector<pass_step> dit_passes(std::uint64_t)
{
    throw not_implemented("fcp::planner::dit_passes: not implemented yet (M2 PR P1)");
}

std::vector<std::complex<double>> pass_twiddles(std::uint32_t, unsigned, bool)
{
    throw not_implemented("fcp::planner::pass_twiddles: not implemented yet (M2 PR P1)");
}

slot_spec twiddle_aux(std::uint8_t, unsigned)
{
    throw not_implemented("fcp::planner::twiddle_aux: not implemented yet (M2 PR P1)");
}

slot_spec kernel_aux(std::uint8_t, std::uint32_t)
{
    throw not_implemented("fcp::planner::kernel_aux: not implemented yet (M2 PR P1)");
}

void codelet_pass(builder &, const pass_shape &, const region &, const region &,
                  const std::optional<slot_spec> &)
{
    throw not_implemented("fcp::planner::codelet_pass: not implemented yet (M2 PR P1)");
}

void generic_dft_pass(builder &, const pass_shape &, const region &, const region &, std::uint8_t)
{
    throw not_implemented("fcp::planner::generic_dft_pass: not implemented yet (M2 PR P1)");
}

void pass_twiddle_cmul(builder &, const pass_shape &, const region &, std::uint8_t)
{
    throw not_implemented("fcp::planner::pass_twiddle_cmul: not implemented yet (M2 PR P1)");
}

void batched_dft(builder &, std::uint64_t, std::uint32_t, const region &, const region &,
                 const pass_hooks &, std::optional<std::uint8_t>)
{
    throw not_implemented("fcp::planner::batched_dft: not implemented yet (M2 PR P1)");
}

} // namespace fcp::planner
