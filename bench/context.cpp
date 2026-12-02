// Stubs: every function returns a wrong but harmless value, so that the tests fail on their
// assertions (docs/context-test.md's tool, implemented in the next commits).
#include "context.hpp"

namespace fcp::bench::context {

const char *name(refusal)
{
    return "";
}

refusal refuse_parent(const length_table &, std::uint64_t)
{
    return refusal::none;
}

refusal refuse_node(const length_table &, const format::plan &, node_ref)
{
    return refusal::none;
}

std::uint32_t block_of(std::uint32_t, std::uint32_t)
{
    return 1;
}

format::plan in_parent_plan(const format::plan &parent, std::size_t)
{
    return parent;
}

format::plan unit_plan(const format::plan &ctx)
{
    return ctx;
}

bool vector_loop(const format::op &)
{
    return false;
}

blob_ptr make_blob(const length_table &, const format::plan &, std::uint64_t)
{
    return std::make_shared<const std::vector<std::uint8_t>>();
}

const char *name(pass_status)
{
    return "";
}

std::vector<std::uint64_t> default_parents(const length_table &)
{
    return {};
}

std::vector<pass_spec> passes_of(const length_table &, const format::plan &, bool, bool)
{
    return {};
}

int twin_pass(const std::vector<pass_spec> &, std::size_t)
{
    return 0;
}

void pass_counts::add(const std::vector<pass_spec> &) {}

std::string pass_row::static_header()
{
    return "";
}

std::string pass_row::header()
{
    return "";
}

std::string pass_row::static_format() const
{
    return "";
}

std::string pass_row::format() const
{
    return "";
}

std::string id_of(int, const char *)
{
    return "";
}

per_butterfly butterfly_costs(const std::vector<ledger_row> &, const std::string &, double)
{
    return {};
}

pass_row measured_row(const pass_spec &, const length_result &, const std::vector<ledger_row> &)
{
    return {};
}

std::string null_stat::line() const
{
    return "";
}

null_stat summarise_null(const std::vector<pass_row> &)
{
    return {};
}

std::string group_row::header()
{
    return "";
}

std::string group_row::format() const
{
    return "";
}

std::vector<group_row> summarise(const std::vector<pass_row> &)
{
    return {};
}

bool incomplete(const std::vector<pass_row> &)
{
    return false;
}

std::vector<std::string> summary_lines(const std::vector<pass_row> &, int, int)
{
    return {};
}

command parse_args(const std::vector<std::string> &, options &)
{
    return command::usage;
}

session_config session_of(const options &)
{
    return {};
}

std::vector<std::uint64_t> parents_of(const length_table &, const options &)
{
    return {};
}

aa::key_values config_head(const options &, const pass_counts &, const std::vector<check> &,
                           const host_facts &, const std::string &)
{
    return {};
}

aa::key_values config_tail(const run_data &, const std::string &, double, int)
{
    return {};
}

int run_context(const length_table &, const options &, const std::string &, std::uint64_t,
                const hooks &, run_data &)
{
    return 0;
}

std::vector<std::string> list_lines(const length_table &, bool,
                                    const std::function<format::plan(std::uint64_t)> &)
{
    return {};
}

} // namespace fcp::bench::context
