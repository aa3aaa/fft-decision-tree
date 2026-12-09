#include "prior.hpp"

#include "micro.hpp"

#include <cmath>
#include <cstdio>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>

namespace fcp::bench::prior {

namespace {

std::vector<std::string> split_tabs(const std::string &line)
{
    std::vector<std::string> out;
    std::size_t at = 0;
    for (;;) {
        const std::size_t tab = line.find('\t', at);
        out.push_back(line.substr(at, tab == std::string::npos ? std::string::npos : tab - at));
        if (tab == std::string::npos) {
            return out;
        }
        at = tab + 1;
    }
}

std::string join(const std::vector<std::string> &fields, std::size_t from, std::size_t to)
{
    std::string s;
    for (std::size_t k = from; k < to; ++k) {
        s += (k > from ? "\t" : "") + fields[k];
    }
    return s;
}

std::string fmt(const char *f, double v)
{
    char buf[64];
    std::snprintf(buf, sizeof buf, f, v);
    return buf;
}

} // namespace

std::vector<case_line> parse_cases(std::istream &in)
{
    const std::string header = micro::case_row::header();
    const std::size_t columns = split_tabs(header).size();
    const std::size_t spec_columns = split_tabs(micro::case_spec::header()).size();
    std::string line;
    if (!std::getline(in, line) || line != header) {
        throw std::invalid_argument("cases.tsv: the first line is not the header fcp_micro writes");
    }
    std::vector<case_line> out;
    while (std::getline(in, line)) {
        const std::vector<std::string> f = split_tabs(line);
        if (f.size() != columns) {
            throw std::invalid_argument("cases.tsv: a row has " + std::to_string(f.size()) +
                                        " columns, not " + std::to_string(columns));
        }
        // id, the spec's columns, m, T_ns, T_unit_ns, cycles_unit, instructions_unit, status.
        out.push_back({f[0], join(f, 0, spec_columns), f[spec_columns + 1], f.back()});
    }
    return out;
}

std::vector<double> case_times(const std::vector<micro::case_spec> &grid,
                               const std::vector<case_line> &rows)
{
    std::map<std::string, std::size_t> index;
    for (std::size_t k = 0; k < grid.size(); ++k) {
        index[grid[k].id] = k;
    }
    std::map<std::size_t, const case_line *> by_case;
    for (const case_line &r : rows) {
        const auto it = index.find(r.id);
        if (it == index.end()) {
            throw std::invalid_argument("cases.tsv: " + r.id + " is not a case of the grid");
        }
        if (!by_case.emplace(it->second, &r).second) {
            throw std::invalid_argument("cases.tsv: " + r.id + " twice");
        }
        if (r.spec != grid[it->second].format()) {
            throw std::invalid_argument("cases.tsv: " + r.id + "'s columns are not the grid's");
        }
    }
    std::vector<double> out(grid.size(), std::numeric_limits<double>::quiet_NaN());
    for (const auto &[k, r] : by_case) {
        if (r->status != "timed") {
            continue;
        }
        const std::string &s = r->t_ns;
        std::size_t end = 0;
        double T = 0;
        try {
            T = std::stod(s, &end);
        } catch (const std::exception &) {
            end = 0;
        }
        if (end != s.size() || !std::isfinite(T) || T <= 0) {
            throw std::invalid_argument("cases.tsv: " + grid[k].id + " is timed with T " + s);
        }
        out[k] = T;
    }
    return out;
}

prior_result stage_a_prior(const length_table &t, const std::vector<case_line> &rows,
                           const planner::model::feature_params &params)
{
    namespace pm = planner::model;
    const std::vector<micro::case_spec> grid = micro::grid(t);
    const std::vector<double> T = case_times(grid, rows);

    prior_result out;
    out.cases = grid.size();
    std::vector<std::size_t> used;
    std::vector<double> times;
    for (std::size_t k = 0; k < grid.size(); ++k) {
        const bool timed = !std::isnan(T[k]);
        out.present += timed ? 1 : 0;
        if (!grid[k].is_plan()) {
            continue;
        }
        ++out.plan_cases;
        if (timed) {
            used.push_back(k);
            times.push_back(T[k]);
        } else {
            out.left_out.push_back(grid[k].id);
        }
    }
    out.used = used.size();
    out.incomplete = static_cast<double>(out.cases - out.present) >
                     micro::kIncompleteShare * static_cast<double>(out.cases);

    model::fit_input in;
    for (const pm::feature_info &f : pm::features()) {
        in.names.emplace_back(f.name);
    }
    in.prior.assign(pm::kFeatures, 0.0);
    in.free.assign(pm::kFeatures, true);
    in.phi = model::matrix(used.size(), pm::kFeatures);
    for (std::size_t i = 0; i < used.size(); ++i) {
        const pm::fvec phi = pm::features_of(pm::shapes_of(micro::plan_of(grid[used[i]])), params);
        for (std::size_t f = 0; f < pm::kFeatures; ++f) {
            in.phi(i, f) = static_cast<double>(phi[f]);
            out.cases_with[f] += phi[f] > 0 ? 1 : 0;
        }
        in.length.push_back(i); // each case its own group: every case weighs the same
        in.time.push_back(times[i]);
    }
    const std::vector<double> zero{0.0};
    out.fit = model::fit(in, {}, zero, std::numeric_limits<double>::infinity());
    for (std::size_t f = 0; f < pm::kFeatures; ++f) {
        out.theta[f] = out.fit.theta[f];
    }
    return out;
}

std::string report(const prior_result &r)
{
    namespace pm = planner::model;
    std::string s;
    s += "cases\t" + std::to_string(r.cases) + "\n";
    s += "present\t" + std::to_string(r.present) + "\n";
    s += "incomplete\t" + std::string(r.incomplete ? "yes" : "no") + "\n";
    s += "plan_cases\t" + std::to_string(r.plan_cases) + "\n";
    s += "used\t" + std::to_string(r.used) + "\n";
    s += "condition\t" + fmt("%.4g", r.fit.condition_before) + "\n";
    s += "rms_relative\t" + fmt("%.4g", r.fit.rms_relative) + "\n";
    s += "coefficient\tgroup\ttheta0_ns\tvif\tcases\n";
    for (std::size_t f = 0; f < pm::kFeatures; ++f) {
        const pm::feature_info &info = pm::features()[f];
        s += std::string(info.name) + "\t" + std::string(info.group) + "\t" +
             fmt("%.6g", r.theta[f]) + "\t" + fmt("%.4g", r.fit.vif_before[f]) + "\t" +
             std::to_string(r.cases_with[f]) + "\n";
    }
    for (const std::string &id : r.left_out) {
        s += "left_out\t" + id + "\n";
    }
    return s;
}

} // namespace fcp::bench::prior
