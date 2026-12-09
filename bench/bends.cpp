#include "bends.hpp"

#include "linalg.hpp"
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

// No break for a level: the index that stands for it, and a level no case is above.
constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();
constexpr std::uint64_t kAbove = std::numeric_limits<std::uint64_t>::max();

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
    double moved = 0; // the case's move feature: elements moved
    int group = -1;   // its timing group (docs/stage-a.md: cases timed together)
};

// The median of a few values.
double median(std::vector<double> v)
{
    std::sort(v.begin(), v.end());
    const std::size_t h = v.size() / 2;
    return v.size() % 2 == 1 ? v[h] : (v[h - 1] + v[h]) / 2;
}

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
            used.push_back({pm::footprint_of(shapes[0]), shapes, T[k],
                            static_cast<double>(phi[f_move]), grid[k].group});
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

    const std::size_t n = used.size();
    // The value of the break after F[a], and whether it is in T1's or T2's window.
    const auto value = [&](std::size_t a) { return isqrt(F[a] * F[a + 1]); };
    std::vector<std::size_t> t1, t2; // the breaks of each window, ascending, then kNone
    for (std::size_t a = 0; a + 1 < F.size(); ++a) {
        // A break between two timing groups is none: there a step and the groups' scales are one
        // model, and the fit could take either.
        if (used[upto[a] - 1].group != used[upto[a]].group) {
            continue;
        }
        if (value(a) >= kT1Least && value(a) <= kT1Most) {
            t1.push_back(a);
        }
        if (value(a) >= kT2Least && value(a) <= kT2Most) {
            t2.push_back(a);
        }
    }
    t1.push_back(kNone);
    t2.push_back(kNone);
    // Cases at or below a break, with kNone below every case or above them all.
    const auto below = [&](std::size_t a, std::size_t none) { return a == kNone ? none : upto[a]; };

    // Each case's timing group as an index: 0 for the group of the smallest footprint, whose scale
    // is 1.
    std::vector<int> ids;
    std::vector<std::size_t> gi(n);
    for (std::size_t i = 0; i < n; ++i) {
        auto it = std::find(ids.begin(), ids.end(), used[i].group);
        if (it == ids.end()) {
            ids.push_back(used[i].group);
            it = ids.end() - 1;
        }
        gi[i] = static_cast<std::size_t>(it - ids.begin());
    }
    // Row i of the fit: the case's 4 features over its time, and −1 in its group's scale column
    // against a target of 0 (the first group: no column, a target of 1; a scale at a bound: no
    // column, the bound as target). So a row's error is model / time − its group's scale h, which
    // for h = 1 is the relative error.
    std::vector<double> target(n);
    for (std::size_t i = 0; i < n; ++i) {
        target[i] = gi[i] == 0 ? 1.0 : 0.0;
    }

    double best = std::numeric_limits<double>::infinity();
    std::size_t best_a = kNone, best_b = kNone;
    std::vector<double> best_theta, best_scale;
    for (const std::size_t a : t1) {
        for (const std::size_t b : t2) {
            const std::size_t lo = below(a, 0); // cases below T1's break
            const std::size_t hi = below(b, n); // cases below T2's break
            if ((a != kNone && lo < kMinSide) || hi < lo || hi - lo < kMinSide ||
                (b != kNone && n - hi < kMinSide)) {
                continue;
            }
            const pm::feature_params params{a == kNone ? kAbove : value(a),
                                            b == kNone ? kAbove : value(b)};
            std::vector<pm::fvec> phi(n);
            for (std::size_t i = 0; i < n; ++i) {
                phi[i] = pm::features_of(used[i].shapes, params);
            }
            // Each scale but the first is free, at 1 / kScaleMost or at kScaleMost: 3^(groups − 1)
            // faces of the box. The least squares over the box is the best face whose free scales
            // lie in it.
            const std::size_t ng = ids.size() - 1;
            std::size_t faces = 1;
            for (std::size_t k = 0; k < ng; ++k) {
                faces *= 3;
            }
            double rms = std::numeric_limits<double>::infinity();
            std::vector<double> theta, scale;
            for (std::size_t f = 0; f < faces; ++f) {
                std::vector<int> at(ng);
                std::vector<std::size_t> col(ng);
                std::size_t free = 0;
                for (std::size_t k = 0, r = f; k < ng; ++k, r /= 3) {
                    at[k] = static_cast<int>(r % 3);
                    col[k] = at[k] == 0 ? 4 + free++ : 0;
                }
                model::matrix A(n, 4 + free);
                std::vector<double> tf = target;
                for (std::size_t i = 0; i < n; ++i) {
                    for (std::size_t c = 0; c < 4; ++c) {
                        A(i, c) = static_cast<double>(phi[i][columns[c]]) / used[i].time;
                    }
                    if (gi[i] > 0) {
                        const std::size_t k = gi[i] - 1;
                        if (at[k] == 0) {
                            A(i, col[k]) = -1.0;
                        } else {
                            tf[i] = at[k] == 1 ? 1 / kScaleMost : kScaleMost;
                        }
                    }
                }
                const std::vector<double> x = model::nnls(A, tf).x;
                std::vector<double> h(1, 1.0);
                bool inside = true;
                for (std::size_t k = 0; k < ng; ++k) {
                    if (at[k] == 0) {
                        h.push_back(x[col[k]]);
                        inside = inside && x[col[k]] * kScaleMost >= 1 && x[col[k]] <= kScaleMost;
                    } else {
                        h.push_back(at[k] == 1 ? 1 / kScaleMost : kScaleMost);
                    }
                }
                if (!inside) {
                    continue;
                }
                const std::vector<double> ax = model::times(A, x);
                double sum = 0;
                for (std::size_t i = 0; i < n; ++i) {
                    sum += (ax[i] - tf[i]) * (ax[i] - tf[i]);
                }
                const double r = std::sqrt(sum / static_cast<double>(n));
                if (r < rms) {
                    rms = r;
                    theta.assign(x.begin(), x.begin() + 4);
                    scale = h;
                }
            }
            ++out.fits;
            if (rms < best) { // strictly: a tie keeps the earlier choice
                best = rms;
                best_a = a;
                best_b = b;
                best_theta = theta;
                best_scale = scale;
            }
        }
    }
    out.params.l2_bytes = kB2T1;
    out.params.dram_bytes = kB2T2;
    if (out.fits == 0) {
        return out;
    }
    out.fitted = true;
    out.rms_relative = best;
    out.theta_op = best_theta[0];
    out.theta_move = best_theta[1];
    out.theta_l2 = best_theta[2];
    out.theta_dram = best_theta[3];
    out.group_scale = best_scale;
    const auto at_bound = [](double h) { return h == kScaleMost || h == 1 / kScaleMost; };
    out.scale_at_bound = std::any_of(best_scale.begin() + 1, best_scale.end(), at_bound);
    // The cases' own rise across a break: the median time per element (each time on the first
    // group's scale), less the fitted op, of the kRiseSide cases just above it over that of the
    // kRiseSide just below, less 1; 0 unless they all lie within kNear of the break, and 0 when
    // they are of two groups and either group's scale is at a bound: that group may be further
    // apart than the bound, and the rest would read as a rise.
    const auto rise = [&](std::size_t a) {
        const std::size_t lo = upto[a];
        if (lo < kRiseSide || n - lo < kRiseSide) {
            return 0.0;
        }
        const double v = static_cast<double>(value(a));
        if (static_cast<double>(used[lo - kRiseSide].footprint) * kNear < v ||
            static_cast<double>(used[lo + kRiseSide - 1].footprint) > v * kNear) {
            return 0.0;
        }
        for (std::size_t i = lo - kRiseSide; i < lo + kRiseSide; ++i) {
            if (gi[i] != gi[lo] && (at_bound(best_scale[gi[i]]) || at_bound(best_scale[gi[lo]]))) {
                return 0.0;
            }
        }
        std::vector<double> below, above;
        for (std::size_t i = 0; i < kRiseSide; ++i) {
            below.push_back((used[lo - 1 - i].time * best_scale[gi[lo - 1 - i]] - out.theta_op) /
                            used[lo - 1 - i].moved);
            above.push_back((used[lo + i].time * best_scale[gi[lo + i]] - out.theta_op) /
                            used[lo + i].moved);
        }
        const double b = median(below);
        return b > 0 ? median(above) / b - 1 : 0.0;
    };
    const auto make = [&](std::size_t a, double step) {
        fitted_break k;
        if (a == kNone) {
            return k;
        }
        k.present = true;
        k.below = F[a];
        k.above = F[a + 1];
        k.value = value(a);
        k.step = step;
        k.rise = rise(a);
        k.clear = out.theta_move > 0 && step >= kMinStep && k.rise >= kMinStep;
        return k;
    };
    const double bpe = static_cast<double>(out.bytes_per_element);
    const double below_l2 = out.theta_move;
    const double below_dram = out.theta_move + out.theta_l2 * bpe;
    out.lower = make(best_a, below_l2 > 0 ? out.theta_l2 * bpe / below_l2 : 0.0);
    out.upper = make(best_b, below_dram > 0 ? out.theta_dram * bpe / below_dram : 0.0);
    if (out.lower.clear) {
        out.params.l2_bytes = out.lower.value;
        out.t1_from_rule = true;
    }
    if (out.upper.clear) {
        out.params.dram_bytes = out.upper.value;
        out.t2_from_rule = true;
    }
    return out;
}

std::string report(const bend_result &r)
{
    std::string s;
    s += "bend.cases\t" + std::to_string(r.cases) + "\n";
    s += "bend.used\t" + std::to_string(r.used) + "\n";
    s += "bend.fits\t" + std::to_string(r.fits) + "\n";
    if (r.fitted) {
        s += "bend.theta_ns\top " + fmt("%.6g", r.theta_op) + "\tmove " +
             fmt("%.6g", r.theta_move) + "\tbytes.l2 " + fmt("%.6g", r.theta_l2) + "\tbytes.dram " +
             fmt("%.6g", r.theta_dram) + "\n";
        s += "bend.rms_relative\t" + fmt("%.4g", r.rms_relative) + "\n";
        s += "bend.group_scale";
        for (const double h : r.group_scale) {
            s += "\t" + fmt("%.6g", h);
        }
        s += r.scale_at_bound ? "\tat a bound\n" : "\n";
        s += "bend.break\tbelow_bytes\tabove_bytes\tvalue_bytes\tstep\trise\tclear\n";
        for (const auto &[name, k] : {std::pair{"lower", &r.lower}, std::pair{"upper", &r.upper}}) {
            s += std::string("bend.") + name + "\t";
            s += k->present ? std::to_string(k->below) + "\t" + std::to_string(k->above) + "\t" +
                                  std::to_string(k->value) + "\t" + fmt("%.4g", k->step) + "\t" +
                                  fmt("%.4g", k->rise) + "\t" + (k->clear ? "yes" : "no")
                            : std::string("none");
            s += "\n";
        }
    }
    s += "T1_bytes\t" + std::to_string(r.params.l2_bytes) + "\t" +
         (r.t1_from_rule ? "bend point" : "b2.md") + "\n";
    s += "T2_bytes\t" + std::to_string(r.params.dram_bytes) + "\t" +
         (r.t2_from_rule ? "bend point" : "b2.md") + "\n";
    return s;
}

} // namespace fcp::bench::bends
