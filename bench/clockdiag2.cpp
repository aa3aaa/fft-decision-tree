// fcp_clockdiag2's interface only: every function returns a default. The implementation follows
// its tests (docs/clock-diag-2.md).
#include "clockdiag2.hpp"

namespace fcp::bench::clockdiag2 {

const top_ref *find_top(std::uint64_t)
{
    return nullptr;
}

std::vector<std::uint64_t> high_power_lengths()
{
    return {};
}

const char *name(battery_mode)
{
    return "";
}

bool parse_mode(const std::string &, bool, battery_mode &)
{
    return false;
}

std::string battery_state(const power_sample &, const gate_values &)
{
    return "";
}

bool gate_ok(battery_mode, const power_sample &, const gate_values &)
{
    return false;
}

bool in_condition(battery_mode, const power_sample &, const gate_values &)
{
    return false;
}

cpu_ticks recorder::sample()
{
    return {};
}

std::vector<rec_sample> recorder::take()
{
    return {};
}

std::string ledger_header()
{
    return "";
}

std::string ledger_line(const ledger_row &, double)
{
    return "";
}

std::string round_row::header()
{
    return "";
}

std::string round_row::format() const
{
    return "";
}

rounds_result build_rounds(int, std::uint64_t, const std::vector<rec_sample> &,
                           const std::vector<ledger_row> &, const session_config &,
                           const std::string &, std::uint64_t,
                           const std::function<double(std::uint64_t)> &)
{
    return {};
}

std::string length_row::header()
{
    return "";
}

std::string length_row::format() const
{
    return "";
}

length_row attribute(int, std::uint64_t, std::uint64_t, const length_result &,
                     const std::vector<ledger_row> &, const reference &)
{
    return {};
}

bool lost_to_flag2(const length_row &)
{
    return false;
}

std::string power_row::header()
{
    return "";
}

std::string power_row::format() const
{
    return "";
}

std::string pass_summary::header()
{
    return "";
}

std::string pass_summary::format() const
{
    return "";
}

bool pass_summary::parse(const std::string &, const std::string &, pass_summary &)
{
    return false;
}

pass_summary summarise_pass(battery_mode, bool, int, int, const std::vector<length_row> &,
                            const std::vector<power_row> &, bool, double, const gate_values &)
{
    return {};
}

reading read_passes(const pass_summary *, const pass_summary *, const pass_summary *)
{
    return {};
}

std::string describe_pass(const std::string &, const pass_summary *)
{
    return "";
}

pass_config make_config(bool, battery_mode, bool, std::uint64_t)
{
    return {};
}

pass_result run_pass(const length_table &, const pass_config &, const std::string &,
                     const std::string &, double, std::uint64_t, const pass_hooks &, pass_data &)
{
    return {};
}

} // namespace fcp::bench::clockdiag2
