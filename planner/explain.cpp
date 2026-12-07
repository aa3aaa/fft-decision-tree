// fcp explain: B2's prediction for one plan, split up (explain.hpp).
#include "explain.hpp"

#include "fcp/planner/tree.hpp"

#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace fcp::planner::model {

namespace {

std::string decimal(cost_t v)
{
    if (v == 0) {
        return "0";
    }
    std::string s;
    while (v != 0) {
        s.insert(s.begin(), static_cast<char>('0' + static_cast<int>(v % 10)));
        v /= 10;
    }
    return s;
}

std::string number(double v)
{
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.6g", v);
    return buf;
}

std::string padded(std::string s, std::size_t width)
{
    if (s.size() < width) {
        s.append(width - s.size(), ' ');
    }
    return s;
}

std::string op_text(const format::op &o)
{
    std::string s;
    switch (o.opcode) {
    case format::kOpDft:
        s = "DFT " + std::to_string(o.radix);
        if ((o.op_flags & format::kDftTwIn) != 0) {
            s += " tw_in";
        }
        if ((o.op_flags & format::kDftTwOut) != 0) {
            s += " tw_out";
        }
        break;
    case format::kOpCmul:
        s = "CMUL";
        break;
    case format::kOpCopy:
        s = "COPY";
        break;
    case format::kOpZero:
        s = "ZERO";
        break;
    case format::kOpAddb:
        s = "ADDB";
        break;
    default:
        s = "op " + std::to_string(o.opcode);
        break;
    }
    s += " [";
    for (unsigned d = 0; d < o.ndims; ++d) {
        s += (d == 0 ? "" : " ") + std::to_string(o.counts[d]);
    }
    return s + "]";
}

} // namespace

theta parse_theta(std::istream &in)
{
    std::map<std::string_view, std::size_t> index;
    for (std::size_t f = 0; f < kFeatures; ++f) {
        index.emplace(features()[f].name, f);
    }
    theta t{};
    std::vector<bool> seen(kFeatures, false);
    std::string line;
    for (std::size_t lineno = 1; std::getline(in, line); ++lineno) {
        const auto fail = [&](const std::string &why) {
            throw std::invalid_argument("theta, line " + std::to_string(lineno) + ": " + why);
        };
        if (const std::size_t hash = line.find('#'); hash != std::string::npos) {
            line.erase(hash);
        }
        std::istringstream fields(line);
        std::string name;
        std::string value;
        std::string extra;
        if (!(fields >> name)) {
            continue;
        }
        if (!(fields >> value) || (fields >> extra)) {
            fail("expected `name value`");
        }
        const auto it = index.find(name);
        if (it == index.end()) {
            fail("no coefficient " + name);
        }
        if (seen[it->second]) {
            fail(name + " a second time");
        }
        std::size_t used = 0;
        double v = 0;
        try {
            v = std::stod(value, &used);
        } catch (const std::exception &) {
            used = 0;
        }
        if (used != value.size()) {
            fail("not a number: " + value);
        }
        t[it->second] = v;
        seen[it->second] = true;
    }
    for (std::size_t f = 0; f < kFeatures; ++f) {
        if (!seen[f]) {
            throw std::invalid_argument("theta: no line for " + std::string(features()[f].name));
        }
    }
    check_theta(t);
    return t;
}

std::string theta_text(const theta &t)
{
    std::string out;
    for (std::size_t f = 0; f < kFeatures; ++f) {
        char buf[40];
        std::snprintf(buf, sizeof buf, " %.17g\n", t[f]);
        out += std::string(features()[f].name) + buf;
    }
    return out;
}

std::string explain(const b2_plan &p, const theta &t, const feature_params &params,
                    const explain_options &o)
{
    const fixed_theta q = to_fixed(t);
    const std::vector<op_shape> shapes = shapes_of(p.plan);
    const fvec phi = features_of(shapes, params);
    const cost_t total = cost(q, phi);
    const double whole = predicted(q, total);
    const auto share = [&](cost_t part) {
        return total == 0
                   ? std::string("-")
                   : number(100.0 * static_cast<double>(part) / static_cast<double>(total)) + "%";
    };

    std::string out;
    out += "tree        " + to_text(p.chosen) + "\n";
    out += "plan        " + std::to_string(p.plan.ops.size()) + " ops, " +
           std::to_string(p.plan.tables.size()) + " tables\n";
    out += "prediction  " + number(whole) + " (exactly " + decimal(total) + " x 2^" +
           std::to_string(q.exp) + ")\n";
    out += std::string("additivity  ") +
           (total == p.cost && phi == p.phi
                ? "holds: the DP's minimum is the sum over the plan's ops\n"
                : "FAILS: the DP's minimum is " + decimal(p.cost) + "\n");

    // Groups in the order of the coefficient list.
    std::vector<std::string_view> groups;
    std::map<std::string_view, cost_t> by_group;
    for (std::size_t f = 0; f < kFeatures; ++f) {
        const std::string_view g = features()[f].group;
        if (by_group.find(g) == by_group.end()) {
            groups.push_back(g);
            by_group[g] = 0;
        }
        by_group[g] += cost_t{q.q[f]} * phi[f];
    }
    out += "\ngroup          share       prediction\n";
    for (const std::string_view g : groups) {
        out += "  " + padded(std::string(g), 13) + padded(share(by_group[g]), 12) +
               number(predicted(q, by_group[g])) + "\n";
    }

    out += "\nfeature          phi           theta       theta*phi\n";
    for (std::size_t f = 0; f < kFeatures; ++f) {
        if (phi[f] == 0) {
            continue;
        }
        out += "  " + padded(std::string(features()[f].name), 15) +
               padded(std::to_string(phi[f]), 14) + padded(number(t[f]), 12) +
               number(predicted(q, cost_t{q.q[f]} * phi[f])) + "\n";
    }

    if (o.per_op) {
        out += "\nop    what                          share       prediction\n";
        for (std::size_t i = 0; i < shapes.size(); ++i) {
            const cost_t c = cost(q, features_of(shapes[i], params));
            out += "  " + padded(std::to_string(i), 4) + padded(op_text(shapes[i].op), 30) +
                   padded(share(c), 12) + number(predicted(q, c)) + "\n";
        }
    }
    return out;
}

} // namespace fcp::planner::model
