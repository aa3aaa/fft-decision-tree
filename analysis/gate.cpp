#include "gate.hpp"

#include "rng.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <set>
#include <sstream>
#include <stdexcept>

namespace fcp::analysis {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

[[noreturn]] void refuse(const std::string &what)
{
    throw std::invalid_argument("gate: " + what);
}

std::size_t class_index(const std::string &cls)
{
    for (std::size_t c = 0; c < kClasses.size(); ++c) {
        if (kClasses[c] == cls) {
            return c;
        }
    }
    refuse("unknown class " + cls);
}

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

std::uint64_t parse_n(const std::string &s, std::size_t line)
{
    if (s.empty() || s.size() > 19 || s.find_first_not_of("0123456789") != std::string::npos) {
        refuse("line " + std::to_string(line) + ": n is not a decimal number");
    }
    return std::stoull(s);
}

double parse_real(const std::string &s, std::size_t line)
{
    std::size_t end = 0;
    double v = kNaN;
    try {
        v = std::stod(s, &end);
    } catch (const std::exception &) {
        end = 0;
    }
    if (end != s.size() || s.empty() || !std::isfinite(v)) {
        refuse("line " + std::to_string(line) + ": " + s + " is not a finite number");
    }
    return v;
}

// Lines of a table: comments and blank lines skipped, the header checked, each row split.
std::vector<std::pair<std::size_t, std::vector<std::string>>>
table_rows(std::istream &in, const std::vector<std::string> &header)
{
    std::vector<std::pair<std::size_t, std::vector<std::string>>> out;
    std::string line;
    std::size_t number = 0;
    bool seen_header = false;
    while (std::getline(in, line)) {
        ++number;
        if (line.empty() || line[0] == '#') {
            continue;
        }
        std::vector<std::string> f = split_tabs(line);
        if (!seen_header) {
            if (f != header) {
                refuse("line " + std::to_string(number) + ": not the table's header");
            }
            seen_header = true;
            continue;
        }
        if (f.size() != header.size()) {
            refuse("line " + std::to_string(number) + ": " + std::to_string(f.size()) +
                   " columns, not " + std::to_string(header.size()));
        }
        out.emplace_back(number, std::move(f));
    }
    if (!seen_header) {
        refuse("no header");
    }
    return out;
}

std::string g17(double v)
{
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.17g", v);
    return buf;
}

std::string g6(double v)
{
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.6g", v);
    return buf;
}

double mean_r(const std::vector<const gate_row *> &rows, int s, int f)
{
    double sum = 0;
    for (const gate_row *r : rows) {
        sum += r->r[static_cast<std::size_t>(s)][static_cast<std::size_t>(f)];
    }
    return sum / static_cast<double>(rows.size());
}

double mean_abs_a(const std::vector<const gate_row *> &rows, int s)
{
    double sum = 0;
    for (const gate_row *r : rows) {
        sum += std::abs(r->a[static_cast<std::size_t>(s)]);
    }
    return sum / static_cast<double>(rows.size());
}

} // namespace

gate_stats gate(const std::vector<gate_row> &rows, int replicates)
{
    if (replicates <= 0 || replicates % 40 != 0) {
        refuse("the replicates are not a positive multiple of 40");
    }
    // Each class's rows, ascending n.
    std::array<std::vector<const gate_row *>, kClasses.size()> by_class;
    std::set<std::uint64_t> seen;
    for (const gate_row &r : rows) {
        if (!seen.insert(r.n).second) {
            refuse("length " + std::to_string(r.n) + " twice");
        }
        by_class[class_index(r.cls)].push_back(&r);
    }
    gate_stats st;
    st.lengths = rows.size();
    std::vector<const gate_row *> all;
    for (std::size_t c = 0; c < kClasses.size(); ++c) {
        std::sort(by_class[c].begin(), by_class[c].end(),
                  [](const gate_row *x, const gate_row *y) { return x->n < y->n; });
        if (!by_class[c].empty()) {
            st.per_class[std::string(kClasses[c])] = by_class[c].size();
        }
        all.insert(all.end(), by_class[c].begin(), by_class[c].end());
    }
    if (rows.empty()) {
        return st; // no gate set: the gate does not pass
    }

    // The point values, on the gate set in class order, ascending n within a class.
    for (int s = 0; s < kSessions; ++s) {
        st.M[static_cast<std::size_t>(s)] = mean_abs_a(all, s);
        for (int f = 0; f < kFits; ++f) {
            const auto si = static_cast<std::size_t>(s);
            const auto fi = static_cast<std::size_t>(f);
            st.D[si][fi] = mean_r(all, s, f);
            st.delta[si][fi] = st.D[si][fi] - st.M[si];
        }
    }

    // The bootstrap: one resample per replicate, every statistic on it.
    ref::SplitMix64 rng(kBootstrapSeed);
    std::array<std::array<std::vector<double>, kFits>, kSessions> values;
    for (auto &row : values) {
        for (auto &v : row) {
            v.reserve(static_cast<std::size_t>(replicates));
        }
    }
    std::vector<const gate_row *> sample;
    sample.reserve(rows.size());
    for (int rep = 0; rep < replicates; ++rep) {
        sample.clear();
        for (const std::vector<const gate_row *> &members : by_class) {
            const std::uint64_t nc = members.size();
            for (std::uint64_t k = 0; k < nc; ++k) {
                sample.push_back(members[static_cast<std::size_t>(rng.below(nc))]);
            }
        }
        for (int s = 0; s < kSessions; ++s) {
            const double m = mean_abs_a(sample, s);
            for (int f = 0; f < kFits; ++f) {
                values[static_cast<std::size_t>(s)][static_cast<std::size_t>(f)].push_back(
                    mean_r(sample, s, f) - m);
            }
        }
    }
    const auto k = static_cast<std::size_t>(replicates);
    st.pass = true;
    for (std::size_t s = 0; s < kSessions; ++s) {
        for (std::size_t f = 0; f < kFits; ++f) {
            std::vector<double> &v = values[s][f];
            std::sort(v.begin(), v.end());
            quantiles &q = st.delta_q[s][f];
            q.lower = v[k / 20 - 1];
            q.upper = v[19 * k / 20];
            q.two_lo = v[k / 40 - 1];
            q.two_hi = v[39 * k / 40];
            st.pass = st.pass && q.lower > 0;
        }
    }
    return st;
}

gate_set gate_set_of(const std::vector<time_row> &times,
                     const std::map<std::uint64_t, std::string> &excluded)
{
    struct cells {
        std::string cls;
        std::array<bool, kSessions> seen{};
        std::array<std::array<double, kCandidates>, kSessions> T{};
    };
    std::map<std::uint64_t, cells> by_n;
    for (const time_row &t : times) {
        if (t.session < 0 || t.session >= kSessions) {
            refuse("a session outside S1 to S3");
        }
        class_index(t.cls);
        auto [it, fresh] = by_n.try_emplace(t.n);
        cells &c = it->second;
        if (fresh) {
            c.cls = t.cls;
        } else if (c.cls != t.cls) {
            refuse("length " + std::to_string(t.n) + " has two classes");
        }
        const auto s = static_cast<std::size_t>(t.session);
        if (c.seen[s]) {
            refuse("length " + std::to_string(t.n) + " twice in " + std::string(kSessionNames[s]));
        }
        c.seen[s] = true;
        for (double v : t.T) {
            if (!std::isnan(v) && (!std::isfinite(v) || v <= 0)) {
                refuse("length " + std::to_string(t.n) + ": a T that is not above 0");
            }
        }
        c.T[s] = t.T;
    }
    gate_set out;
    for (const auto &[n, c] : by_n) {
        std::string reason;
        for (std::size_t s = 0; s < kSessions && reason.empty(); ++s) {
            bool present = c.seen[s];
            for (std::size_t k = 0; k < kCandidates && present; ++k) {
                present = !std::isnan(c.T[s][k]);
            }
            if (!present) {
                reason = "missing in " + std::string(kSessionNames[s]);
            }
        }
        const auto ex = excluded.find(n);
        if (ex != excluded.end()) {
            reason = ex->second;
        }
        if (!reason.empty()) {
            dropped d{n, c.cls, reason, {}};
            for (std::size_t s = 0; s < kSessions; ++s) {
                const double x = c.seen[s] ? c.T[s][b1fit_1] : kNaN;
                const double y = c.seen[s] ? c.T[s][b2_1] : kNaN;
                d.r1[s] = std::isnan(x) || std::isnan(y) ? kNaN : std::log(x) - std::log(y);
            }
            out.out.push_back(d);
            continue;
        }
        gate_row g;
        g.n = n;
        g.cls = c.cls;
        for (std::size_t s = 0; s < kSessions; ++s) {
            const std::array<double, kCandidates> &T = c.T[s];
            g.a[s] = std::log(T[twin]) - std::log(T[b2_1]);
            for (std::size_t f = 0; f < kFits; ++f) {
                g.r[s][f] = std::log(T[b1fit_1 + f]) - std::log(T[b2_1 + f]);
            }
        }
        out.rows.push_back(g);
    }
    return out;
}

std::vector<time_row> parse_times(std::istream &in)
{
    std::vector<std::string> header{"n", "class", "session"};
    for (std::string_view c : kCandidateNames) {
        header.emplace_back(c);
    }
    std::vector<time_row> out;
    for (const auto &[line, f] : table_rows(in, header)) {
        time_row t;
        t.n = parse_n(f[0], line);
        t.cls = f[1];
        t.session = -1;
        for (int s = 0; s < kSessions; ++s) {
            if (f[2] == kSessionNames[static_cast<std::size_t>(s)]) {
                t.session = s;
            }
        }
        if (t.session < 0) {
            refuse("line " + std::to_string(line) + ": session " + f[2]);
        }
        for (std::size_t k = 0; k < kCandidates; ++k) {
            const std::string &v = f[3 + k];
            t.T[k] = v == "NA" ? kNaN : parse_real(v, line);
        }
        out.push_back(t);
    }
    return out;
}

std::vector<gate_row> parse_ra(std::istream &in)
{
    std::vector<std::string> header{"n", "class"};
    for (int s = 1; s <= kSessions; ++s) {
        header.push_back("a_S" + std::to_string(s));
    }
    for (int s = 1; s <= kSessions; ++s) {
        for (int f = 1; f <= kFits; ++f) {
            header.push_back("r_S" + std::to_string(s) + "_" + std::to_string(f));
        }
    }
    std::vector<gate_row> out;
    for (const auto &[line, f] : table_rows(in, header)) {
        gate_row g;
        g.n = parse_n(f[0], line);
        g.cls = f[1];
        std::size_t k = 2;
        for (std::size_t s = 0; s < kSessions; ++s) {
            g.a[s] = parse_real(f[k++], line);
        }
        for (std::size_t s = 0; s < kSessions; ++s) {
            for (std::size_t fi = 0; fi < kFits; ++fi) {
                g.r[s][fi] = parse_real(f[k++], line);
            }
        }
        out.push_back(g);
    }
    return out;
}

std::map<std::uint64_t, std::string> parse_excluded(std::istream &in)
{
    std::map<std::uint64_t, std::string> out;
    for (const auto &[line, f] : table_rows(in, {"n", "reason"})) {
        if (f[1].empty() || !out.emplace(parse_n(f[0], line), f[1]).second) {
            refuse("line " + std::to_string(line) + ": a length twice, or no reason");
        }
    }
    return out;
}

std::string report(const gate_set &set, const gate_stats &st)
{
    std::ostringstream o;
    o << "gate_set\t" << st.lengths << "\n";
    for (std::string_view c : kClasses) {
        const auto it = st.per_class.find(std::string(c));
        o << "class\t" << c << "\t" << (it == st.per_class.end() ? 0 : it->second) << "\n";
    }
    std::map<std::string, std::size_t> reasons;
    for (const dropped &d : set.out) {
        ++reasons[d.reason];
    }
    for (const auto &[reason, count] : reasons) {
        o << "dropped\t" << reason << "\t" << count << "\n";
    }
    for (const dropped &d : set.out) {
        o << "left_out\t" << d.n << "\t" << d.cls << "\t" << d.reason;
        for (double r : d.r1) {
            o << "\t" << (std::isnan(r) ? std::string("NA") : g6(r));
        }
        o << "\n";
    }
    o << "session\tfit\tD\tM\tdelta\tlower_95\tupper_95\ttwo_sided_lo\ttwo_sided_hi\n";
    for (std::size_t s = 0; s < kSessions; ++s) {
        for (std::size_t f = 0; f < kFits; ++f) {
            const quantiles &q = st.delta_q[s][f];
            o << kSessionNames[s] << "\t" << f + 1 << "\t" << g6(st.D[s][f]) << "\t" << g6(st.M[s])
              << "\t" << g6(st.delta[s][f]) << "\t" << g6(q.lower) << "\t" << g6(q.upper) << "\t"
              << g6(q.two_lo) << "\t" << g6(q.two_hi) << "\n";
        }
    }
    o << (st.pass ? "gate pass" : "gate fail") << "\n";
    return o.str();
}

std::string quantile_lines(const gate_stats &st)
{
    std::string s;
    for (std::size_t i = 0; i < kSessions; ++i) {
        for (std::size_t f = 0; f < kFits; ++f) {
            const quantiles &q = st.delta_q[i][f];
            s += std::string(kSessionNames[i]) + " " + std::to_string(f + 1) + " " + g17(q.lower) +
                 " " + g17(q.upper) + " " + g17(q.two_lo) + " " + g17(q.two_hi) + "\n";
        }
    }
    return s;
}

} // namespace fcp::analysis
