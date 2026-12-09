#include "bends.hpp"

#include "fit.hpp"
#include "micro.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace fcp::bench::bends {

namespace {

namespace pm = planner::model;

std::size_t feature_index(std::string_view name)
{
    const auto &all = pm::features();
    for (std::size_t f = 0; f < all.size(); ++f) {
        if (all[f].name == name) {
            return f;
        }
    }
    throw std::logic_error("fcp::bench::bends: no feature " + std::string(name));
}

// ⌊√x⌋, exactly.
std::uint64_t isqrt(std::uint64_t x)
{
    auto r = static_cast<std::uint64_t>(std::sqrt(static_cast<long double>(x)));
    while (r > 0 && r * r > x) {
        --r;
    }
    while ((r + 1) * (r + 1) <= x) {
        ++r;
    }
    return r;
}

std::string fmt(const char *f, double v)
{
    char buf[64];
    std::snprintf(buf, sizeof buf, f, v);
    return buf;
}

// A bw.copy case the rule uses.
struct copy_case {
    std::uint64_t footprint = 0;
    std::vector<pm::op_shape> shapes;
    double time = 0;
};

} // namespace

bend_result bend_points(const length_table &t, const std::vector<prior::case_line> &rows)
{
    const std::vector<micro::case_spec> grid = micro::grid(t);
    const std::vector<double> T = prior::case_times(grid, rows);
    const std::size_t f_op = feature_index("op");
    const std::size_t f_move = feature_index("move");
    const std::size_t f_l2 = feature_index("bytes.l2");
    const std::size_t f_dram = feature_index("bytes.dram");
    const std::size_t columns[4] = {f_op, f_move, f_l2, f_dram};

    bend_result out;
    std::vector<copy_case> used;
    for (std::size_t k = 0; k < grid.size(); ++k) {
        if (grid[k].suite != "bw.copy") {
            continue;
        }
        ++out.cases;
        const std::vector<pm::op_shape> shapes = pm::shapes_of(micro::plan_of(grid[k]));
        if (shapes.size() != 1) {
            throw std::logic_error("fcp::bench::bends: " + grid[k].id + " is not one op");
        }
        // The rule's model is the case's own features: only these four may be present.
        const pm::fvec phi = pm::features_of(shapes, pm::feature_params{0, 0});
        for (std::size_t f = 0; f < pm::kFeatures; ++f) {
            const bool ours = f == f_op || f == f_move || f == f_l2 || f == f_dram;
            if (!ours && phi[f] != 0) {
                throw std::logic_error("fcp::bench::bends: " + grid[k].id + " has feature " +
                                       std::string(pm::features()[f].name));
            }
        }
        if (phi[f_move] == 0 || phi[f_l2] % phi[f_move] != 0 ||
            (out.bytes_per_element != 0 && phi[f_l2] / phi[f_move] != out.bytes_per_element)) {
            throw std::logic_error("fcp::bench::bends: " + grid[k].id +
                                   " moves another number of bytes per element");
        }
        out.bytes_per_element = phi[f_l2] / phi[f_move];
        if (!std::isnan(T[k])) {
            used.push_back({pm::footprint_of(shapes[0]), shapes, T[k]});
        }
    }
    out.used = used.size();
    std::sort(used.begin(), used.end(),
              [](const copy_case &a, const copy_case &b) { return a.footprint < b.footprint; });
    // The distinct footprints, and how many cases are at or below each.
    std::vector<std::uint64_t> F;
    std::vector<std::size_t> upto;
    for (std::size_t i = 0; i < used.size(); ++i) {
        if (F.empty() || used[i].footprint != F.back()) {
            F.push_back(used[i].footprint);
            upto.push_back(0);
        }
        upto.back() = i + 1;
    }

    model::fit_input in;
    for (const std::size_t f : columns) {
        in.names.emplace_back(pm::features()[f].name);
    }
    in.prior.assign(4, 0.0);
    in.free.assign(4, true);
    for (std::size_t i = 0; i < used.size(); ++i) {
        in.length.push_back(i); // each case its own group: every case weighs the same
        in.time.push_back(used[i].time);
    }
    const std::vector<double> zero{0.0};
    double best = std::numeric_limits<double>::infinity();
    std::size_t best_a = 0, best_b = 0;
    std::vector<double> best_theta;
    const std::size_t n = used.size();
    for (std::size_t a = 0; a < F.size(); ++a) {
        if (upto[a] < kMinSide) {
            continue;
        }
        for (std::size_t b = a + 1; b < F.size(); ++b) {
            if (upto[b] - upto[a] < kMinSide || n - upto[b] < kMinSide) {
                continue;
            }
            const pm::feature_params params{F[a], F[b]};
            in.phi = model::matrix(n, 4);
            for (std::size_t i = 0; i < n; ++i) {
                const pm::fvec phi = pm::features_of(used[i].shapes, params);
                for (std::size_t c = 0; c < 4; ++c) {
                    in.phi(i, c) = static_cast<double>(phi[columns[c]]);
                }
            }
            const model::fit_result r =
                model::fit(in, {}, zero, std::numeric_limits<double>::infinity());
            ++out.pairs;
            if (r.rms_relative < best) { // strictly: a tie keeps the smaller F1, then F2
                best = r.rms_relative;
                best_a = a;
                best_b = b;
                best_theta = r.theta;
            }
        }
    }
    const pm::feature_params b2{};
    out.params = b2;
    if (out.pairs == 0) {
        return out;
    }
    out.fitted = true;
    out.rms_relative = best;
    out.theta_op = best_theta[0];
    out.theta_move = best_theta[1];
    out.theta_l2 = best_theta[2];
    out.theta_dram = best_theta[3];
    const auto make = [&](std::size_t a, double step) {
        fitted_break k;
        k.below = F[a];
        k.above = F[a + 1];
        k.value = isqrt(F[a] * F[a + 1]);
        k.step = step;
        k.clear = out.theta_move > 0 && step >= kMinStep;
        return k;
    };
    const double bpe = static_cast<double>(out.bytes_per_element);
    const double below_l2 = out.theta_move;
    const double below_dram = out.theta_move + out.theta_l2 * bpe;
    out.lower = make(best_a, below_l2 > 0 ? out.theta_l2 * bpe / below_l2 : 0.0);
    out.upper = make(best_b, below_dram > 0 ? out.theta_dram * bpe / below_dram : 0.0);
    // √(64 KiB · 8 MiB) = 2^19.5 bytes: a lone clear break below it is T1, at or above it T2.
    const auto nearer_t1 = [](std::uint64_t v) { return v * v < (std::uint64_t{1} << 39); };
    if (out.lower.clear && out.upper.clear) {
        out.params.l2_bytes = out.lower.value;
        out.params.dram_bytes = out.upper.value;
        out.t1_from_rule = out.t2_from_rule = true;
    } else if (out.lower.clear || out.upper.clear) {
        const std::uint64_t v = out.lower.clear ? out.lower.value : out.upper.value;
        if (nearer_t1(v)) {
            out.params.l2_bytes = v;
            out.t1_from_rule = true;
        } else {
            out.params.dram_bytes = v;
            out.t2_from_rule = true;
        }
    }
    return out;
}

std::string report(const bend_result &r)
{
    std::string s;
    s += "bend.cases\t" + std::to_string(r.cases) + "\n";
    s += "bend.used\t" + std::to_string(r.used) + "\n";
    s += "bend.pairs\t" + std::to_string(r.pairs) + "\n";
    if (r.fitted) {
        s += "bend.theta_ns\top " + fmt("%.6g", r.theta_op) + "\tmove " +
             fmt("%.6g", r.theta_move) + "\tbytes.l2 " + fmt("%.6g", r.theta_l2) + "\tbytes.dram " +
             fmt("%.6g", r.theta_dram) + "\n";
        s += "bend.rms_relative\t" + fmt("%.4g", r.rms_relative) + "\n";
        s += "bend.break\tbelow_bytes\tabove_bytes\tvalue_bytes\tstep\tclear\n";
        for (const auto &[name, k] : {std::pair{"lower", &r.lower}, std::pair{"upper", &r.upper}}) {
            s += std::string("bend.") + name + "\t" + std::to_string(k->below) + "\t" +
                 std::to_string(k->above) + "\t" + std::to_string(k->value) + "\t" +
                 fmt("%.4g", k->step) + "\t" + (k->clear ? "yes" : "no") + "\n";
        }
    }
    s += "T1_bytes\t" + std::to_string(r.params.l2_bytes) + "\t" +
         (r.t1_from_rule ? "bend point" : "b2.md") + "\n";
    s += "T2_bytes\t" + std::to_string(r.params.dram_bytes) + "\t" +
         (r.t2_from_rule ? "bend point" : "b2.md") + "\n";
    return s;
}

} // namespace fcp::bench::bends
