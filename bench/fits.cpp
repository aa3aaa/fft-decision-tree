// The fits of B2 and B1′-fit from Stage B's timings (bench/fits.hpp, docs/stage-b.md section 5).
#include "fits.hpp"

#include "b2.hpp"

#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace fcp::bench::fits {

namespace {

namespace pm = planner::model;

std::vector<std::string> split_tabs(const std::string &line)
{
    std::vector<std::string> out;
    std::string f;
    std::istringstream ss(line);
    while (std::getline(ss, f, '\t')) {
        out.push_back(f);
    }
    if (!line.empty() && line.back() == '\t') {
        out.emplace_back();
    }
    return out;
}

std::string fmt(const char *format, double v)
{
    char buf[64];
    std::snprintf(buf, sizeof buf, format, v);
    return buf;
}

std::string key_of(std::uint64_t n, const std::string &id)
{
    return std::to_string(n) + " " + id;
}

double time_of(const cell_line &c)
{
    double T = 0;
    std::size_t end = 0;
    try {
        T = std::stod(c.t_ns, &end);
    } catch (const std::exception &) {
        end = 0;
    }
    if (end != c.t_ns.size() || !std::isfinite(T) || T <= 0) {
        throw std::invalid_argument("cells.tsv: " + key_of(c.n, c.id) + " is timed with T " +
                                    c.t_ns);
    }
    return T;
}

} // namespace

std::vector<cell_line> parse_cells(std::istream &in)
{
    const std::string header = stageb::cell_row::header();
    const std::size_t columns = split_tabs(header).size();
    std::string line;
    if (!std::getline(in, line) || line != header) {
        throw std::invalid_argument(
            "cells.tsv: the first line is not the header fcp_stageb writes");
    }
    std::vector<cell_line> out;
    while (std::getline(in, line)) {
        const std::vector<std::string> f = split_tabs(line);
        if (f.size() != columns) {
            throw std::invalid_argument("cells.tsv: a row has " + std::to_string(f.size()) +
                                        " columns, not " + std::to_string(columns));
        }
        if (f[0].empty() || f[0].size() > 9 ||
            f[0].find_first_not_of("0123456789") != std::string::npos) {
            throw std::invalid_argument("cells.tsv: a row's n is " + f[0]);
        }
        // n, id, group, m, T_ns, cycles, instructions, status, tree.
        out.push_back({std::stoull(f[0]), f[1], f[4], f[7], f[8]});
    }
    return out;
}

fit_pair fit_seed(const length_table &t, int f, const std::vector<stageb::plan_spec> &plans,
                  const std::vector<cell_line> &cells, const pm::theta &prior,
                  const pm::feature_params &params)
{
    if (f < 1 || f > 3) {
        throw std::invalid_argument("fits: the seed is " + std::to_string(f) + ", not 1 to 3");
    }
    pm::check_theta(prior);
    if (const std::string why = stageb::check_plans(t, plans); !why.empty()) {
        throw std::invalid_argument("fits: the plan list: " + why);
    }
    for (const stageb::plan_spec &p : plans) {
        if (stageb::is_vdsp(p)) {
            throw std::invalid_argument("fits: " + key_of(p.n, p.id) +
                                        " is a vDSP entry point, not a training plan");
        }
    }
    std::map<std::string, const cell_line *> by_key;
    for (const cell_line &c : cells) {
        if (!by_key.emplace(key_of(c.n, c.id), &c).second) {
            throw std::invalid_argument("cells.tsv: " + key_of(c.n, c.id) + " twice");
        }
    }

    fit_pair out;
    out.seed = f;
    out.listed = plans.size();
    model::fit_input b2;
    for (const pm::feature_info &info : pm::features()) {
        b2.names.emplace_back(info.name);
    }
    b2.prior.assign(prior.begin(), prior.end());
    b2.free.assign(pm::kFeatures, true);
    std::vector<std::size_t> used;
    std::vector<double> times;
    for (std::size_t i = 0; i < plans.size(); ++i) {
        const stageb::plan_spec &p = plans[i];
        const auto it = by_key.find(key_of(p.n, p.id));
        if (it == by_key.end()) {
            throw std::invalid_argument("cells.tsv has no row for " + key_of(p.n, p.id) +
                                        ": a list of another run?");
        }
        if (it->second->tree != p.tree) {
            throw std::invalid_argument("cells.tsv's tree for " + key_of(p.n, p.id) +
                                        " is not the list's");
        }
        if (it->second->status != "timed") {
            out.left_out.push_back(key_of(p.n, p.id));
            continue;
        }
        used.push_back(i);
        times.push_back(time_of(*it->second));
    }
    out.used = used.size();
    out.incomplete = static_cast<double>(out.listed - out.used) >
                     stageb::kIncompleteShare * static_cast<double>(out.listed);

    b2.phi = model::matrix(used.size(), pm::kFeatures);
    std::map<std::uint64_t, bool> lengths;
    for (std::size_t r = 0; r < used.size(); ++r) {
        const stageb::plan_spec &p = plans[used[r]];
        const pm::fvec phi = pm::features_of(pm::shapes_of(stageb::plan_of(p)), params);
        for (std::size_t k = 0; k < pm::kFeatures; ++k) {
            b2.phi(r, k) = static_cast<double>(phi[k]);
        }
        b2.length.push_back(p.n);
        b2.time.push_back(times[r]);
        lengths[p.n] = true;
    }
    out.lengths = lengths.size();

    model::fit_input b1fit = b2;
    const pm::theta kept = pm::b1prime_fit_theta(prior);
    b1fit.prior.assign(kept.begin(), kept.end());
    for (std::size_t k = 0; k < pm::kFeatures; ++k) {
        b1fit.free[k] = pm::features()[k].b1prime_fit;
    }

    const std::string text(builtin_lengths_text());
    std::istringstream tsv(text);
    const std::map<std::uint64_t, unsigned> folds =
        model::folds_of(model::train_lengths(tsv), kFitSeeds[static_cast<std::size_t>(f - 1)]);
    const std::vector<double> lambdas = model::lambda_grid();
    out.b2_fit = model::fit(b2, folds, lambdas);
    out.b1fit_fit = model::fit(b1fit, folds, lambdas);
    for (std::size_t k = 0; k < pm::kFeatures; ++k) {
        out.b2[k] = out.b2_fit.theta[k];
        out.b1fit[k] = b1fit.free[k] ? out.b1fit_fit.theta[k] : 0.0;
    }
    pm::check_theta(out.b2);
    pm::check_theta(out.b1fit);
    return out;
}

std::string report(const fit_pair &r, const pm::theta &prior)
{
    std::string s;
    s += "seed\t" + std::to_string(r.seed) + "\n";
    s += "plans\t" + std::to_string(r.listed) + "\n";
    s += "used\t" + std::to_string(r.used) + "\n";
    s += "lengths\t" + std::to_string(r.lengths) + "\n";
    s += "incomplete\t" + std::string(r.incomplete ? "yes" : "no") + "\n";
    const std::pair<const char *, const model::fit_result *> fits[] = {{"b2", &r.b2_fit},
                                                                       {"b1fit", &r.b1fit_fit}};
    for (const auto &[name, fr] : fits) {
        const std::string p = std::string(name) + ".";
        s += p + "lambda\t" + fmt("%.6g", fr->lambda) + "\n";
        s += p + "condition_before\t" + fmt("%.4g", fr->condition_before) + "\n";
        s += p + "condition_after\t" + fmt("%.4g", fr->condition_after) + "\n";
        s += p + "rms_relative\t" + fmt("%.4g", fr->rms_relative) + "\n";
        s += p + "merges\t" + std::to_string(fr->merges.size()) + "\n";
        for (const model::merge_step &m : fr->merges) {
            s += p + "merge\t" + std::string(pm::features()[m.worst].name) + "\t" +
                 std::string(pm::features()[m.partner].name) + "\tvif " + fmt("%.4g", m.vif) +
                 "\tcosine " + fmt("%.4g", m.cosine) + "\n";
        }
        for (std::size_t k = 0; k < fr->lambdas.size() && k < fr->cv_error.size(); ++k) {
            s += p + "cv\t" + fmt("%.6g", fr->lambdas[k]) + "\t" + fmt("%.6g", fr->cv_error[k]) +
                 "\n";
        }
    }
    s += "coefficient\tgroup\ttheta0_ns\tb2_ns\tb2_vif\tb1fit_ns\n";
    for (std::size_t k = 0; k < pm::kFeatures; ++k) {
        const pm::feature_info &info = pm::features()[k];
        s += std::string(info.name) + "\t" + std::string(info.group) + "\t" +
             fmt("%.6g", prior[k]) + "\t" + fmt("%.6g", r.b2[k]) + "\t" +
             fmt("%.4g", r.b2_fit.vif_before[k]) + "\t" +
             (info.b1prime_fit ? fmt("%.6g", r.b1fit[k]) : std::string("-")) + "\n";
    }
    for (const std::string &k : r.left_out) {
        s += "left_out\t" + k + "\n";
    }
    return s;
}

} // namespace fcp::bench::fits
