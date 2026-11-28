// Stubs of fcp_clockdiag's logic (bench/clockdiag.hpp): every function returns a wrong value or
// throws, so the unit tests build and fail until the implementation lands.
#include "clockdiag.hpp"

#include <stdexcept>

namespace fcp::bench::clockdiag {

namespace {

[[noreturn]] void todo()
{
    throw std::runtime_error("clockdiag: not implemented");
}

} // namespace

const length_info *find_length(std::uint64_t)
{
    return nullptr;
}

const char *name(pause_kind)
{
    return "";
}
const char *name(placement)
{
    return "";
}
const char *name(pre_state)
{
    return "";
}
const char *name(trace_part)
{
    return "";
}

config default_config()
{
    return config{};
}
config smoke_config()
{
    return config{};
}
std::vector<std::uint64_t> timed_lengths(const config &)
{
    return {};
}

train_check check_train_only(const length_table &, const std::vector<std::uint64_t> &)
{
    train_check t;
    t.ok = true;
    return t;
}
train_check startup_check(const length_table &, const config &)
{
    train_check t;
    t.ok = true;
    return t;
}

registry::registry(const train_check &, const std::function<factory(std::uint64_t)> &) {}
const factory &registry::get(std::uint64_t) const
{
    todo();
}

std::vector<step> batch_steps(placement)
{
    return {};
}
batch_record run_steps(const env &, candidate &, ref::SplitMix64 &, const pause_spec &)
{
    todo();
}
probe_result probe_m_recorded(const env &, const instance &, double)
{
    return {};
}
ref_result run_proc_reference(const env &, candidate &, ref::SplitMix64 &, const pause_spec &,
                              const session_config &, int, double)
{
    todo();
}
std::ptrdiff_t window_start(const std::vector<load_sample> &, std::uint64_t, std::uint64_t, double,
                            const std::function<double(std::uint64_t)> &)
{
    return 0;
}
subunit_result run_proc_subunit(const env &, std::vector<candidate> &, candidate &,
                                const reference &, const reference &, const session_config &,
                                ref::SplitMix64 &, const subunit_spec &, std::uint64_t,
                                std::vector<proc_row> &, std::vector<round_row> &)
{
    todo();
}
trial_row run_trace_trial(const env &, const factory &, ref::SplitMix64 &, const trial_spec &,
                          double, const config &, std::uint64_t, std::vector<trace_row> &)
{
    todo();
}
reset_result adaptive_reset(const env &, const factory &, ref::SplitMix64 &, std::uint64_t, double,
                            const reset_params &)
{
    return {};
}

std::uint64_t unit_seed(std::uint64_t, std::uint64_t)
{
    return 0;
}
schedule build_schedule(const config &)
{
    return {};
}
double unit_estimate_s(const config &, const unit &)
{
    return 0;
}
estimate estimate_seconds(const config &, const schedule &)
{
    return {};
}

session_result run_session(const env &, const config &, const schedule &, const registry &,
                           const session_hooks &, std::uint64_t, session_data &)
{
    todo();
}
startup_result startup(const length_table &, const config &, const std::string &,
                       const std::string &, const startup_hooks &)
{
    return {};
}
bool gate_ok(run_mode, const std::vector<check> &)
{
    return true;
}
bool out_dir_ok(run_mode, const std::string &, std::string *)
{
    return true;
}
std::string redact_home(const std::string &text, const std::string &)
{
    return text;
}

std::uint64_t segment_m(std::uint64_t m, double, double, std::uint64_t)
{
    return m;
}
double slice_ms(double, double, double, double, double)
{
    return 0;
}
int band(std::uint64_t)
{
    return 0;
}
int time_bin(double)
{
    return 0;
}
bool within(double, double, double)
{
    return true;
}
bool sentinel_off(double, double, double)
{
    return false;
}
interval wilson(double, double)
{
    return {};
}
share_stat cluster_share(const std::vector<int> &, const std::vector<std::uint64_t> &, int,
                         std::uint64_t, double)
{
    return {};
}
pre_state classify_pre(const std::vector<double> &, const std::vector<bool> &, double, double)
{
    return pre_state::mid;
}
std::ptrdiff_t onset2(const std::vector<bool> &)
{
    return 0;
}
double high_ms_two_level(double, double, double, double)
{
    return 0;
}
double log_ratio_of_medians(const std::vector<double> &, const std::vector<double> &)
{
    return 0;
}
double quantile_nr(std::vector<double>, double)
{
    return 0;
}
double added_seconds(double, std::uint64_t)
{
    return 0;
}
lag1_result lag1_shares(const std::vector<bool> &)
{
    return {};
}
double shortest_reliable(std::vector<pick_cell>, double, double)
{
    return 0;
}
std::vector<pick_cell> pick_cells(const std::vector<trial_row> &, std::uint64_t, bool, double, int,
                                  std::uint64_t)
{
    return {};
}
double void_b(const std::vector<logical_batch> &)
{
    return 0;
}
int replay_after_reruns(const logical_batch &, double, double)
{
    return 0;
}

std::string proc_row::header()
{
    return "";
}
std::string proc_row::format() const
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
std::string trace_row::header()
{
    return "";
}
std::string trace_row::format() const
{
    return "";
}
std::string trial_row::header()
{
    return "";
}
std::string trial_row::format() const
{
    return "";
}
std::string ref_row::header()
{
    return "";
}
std::string ref_row::format() const
{
    return "";
}
std::string subunit_row::header()
{
    return "";
}
std::string subunit_row::format() const
{
    return "";
}
std::string context_row::header()
{
    return "";
}
std::string context_row::format() const
{
    return "";
}
std::string summary_row::header()
{
    return "";
}
std::string summary_row::format() const
{
    return "";
}

void summarise_traces(const config &, const session_data &, std::vector<summary_row> &) {}
void summarise_proc(const config &, const session_data &, std::vector<summary_row> &) {}
void summarise_refs(const config &, const session_data &, std::vector<summary_row> &) {}
void summarise_context(const config &, const session_data &, std::vector<summary_row> &) {}
void summarise_cost(const config &, const session_data &, std::vector<summary_row> &) {}
std::vector<summary_row> summarise(const config &, const session_data &)
{
    return {};
}
double f_hi_emp(const config &, const session_data &)
{
    return kNaN;
}
std::vector<std::string> digest(const config &, const session_data &,
                                const std::vector<summary_row> &)
{
    return {};
}
std::vector<std::pair<std::string, std::string>> config_lines(const config &, const schedule &,
                                                              const estimate &)
{
    return {};
}
std::string fmt(double, int)
{
    return "";
}

} // namespace fcp::bench::clockdiag
