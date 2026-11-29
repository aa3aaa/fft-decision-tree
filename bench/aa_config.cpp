#include "aa_config.hpp"

namespace fcp::bench::aa {

key_values values_in_force(const session_config &, const run_settings &)
{
    return {};
}

std::string values_line(const key_values &)
{
    return {};
}

bool ref_frequency_ok(double, double, double)
{
    return true;
}

} // namespace fcp::bench::aa
