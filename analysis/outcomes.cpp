#include "outcomes.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace fcp::analysis::outcomes {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();
constexpr double kAlpha = 0.05;

std::optional<int> audit_index(const std::string &role)
{
    if (role.size() != 8 || role.compare(0, 6, "audit_") != 0 || role[6] < '0' || role[6] > '9' ||
        role[7] < '0' || role[7] > '9') {
        return std::nullopt;
    }
    const int k = 10 * (role[6] - '0') + (role[7] - '0');
    return k < static_cast<int>(kAuditPlans) ? std::optional<int>(k) : std::nullopt;
}

std::optional<std::size_t> planner_index(const std::string &role)
{
    for (std::size_t p = 0; p < kPlanners; ++p) {
        if (kPlannerNames[p] == role) {
            return p;
        }
    }
    return std::nullopt;
}

// The lengths kept, in class order and ascending n within a class.
std::vector<const length_data *>
in_class_order(const dataset &d, const std::function<bool(const length_data &)> &keep)
{
    std::vector<const length_data *> out;
    for (std::size_t c = 0; c < kClasses.size(); ++c) {
        for (const length_data &x : d.lengths) {
            if (x.cls == kClasses[c] && keep(x)) {
                out.push_back(&x);
            }
        }
    }
    return out;
}

double mean3(const std::array<double, kSets> &v)
{
    return (v[0] + v[1] + v[2]) / 3.0;
}

} // namespace

// ---- Input -------------------------------------------------------------------------------------

std::vector<plan_row> parse_plans(std::istream &in)
{
    std::vector<plan_row> out;
    for (const auto &[line, f] :
         table_rows(in, {"n", "class", "role", "key", "order", "predicted"})) {
        plan_row r;
        r.n = parse_n(f[0], line);
        r.cls = f[1];
        r.role = f[2];
        r.key = f[3];
        if (r.key.empty()) {
            refuse("line " + std::to_string(line) + ": an empty key");
        }
        if (f[4] == "NA") {
            r.order = -1;
        } else {
            const std::uint64_t o = parse_n(f[4], line);
            if (o > 1000000) {
                refuse("line " + std::to_string(line) + ": order " + f[4]);
            }
            r.order = static_cast<int>(o);
        }
        r.predicted = f[5] == "NA" ? kNaN : parse_real(f[5], line);
        out.push_back(r);
    }
    return out;
}

std::vector<time_row> parse_times(std::istream &in)
{
    std::vector<std::string> header{"n", "session", "key"};
    for (int r = 1; r <= kRounds; ++r) {
        header.push_back(std::string(r < 10 ? "t0" : "t") + std::to_string(r));
    }
    std::vector<time_row> out;
    for (const auto &[line, f] : table_rows(in, header)) {
        time_row t;
        t.n = parse_n(f[0], line);
        if (f[1].size() != 2 || (f[1][0] != 'E' && f[1][0] != 'T') || f[1][1] < '1' ||
            f[1][1] > '3') {
            refuse("line " + std::to_string(line) + ": session " + f[1]);
        }
        t.set = f[1][0];
        t.session = f[1][1] - '1';
        t.key = f[2];
        for (std::size_t r = 0; r < kRounds; ++r) {
            t.t[r] = f[3 + r] == "NA" ? kNaN : parse_real(f[3 + r], line);
        }
        out.push_back(t);
    }
    return out;
}

bool length_data::present(std::size_t s, const std::string &k) const
{
    return k != "-" && cells[s].count(k) != 0;
}

bool length_data::present_all(const std::string &k) const
{
    return present(0, k) && present(1, k) && present(2, k);
}

double length_data::ln_T(std::size_t s, const std::string &k) const
{
    return cells[s].at(k).ln_T;
}

dataset dataset_of(const std::vector<plan_row> &plans, const std::vector<time_row> &times)
{
    std::map<std::uint64_t, length_data> by_n;
    std::map<std::uint64_t, std::set<std::string>> roles;
    std::map<std::uint64_t, std::map<int, std::string>> by_order;
    std::size_t unknown = 0; // B3m's and B4's rows with the key NA
    for (const plan_row &r : plans) {
        const std::string at = "length " + std::to_string(r.n) + ": ";
        class_index(r.cls);
        auto [it, fresh] = by_n.try_emplace(r.n);
        length_data &x = it->second;
        if (fresh) {
            x.n = r.n;
            x.cls = r.cls;
            x.key.fill("-");
        } else if (x.cls != r.cls) {
            refuse(at + "two classes");
        }
        if (!roles[r.n].insert(r.role).second) {
            refuse(at + r.role + " twice");
        }
        const std::optional<std::size_t> p = planner_index(r.role);
        const std::optional<int> a = audit_index(r.role);
        if (!p && !a) {
            refuse(at + "unknown role " + r.role);
        }
        if (r.key == "NA" && (r.role != kPlannerNames[b3m] && r.role != kPlannerNames[b4])) {
            refuse(at + r.role + " has the key NA, which only b3m and b4 may have");
        }
        unknown += r.key == "NA" ? 1 : 0;
        if (r.key == "-" || r.key == "NA") {
            if (r.order != -1 || !std::isnan(r.predicted)) {
                refuse(at + r.role + " has no plan but an order or a prediction");
            }
            continue; // no plan: a planner keeps "-", an audit plan leaves the sample
        }
        if (r.key == "twin" || r.key == "vdsp") {
            refuse(at + "a plan's key may not be " + r.key);
        }
        if (r.order < 0) {
            refuse(at + r.role + " has a plan but no order");
        }
        if (!std::isnan(r.predicted) && !(r.predicted > 0)) {
            refuse(at + r.role + ": a prediction that is not above 0");
        }
        const auto [o, new_key] = x.order.try_emplace(r.key, r.order);
        if (o->second != r.order) {
            refuse(at + "key " + r.key + " with two orders");
        }
        if (new_key) {
            const auto [b, new_order] = by_order[r.n].try_emplace(r.order, r.key);
            if (!new_order && b->second != r.key) {
                refuse(at + "two keys with order " + std::to_string(r.order));
            }
        }
        if (!std::isnan(r.predicted)) {
            const auto [q, new_pred] = x.predicted.try_emplace(r.key, r.predicted);
            if (!new_pred && q->second != r.predicted) {
                refuse(at + "key " + r.key + " with two predictions");
            }
        }
        if (p) {
            x.key[*p] = r.key;
        }
    }
    // The audit keys in role order: audit_00 first. The plans table may list roles in any order.
    for (auto &[n, x] : by_n) {
        std::vector<std::pair<int, std::string>> ranked;
        for (const plan_row &r : plans) {
            const std::optional<int> a = audit_index(r.role);
            if (r.n == n && a && r.key != "-") {
                ranked.emplace_back(*a, r.key);
            }
        }
        std::sort(ranked.begin(), ranked.end());
        x.audit.clear();
        for (const auto &[k, key] : ranked) {
            if (std::find(x.audit.begin(), x.audit.end(), key) == x.audit.end()) {
                x.audit.push_back(key);
            }
        }
    }

    if (unknown != 0 && unknown != 2 * by_n.size()) {
        refuse("b3m and b4 have the key NA at some lengths only");
    }

    dataset d;
    d.no_choices = unknown != 0;
    bool set_seen = false;
    std::set<std::tuple<std::uint64_t, int, std::string>> listed;
    for (const time_row &t : times) {
        const std::string at = "length " + std::to_string(t.n) + ": ";
        if (t.set != 'E' && t.set != 'T') {
            refuse(at + "a session outside E1 to E3 and T1 to T3");
        }
        if (set_seen && t.set != d.set) {
            refuse("sessions of both sets");
        }
        d.set = t.set;
        set_seen = true;
        if (t.session < 0 || t.session > 2) {
            refuse(at + "a session outside 1 to 3");
        }
        const auto it = by_n.find(t.n);
        if (it == by_n.end()) {
            refuse(at + "times but no plans");
        }
        length_data &x = it->second;
        if (t.key != "twin" && t.key != "vdsp" && x.order.count(t.key) == 0) {
            refuse(at + "times for key " + t.key + ", which it has no plan with");
        }
        const auto s = static_cast<std::size_t>(t.session);
        std::size_t na = 0;
        for (double v : t.t) {
            if (std::isnan(v)) {
                ++na;
            } else if (!(v > 0) || !std::isfinite(v)) {
                refuse(at + "a round time that is not above 0");
            }
        }
        if (na != 0 && na != kRounds) {
            refuse(at + "a cell with some rounds NA");
        }
        if (!listed.emplace(t.n, t.session, t.key).second) {
            refuse(at + t.key + " twice in " + session_name(t.set, s));
        }
        if (na == kRounds) {
            continue; // a missing cell: listed, not stored
        }
        cell c;
        c.t = t.t;
        std::array<double, kRounds> sorted = t.t;
        std::sort(sorted.begin(), sorted.end());
        c.ln_T = std::log(sorted[kRounds / 2]);
        x.cells[s][t.key] = c;
    }
    for (auto &[n, x] : by_n) {
        d.lengths.push_back(std::move(x));
    }
    return d;
}

// ---- G -----------------------------------------------------------------------------------------

std::string held_out_best(const length_data &d, std::size_t s)
{
    std::vector<std::string> cands;
    for (const std::string &k : d.key) {
        if (k != "-") {
            cands.push_back(k);
        }
    }
    cands.insert(cands.end(), d.audit.begin(), d.audit.end());
    std::string best;
    double best_score = 0;
    int best_order = 0;
    std::set<std::string> seen;
    for (const std::string &k : cands) {
        if (!seen.insert(k).second || !d.present_all(k)) {
            continue;
        }
        double sum = 0;
        for (std::size_t o = 0; o < kSets; ++o) {
            if (o != s) {
                sum += d.ln_T(o, k);
            }
        }
        const double score = sum / 2.0;
        const int order = d.order.at(k);
        if (best.empty() || score < best_score || (score == best_score && order < best_order)) {
            best = k;
            best_score = score;
            best_order = order;
        }
    }
    return best;
}

bool in_gap_set(const length_data &d, int fit)
{
    if (fit < 1 || fit > 3) {
        throw std::invalid_argument("analysis: fit " + std::to_string(fit));
    }
    const auto f = static_cast<std::size_t>(fit - 1);
    const std::string &x = d.key[b1fit_1 + f];
    const std::string &y = d.key[b2_1 + f];
    const std::string &z = d.key[b2_1];
    return d.present_all(x) && d.present_all(y) && d.present_all(z) && d.present_all("twin");
}

dataset without(dataset d, const std::vector<std::uint64_t> &lengths)
{
    std::erase_if(d.lengths, [&](const length_data &x) {
        return std::find(lengths.begin(), lengths.end(), x.n) != lengths.end();
    });
    return d;
}

double ratio(double a, double b)
{
    if (b > 0) {
        return a / b;
    }
    return a > 0 ? kInf : -kInf;
}

namespace {

struct gap_row {
    std::uint64_t n = 0;
    std::array<double, kSets> x{}; // ln T_s(B1′-fit_f) - ln T_s(B2_f)
    std::array<double, kSets> y{}; // ln T_s(B1′-fit_f) - ln T_s(best_N^(-s))
    double abar = 0;               // mean_s [ln T_s(twin) - ln T_s(B2_1)]
};

struct gap_sums {
    double num = 0, den = 0, abs_a = 0;
    std::array<double, kSets> num_s{}, den_s{};
};

gap_sums sums(const std::vector<const gap_row *> &rows)
{
    gap_sums g;
    for (const gap_row *r : rows) {
        g.num += mean3(r->x);
        g.den += mean3(r->y);
        g.abs_a += std::abs(r->abar);
        for (std::size_t s = 0; s < kSets; ++s) {
            g.num_s[s] += r->x[s];
            g.den_s[s] += r->y[s];
        }
    }
    return g;
}

} // namespace

gap_stats gap(const dataset &d, int fit, std::uint64_t seed, int replicates,
              const std::function<bool(const length_data &)> &keep)
{
    check_replicates(replicates);
    gap_stats st;
    st.fit = fit;
    const auto f = static_cast<std::size_t>(fit - 1);
    const std::vector<const length_data *> set = in_class_order(
        d, [&](const length_data &x) { return in_gap_set(x, fit) && (!keep || keep(x)); });
    std::vector<gap_row> rows;
    std::array<std::vector<const gap_row *>, kClasses.size()> by_class;
    rows.reserve(set.size());
    for (const length_data *x : set) {
        gap_row r;
        r.n = x->n;
        std::array<double, kSets> a{};
        for (std::size_t s = 0; s < kSets; ++s) {
            const double fit_lt = x->ln_T(s, x->key[b1fit_1 + f]);
            r.x[s] = fit_lt - x->ln_T(s, x->key[b2_1 + f]);
            r.y[s] = fit_lt - x->ln_T(s, held_out_best(*x, s));
            a[s] = x->ln_T(s, "twin") - x->ln_T(s, x->key[b2_1]);
        }
        r.abar = mean3(a);
        rows.push_back(r);
        ++st.per_class[x->cls];
    }
    st.lengths = rows.size();
    if (rows.empty()) {
        return st;
    }
    std::vector<const gap_row *> all;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        all.push_back(&rows[i]);
        by_class[class_index(set[i]->cls)].push_back(&rows[i]); // already ascending n
    }
    const auto count = static_cast<double>(rows.size());
    const gap_sums p = sums(all);
    st.num = p.num;
    st.den = p.den;
    st.G = ratio(p.num, p.den);
    st.guard = p.den / count - p.abs_a / count;
    for (std::size_t s = 0; s < kSets; ++s) {
        st.G_s[s] = ratio(p.num_s[s], p.den_s[s]);
    }

    ref::SplitMix64 rng(seed);
    std::vector<double> guard;
    std::array<std::vector<double>, kSets> g_s;
    std::vector<const gap_row *> sample;
    for (int rep = 0; rep < replicates; ++rep) {
        resample(rng, by_class, sample);
        const gap_sums b = sums(sample);
        st.replicates.push_back(ratio(b.num, b.den));
        guard.push_back(b.den / count - b.abs_a / count);
        for (std::size_t s = 0; s < kSets; ++s) {
            g_s[s].push_back(ratio(b.num_s[s], b.den_s[s]));
        }
    }
    std::vector<double> g = st.replicates;
    st.G_q = quantiles_of(g);
    st.guard_q = quantiles_of(guard);
    for (std::size_t s = 0; s < kSets; ++s) {
        st.G_s_q[s] = quantiles_of(g_s[s]);
    }
    st.reported = st.guard_q.lower > 0 && st.den > 0;
    return st;
}

confirmation confirm(const gap_stats &a, const gap_stats &b, const gap_stats &b_diff)
{
    confirmation c;
    c.verdict = a.reported;
    if (a.replicates.empty() || b_diff.replicates.empty()) {
        return c; // an empty 𝒩_G on either side: no interval, nothing confirmed
    }
    if (a.replicates.size() != b_diff.replicates.size()) {
        refuse("test-A and test-B have different replicate counts");
    }
    std::vector<double> diff;
    for (std::size_t i = 0; i < a.replicates.size(); ++i) {
        const double x = b_diff.replicates[i];
        const double y = a.replicates[i];
        diff.push_back(std::isinf(x) && std::isinf(y) && (x > 0) == (y > 0) ? 0.0 : x - y);
    }
    c.diff = quantiles_of(diff);
    c.confirmed = a.reported && b.reported && c.diff.two_lo <= 0 && 0 <= c.diff.two_hi;
    return c;
}

// ---- Descriptive outcomes ----------------------------------------------------------------------

double rank_value(std::vector<double> &v, unsigned q)
{
    if (v.empty()) {
        return kNaN;
    }
    std::sort(v.begin(), v.end());
    const std::size_t k = (q * v.size() + 99) / 100; // ⌈q·n/100⌉, at least 1 for q > 0
    return v[std::max<std::size_t>(k, 1) - 1];
}

std::vector<regret_stats> regrets(const dataset &d,
                                  const std::function<bool(const length_data &)> &keep)
{
    const std::vector<const length_data *> set = in_class_order(
        d, [&](const length_data &x) { return in_gap_set(x, 1) && (!keep || keep(x)); });
    std::vector<regret_stats> out;
    for (std::size_t p = 0; p <= kPlanners; ++p) {
        regret_stats st;
        st.planner = p < kPlanners ? std::string(kPlannerNames[p]) : "vdsp";
        double sum = 0;
        std::vector<double> R;
        for (const length_data *x : set) {
            const std::string key = p < kPlanners ? x->key[p] : "vdsp";
            if (!x->present_all(key)) {
                continue;
            }
            std::array<double, kSets> v{};
            for (std::size_t s = 0; s < kSets; ++s) {
                v[s] = x->ln_T(s, key) - x->ln_T(s, held_out_best(*x, s));
            }
            const double m = mean3(v);
            const double r = std::exp(m) - 1;
            sum += m;
            R.push_back(r);
            if (st.lengths == 0 || r > st.max || (r == st.max && x->n < st.max_n)) {
                st.max = r;
                st.max_n = x->n;
            }
            ++st.lengths;
        }
        if (st.lengths == 0) {
            st.geo = st.p95 = st.max = kNaN;
        } else {
            st.geo = std::exp(sum / static_cast<double>(st.lengths)) - 1;
            st.p95 = rank_value(R, 95);
        }
        out.push_back(st);
    }
    return out;
}

double tau_b(const std::vector<double> &x, const std::vector<double> &y)
{
    if (x.size() != y.size()) {
        refuse("tau_b of vectors of two lengths");
    }
    const std::size_t n = x.size();
    long long conc = 0, disc = 0, tie_x = 0, tie_y = 0;
    for (std::size_t i = 0; i < n; ++i) {
        for (std::size_t j = i + 1; j < n; ++j) {
            const double dx = x[i] - x[j];
            const double dy = y[i] - y[j];
            if (dx == 0 && dy == 0) {
                ++tie_x;
                ++tie_y;
            } else if (dx == 0) {
                ++tie_x;
            } else if (dy == 0) {
                ++tie_y;
            } else if ((dx > 0) == (dy > 0)) {
                ++conc;
            } else {
                ++disc;
            }
        }
    }
    const auto pairs = static_cast<long long>(n * (n - 1) / 2);
    const auto den = static_cast<double>(pairs - tie_x) * static_cast<double>(pairs - tie_y);
    if (n < 2 || !(den > 0)) {
        return kNaN;
    }
    return static_cast<double>(conc - disc) / std::sqrt(den);
}

tau_stats kendall(const dataset &d)
{
    tau_stats st;
    std::vector<double> tau, ref;
    for (const length_data *x :
         in_class_order(d, [](const length_data &l) { return in_gap_set(l, 1); })) {
        std::vector<std::string> plans;
        for (const std::string &k : x->audit) {
            if (x->predicted.count(k) != 0 && x->present_all(k)) {
                plans.push_back(k);
            }
        }
        std::vector<double> pred;
        std::array<std::vector<double>, kSets> lt;
        for (const std::string &k : plans) {
            pred.push_back(x->predicted.at(k));
            for (std::size_t s = 0; s < kSets; ++s) {
                lt[s].push_back(x->ln_T(s, k));
            }
        }
        const std::array<double, kSets> t{tau_b(pred, lt[0]), tau_b(pred, lt[1]),
                                          tau_b(pred, lt[2])};
        const std::array<double, kSets> r{tau_b(lt[0], lt[1]), tau_b(lt[0], lt[2]),
                                          tau_b(lt[1], lt[2])};
        if (std::isnan(mean3(t)) || std::isnan(mean3(r))) {
            ++st.skipped;
            continue;
        }
        tau.push_back(mean3(t));
        ref.push_back(mean3(r));
    }
    st.lengths = tau.size();
    st.median = rank_value(tau, 50);
    st.lo = rank_value(tau, 25);
    st.hi = rank_value(tau, 75);
    st.ref_median = rank_value(ref, 50);
    st.ref_lo = rank_value(ref, 25);
    st.ref_hi = rank_value(ref, 75);
    return st;
}

error_stats prediction_error(const dataset &d)
{
    std::vector<double> e;
    for (const length_data *x :
         in_class_order(d, [](const length_data &l) { return in_gap_set(l, 1); })) {
        std::vector<std::string> plans{x->key[b2_1]};
        for (const std::string &k : x->audit) {
            if (k != plans[0]) {
                plans.push_back(k);
            }
        }
        for (const std::string &k : plans) {
            const auto p = x->predicted.find(k);
            if (p == x->predicted.end() || !x->present_all(k)) {
                continue;
            }
            for (std::size_t s = 0; s < kSets; ++s) {
                e.push_back(std::abs(std::log(p->second) - x->ln_T(s, k)));
            }
        }
    }
    error_stats st;
    st.count = e.size();
    st.median = rank_value(e, 50);
    st.p95 = rank_value(e, 95);
    return st;
}

// ---- Planning time and break-even calls --------------------------------------------------------

namespace {

constexpr std::string_view kB4Own = "b4_own";
constexpr std::string_view kVdsp = "vdsp";

// The key of role's plan at x: B4's for b4_own, which is the same plan.
std::string key_of(const length_data &x, const std::string &role)
{
    if (role == kVdsp) {
        return role;
    }
    return x.key[*planner_index(role == kB4Own ? std::string(kPlannerNames[b4]) : role)];
}

// role's planning time at n, NaN when there is none.
double planning_ns(const planning_table &t, std::uint64_t n, const std::string &role,
                   planning_clock clock)
{
    const auto at_n = t.find(n);
    if (at_n == t.end()) {
        return kNaN;
    }
    const auto it = at_n->second.find(role);
    if (it == at_n->second.end()) {
        return kNaN;
    }
    const planning_row &r = it->second;
    return clock == planning_clock::measured     ? r.measured
           : clock == planning_clock::less_spins ? r.less_spins
                                                 : r.less_waits;
}

double mean_T(const length_data &x, const std::string &key)
{
    return std::exp(mean3({x.ln_T(0, key), x.ln_T(1, key), x.ln_T(2, key)}));
}

} // namespace

std::vector<planning_row> parse_planning(std::istream &in)
{
    std::vector<planning_row> out;
    for (const auto &[line, f] :
         table_rows(in, {"n", "class", "role", "sha256", "measured_ns", "spins", "less_spins_ns",
                         "wait_ms", "less_waits_ns", "note"})) {
        planning_row r;
        r.n = parse_n(f[0], line);
        r.role = f[2];
        r.sha256 = f[3];
        const auto ns = [&](std::size_t k) { return f[k] == "NA" ? kNaN : parse_real(f[k], line); };
        r.measured = ns(4);
        r.less_spins = ns(6);
        r.less_waits = ns(8);
        out.push_back(r);
    }
    return out;
}

planning_table planning_of(const std::vector<planning_row> &rows, const dataset &d)
{
    planning_table out;
    for (const planning_row &r : rows) {
        const std::string at = "planning time of " + r.role + " at n " + std::to_string(r.n);
        if (r.role != kVdsp && r.role != kB4Own && !planner_index(r.role)) {
            refuse(at + ": no such planner");
        }
        if (std::isnan(r.measured) != std::isnan(r.less_spins) ||
            std::isnan(r.measured) != std::isnan(r.less_waits) || r.measured <= 0 ||
            r.less_spins <= 0 || r.less_waits <= 0) {
            refuse(at + ": not a time above 0");
        }
        const auto x = std::find_if(d.lengths.begin(), d.lengths.end(),
                                    [&](const length_data &l) { return l.n == r.n; });
        if (x != d.lengths.end() && r.role != kVdsp && r.sha256 != "-") {
            const std::string key = key_of(*x, r.role);
            if (key != "-" && key != r.sha256) {
                refuse(at + ": its plan is not the one timed");
            }
        }
        if (!out[r.n].emplace(r.role, r).second) {
            refuse(at + " is given twice");
        }
    }
    return out;
}

double break_even(double c_x, double t_x, double c_y, double t_y)
{
    if (c_x <= c_y) {
        return t_x <= t_y ? 0 : kInf;
    }
    return t_x < t_y ? std::ceil((c_x - c_y) / (t_y - t_x)) : kInf;
}

std::vector<planning_stats> planning_times(const dataset &d, const planning_table &t,
                                           planning_clock clock)
{
    const std::vector<const length_data *> set =
        in_class_order(d, [](const length_data &x) { return in_gap_set(x, 1); });
    std::vector<std::string> roles(kPlannerNames.begin(), kPlannerNames.end());
    roles.emplace_back(kB4Own);
    roles.emplace_back(kVdsp);
    std::vector<planning_stats> out;
    for (const std::string &role : roles) {
        std::vector<double> v;
        for (const length_data *x : set) {
            const double ns = planning_ns(t, x->n, role, clock);
            if (x->present_all(key_of(*x, role)) && !std::isnan(ns)) {
                v.push_back(ns);
            }
        }
        out.push_back({role, v.size(), rank_value(v, 50), rank_value(v, 25), rank_value(v, 75),
                       rank_value(v, 95)});
    }
    return out;
}

break_even_stats break_even_of(const dataset &d, const planning_table &t, const std::string &x,
                               const std::string &y, planning_clock clock, bool differing_only)
{
    break_even_stats st;
    st.x = x;
    st.y = y;
    std::vector<double> k;
    for (const length_data &l : d.lengths) {
        const std::string kx = key_of(l, x), ky = key_of(l, y);
        if (!in_gap_set(l, 1) || !l.present_all(kx) || !l.present_all(ky)) {
            continue;
        }
        if (differing_only && kx == ky) {
            continue;
        }
        const double cx = planning_ns(t, l.n, x, clock), cy = planning_ns(t, l.n, y, clock);
        if (std::isnan(cx) || std::isnan(cy)) {
            ++st.no_time;
            continue;
        }
        k.push_back(break_even(cx, mean_T(l, kx), cy, mean_T(l, ky)));
        ++(std::isinf(k.back()) ? st.never : k.back() == 0 ? st.zero : st.finite);
    }
    st.lengths = k.size();
    st.median = rank_value(k, 50);
    st.lo = rank_value(k, 25);
    st.hi = rank_value(k, 75);
    st.p95 = rank_value(k, 95);
    return st;
}

// ---- Per-length claims -------------------------------------------------------------------------

double sign_test_p(int pos, int neg)
{
    if (pos < 0 || neg < 0 || pos + neg > 62) {
        refuse("a sign test of more than 62 differences");
    }
    const int m = pos + neg;
    if (m == 0) {
        return 1.0;
    }
    const int k = std::min(pos, neg);
    std::uint64_t c = 1; // C(m, i)
    std::uint64_t sum = 0;
    for (int i = 0; i <= k; ++i) {
        sum += c;
        c = c * static_cast<std::uint64_t>(m - i) / static_cast<std::uint64_t>(i + 1);
    }
    return std::min(1.0, std::ldexp(static_cast<double>(sum), 1 - m));
}

double fire_probability(int m, double alpha)
{
    if (m < 0 || m > 62) {
        refuse("a sign test of more than 62 differences");
    }
    std::uint64_t c = 1;
    std::uint64_t sum = 0;
    for (int k = 0; k <= m; ++k) {
        if (sign_test_p(k, m - k) < alpha) {
            sum += c;
        }
        c = c * static_cast<std::uint64_t>(m - k) / static_cast<std::uint64_t>(k + 1);
    }
    return std::ldexp(static_cast<double>(sum), -m);
}

std::vector<double> holm(const std::vector<double> &p)
{
    std::vector<std::size_t> idx(p.size());
    std::iota(idx.begin(), idx.end(), std::size_t{0});
    std::stable_sort(idx.begin(), idx.end(),
                     [&](std::size_t a, std::size_t b) { return p[a] < p[b]; });
    std::vector<double> out(p.size());
    double run = 0;
    for (std::size_t i = 0; i < idx.size(); ++i) {
        const double v = std::min(1.0, static_cast<double>(p.size() - i) * p[idx[i]]);
        run = std::max(run, v);
        out[idx[i]] = run;
    }
    return out;
}

double binomial_tail(int n, double p, int x)
{
    if (n < 0 || !(p >= 0 && p <= 1)) {
        refuse("a binomial with n < 0 or p outside [0, 1]");
    }
    if (x <= 0) {
        return 1.0;
    }
    if (x > n) {
        return 0.0;
    }
    if (p == 0) {
        return 0.0;
    }
    if (p == 1) {
        return 1.0;
    }
    double pmf = std::pow(1 - p, n); // P(X = 0)
    double tail = 0;
    for (int k = 0; k <= n; ++k) {
        if (k >= x) {
            tail += pmf;
        }
        pmf = pmf * static_cast<double>(n - k) / static_cast<double>(k + 1) * (p / (1 - p));
    }
    return std::min(1.0, tail);
}

int size_band(std::uint64_t n)
{
    if (n < 8 || n > (1u << 20)) {
        throw std::invalid_argument("analysis: " + std::to_string(n) + " is outside every band");
    }
    return n < (1u << 8) ? 0 : n < (1u << 12) ? 1 : n < (1u << 16) ? 2 : 3;
}

namespace {

// d_{N,s,r} = ln t_r(x) - ln t_r(y) over the rounds, both cells present.
std::array<double, kRounds> differences(const length_data &l, std::size_t s, const std::string &x,
                                        const std::string &y)
{
    std::array<double, kRounds> d{};
    const cell &a = l.cells[s].at(x);
    const cell &b = l.cells[s].at(y);
    for (std::size_t r = 0; r < kRounds; ++r) {
        d[r] = std::log(a.t[r]) - std::log(b.t[r]);
    }
    return d;
}

std::pair<int, int> signs(const std::array<double, kRounds> &d)
{
    int pos = 0, neg = 0;
    for (double v : d) {
        pos += v > 0 ? 1 : 0;
        neg += v < 0 ? 1 : 0;
    }
    return {pos, neg};
}

} // namespace

std::array<band_check, kBands> calibrate(const dataset &d)
{
    std::array<band_check, kBands> out;
    std::array<double, kBands> p0_sum{};
    for (const length_data &l : d.lengths) {
        const std::string &y = l.key[b2_1];
        for (std::size_t s = 0; s < kSets; ++s) {
            if (!l.present(s, y) || !l.present(s, "twin")) {
                continue;
            }
            const auto [pos, neg] = signs(differences(l, s, "twin", y));
            const auto b = static_cast<std::size_t>(size_band(l.n));
            ++out[b].pairs;
            out[b].fired += sign_test_p(pos, neg) < kAlpha ? 1 : 0;
            p0_sum[b] += fire_probability(pos + neg);
        }
    }
    for (std::size_t b = 0; b < kBands; ++b) {
        band_check &c = out[b];
        c.p0 = c.pairs == 0 ? 0.0 : p0_sum[b] / static_cast<double>(c.pairs);
        c.tail = binomial_tail(static_cast<int>(c.pairs), c.p0, static_cast<int>(c.fired));
        c.claims = c.tail > kAlpha;
    }
    return out;
}

std::vector<claim_row> claims(const dataset &d, const std::string &x,
                              const std::array<band_check, kBands> &cal)
{
    const std::optional<std::size_t> xp = planner_index(x);
    if (!xp && x != "vdsp") {
        refuse("no planner " + x);
    }
    std::vector<claim_row> rows;
    for (const length_data &l : d.lengths) {
        const std::string xk = xp ? l.key[*xp] : "vdsp";
        const std::string &yk = l.key[b2_1];
        if (!l.present_all(xk) || !l.present_all(yk)) {
            continue;
        }
        claim_row c;
        c.n = l.n;
        for (std::size_t s = 0; s < kSets; ++s) {
            const std::array<double, kRounds> dr = differences(l, s, xk, yk);
            const auto [pos, neg] = signs(dr);
            c.p[s] = sign_test_p(pos, neg);
            std::vector<double> v(dr.begin(), dr.end());
            c.median[s] = rank_value(v, 50);
        }
        c.allowed = cal[static_cast<std::size_t>(size_band(l.n))].claims;
        rows.push_back(c);
    }
    for (std::size_t s = 0; s < kSets; ++s) {
        std::vector<double> p;
        for (const claim_row &c : rows) {
            p.push_back(c.p[s]);
        }
        const std::vector<double> adj = holm(p);
        for (std::size_t i = 0; i < rows.size(); ++i) {
            rows[i].p_holm[s] = adj[i];
        }
    }
    for (claim_row &c : rows) {
        bool survive = true, up = true, down = true;
        for (std::size_t s = 0; s < kSets; ++s) {
            survive = survive && c.p_holm[s] <= kAlpha;
            up = up && c.median[s] > 0;
            down = down && c.median[s] < 0;
        }
        c.slower = !survive ? 0 : up ? 1 : down ? -1 : 0;
    }
    return rows;
}

// ---- Breakdowns --------------------------------------------------------------------------------

std::uint64_t largest_prime_factor(std::uint64_t n)
{
    if (n < 2) {
        return n;
    }
    std::uint64_t largest = 1;
    for (std::uint64_t p = 2; p * p <= n; ++p) {
        while (n % p == 0) {
            largest = p;
            n /= p;
        }
    }
    return n > 1 ? std::max(largest, n) : largest;
}

std::vector<group> breakdown_groups()
{
    std::vector<group> out;
    for (std::string_view c : kClasses) {
        const std::string cls(c);
        out.push_back({"class " + cls, [cls](const length_data &l) { return l.cls == cls; }});
    }
    for (std::string_view c : {"prime_smooth", "prime_rough", "large_pf"}) {
        const std::string cls(c);
        out.push_back({cls + " lpf<=64", [cls](const length_data &l) {
                           return l.cls == cls && largest_prime_factor(l.n) <= 64;
                       }});
        out.push_back({cls + " lpf>64", [cls](const length_data &l) {
                           return l.cls == cls && largest_prime_factor(l.n) > 64;
                       }});
    }
    out.push_back({"n>64", [](const length_data &l) { return l.n > 64; }});
    return out;
}

// ---- The report --------------------------------------------------------------------------------

namespace {

std::string num(double v)
{
    return std::isnan(v) ? std::string("NA") : g6(v);
}

void gap_lines(std::ostringstream &o, char set, const std::string &label, const gap_stats &g)
{
    o << "G\t" << label << "\tfit " << g.fit << "\t" << g.lengths;
    if (g.lengths == 0) {
        o << "\tno lengths\n";
        return;
    }
    o << "\t" << num(g.num) << "\t" << num(g.den) << "\t" << num(g.G) << "\t" << num(g.G_q.two_lo)
      << "\t" << num(g.G_q.two_hi) << "\t" << num(g.guard) << "\t" << num(g.guard_q.lower) << "\t"
      << (g.reported ? "reported" : "no gap to close") << "\n";
    for (std::size_t s = 0; s < kSets; ++s) {
        o << "G_session\t" << label << "\tfit " << g.fit << "\t" << session_name(set, s) << "\t"
          << num(g.G_s[s]) << "\t" << num(g.G_s_q[s].two_lo) << "\t" << num(g.G_s_q[s].two_hi)
          << "\n";
    }
}

// The lengths that are not in fit 1's N_G, with the reason and, as section 5 asks, r1 in each
// session that has both: ln T_s of B1'-fit_1 less that of B2_1.
void left_out_lines(std::ostringstream &o, const dataset &d)
{
    o << "# left_out\tn\tclass\treason\tr1 (3)\n";
    for (const length_data &l : d.lengths) {
        if (in_gap_set(l, 1)) {
            continue;
        }
        const std::string &x = l.key[b1fit_1], &y = l.key[b2_1];
        std::string why;
        for (const std::size_t p : {std::size_t{b1fit_1}, std::size_t{b2_1}}) {
            if (l.key[p] == "-") {
                why += (why.empty() ? "no plan: " : ", ") + std::string(kPlannerNames[p]);
            }
        }
        for (std::size_t s = 0; s < kSets && why.empty(); ++s) {
            if (!l.present(s, x) || !l.present(s, y) || !l.present(s, "twin")) {
                why = "missing in " + session_name(d.set, s);
            }
        }
        o << "left_out\t" << l.n << "\t" << l.cls << "\t" << why;
        for (std::size_t s = 0; s < kSets; ++s) {
            o << "\t"
              << (l.present(s, x) && l.present(s, y) ? num(l.ln_T(s, x) - l.ln_T(s, y)) : "NA");
        }
        o << "\n";
    }
}

const char *clock_name(planning_clock clock)
{
    return clock == planning_clock::measured     ? "measured"
           : clock == planning_clock::less_spins ? "less_spins"
                                                 : "less_waits";
}

// Order statistics of calls, never being +inf.
std::string calls(double v)
{
    return std::isinf(v) ? "never" : num(v);
}

} // namespace

std::string report(const dataset &d, int replicates, const dataset *test_a,
                   const planning_table *planning)
{
    std::ostringstream o;
    o << "set\t" << (d.set == 'T' ? "test-B (T1 to T3)" : "test-A (E1 to E3)") << "\t"
      << d.lengths.size() << " lengths\n";
    const std::string none =
        std::string("\tnot computed: ") + (d.set == 'T' ? "T0" : "E0") + " ended early\n";
    if (d.no_choices && planning != nullptr) {
        refuse("planning times are given, but the plans table says that E0 or T0 ended early");
    }
    o << "# G\tgroup\tfit\tlengths\tnum\tden\tG\tlo95\thi95\tguard\tguard_lower95\tverdict\n";
    std::array<gap_stats, 3> fits;
    for (int f = 1; f <= 3; ++f) {
        if (d.no_choices) {
            o << "G\tall\tfit " << f << none;
            continue;
        }
        fits[static_cast<std::size_t>(f - 1)] = gap(d, f, kBootstrapSeed, replicates);
        gap_lines(o, d.set, "all", fits[static_cast<std::size_t>(f - 1)]);
    }
    left_out_lines(o, d);
    if (test_a != nullptr && (d.no_choices || test_a->no_choices)) {
        o << "confirm_G\tnot computed: " << (d.no_choices ? "T0" : "E0") << " ended early\n";
    } else if (test_a != nullptr) {
        const gap_stats a = gap(*test_a, 1, kBootstrapSeed, replicates);
        const confirmation c = confirm(a, fits[0], gap(d, 1, kBootstrapSeedB, replicates));
        o << "confirm_G\t" << num(c.diff.two_lo) << "\t" << num(c.diff.two_hi) << "\t"
          << (!c.verdict    ? "no verdict"
              : c.confirmed ? "confirmed"
                            : "not confirmed")
          << "\n";
    }

    o << "# regret\tplanner\tlengths\tgeo_mean\tp95\tmax\tmax_n\n";
    if (d.no_choices) {
        o << "regret" << none;
    }
    for (const regret_stats &r : d.no_choices ? std::vector<regret_stats>{} : regrets(d)) {
        o << "regret\t" << r.planner << "\t" << r.lengths << "\t" << num(r.geo) << "\t"
          << num(r.p95) << "\t" << num(r.max) << "\t" << r.max_n << "\n";
    }
    const tau_stats t = kendall(d);
    o << "tau_b\t" << t.lengths << " lengths\t" << t.skipped << " skipped\tmedian " << num(t.median)
      << "\tIQR " << num(t.lo) << " " << num(t.hi) << "\treference median " << num(t.ref_median)
      << "\tIQR " << num(t.ref_lo) << " " << num(t.ref_hi) << "\n";
    const error_stats e = prediction_error(d);
    o << "prediction_error\t" << e.count << "\tmedian " << num(e.median) << "\tp95 " << num(e.p95)
      << "\n";

    if (planning == nullptr) {
        const std::string why = d.no_choices ? none : "\tnot computed: no planning table\n";
        o << "planning" << why << "break_even" << why;
    } else {
        o << "# planning\tclock\tplanner\tlengths\tmedian_ns\tIQR\t\tp95\n";
        for (const planning_clock clock : kPlanningClocks) {
            for (const planning_stats &p : planning_times(d, *planning, clock)) {
                o << "planning\t" << clock_name(clock) << "\t" << p.planner << "\t" << p.lengths
                  << "\t" << num(p.median) << "\t" << num(p.lo) << "\t" << num(p.hi) << "\t"
                  << num(p.p95) << "\n";
            }
        }
        o << "# break_even\tclock\tpair\tplans\tlengths\tzero\tfinite\tnever\tno_time\tmedian"
             "\tIQR\t\tp95\n";
        for (const planning_clock clock : kPlanningClocks) {
            for (const auto &[x, y] : kBreakEvenPairs) {
                for (const bool differ : {false, true}) {
                    const break_even_stats b =
                        break_even_of(d, *planning, std::string(x), std::string(y), clock, differ);
                    o << "break_even\t" << clock_name(clock) << "\t" << x << " over " << y << "\t"
                      << (differ ? "differ" : "all") << "\t" << b.lengths << "\t" << b.zero << "\t"
                      << b.finite << "\t" << b.never << "\t" << b.no_time << "\t" << calls(b.median)
                      << "\t" << calls(b.lo) << "\t" << calls(b.hi) << "\t" << calls(b.p95) << "\n";
                }
            }
        }
    }

    const std::array<band_check, kBands> cal = calibrate(d);
    o << "# calibration\tband\tpairs\tfired\tp0\ttail\tclaims\n";
    for (std::size_t b = 0; b < kBands; ++b) {
        o << "calibration\t" << b << "\t" << cal[b].pairs << "\t" << cal[b].fired << "\t"
          << num(cal[b].p0) << "\t" << num(cal[b].tail) << "\t"
          << (cal[b].claims ? "allowed" : "withheld") << "\n";
    }
    o << "# claim\tpair\tn\tslower\tp_holm (3)\tmedian d (3)\n";
    for (std::string_view x : kClaimPairs) {
        if (d.no_choices && x == kPlannerNames[b3m]) {
            o << "claims\t" << x << " vs b2_1" << none;
            continue;
        }
        const std::vector<claim_row> rows = claims(d, std::string(x), cal);
        std::size_t made = 0;
        for (const claim_row &c : rows) {
            if (c.slower == 0) {
                continue;
            }
            o << "claim\t" << x << " vs b2_1\t" << c.n << "\t"
              << (!c.allowed     ? "withheld"
                  : c.slower > 0 ? std::string(x)
                                 : "b2_1");
            for (double p : c.p_holm) {
                o << "\t" << num(p);
            }
            for (double m : c.median) {
                o << "\t" << num(m);
            }
            o << "\n";
            made += c.allowed ? 1 : 0;
        }
        o << "claims\t" << x << " vs b2_1\tfamily " << rows.size() << "\tmade " << made << "\n";
    }

    for (const group &g : breakdown_groups()) {
        if (d.no_choices) {
            o << "G\t" << g.name << "\tfit 1" << none << "regret\t" << g.name << none;
            continue;
        }
        gap_lines(o, d.set, g.name, gap(d, 1, kBootstrapSeed, replicates, g.keep));
        for (const regret_stats &r : regrets(d, g.keep)) {
            o << "regret\t" << g.name << "\t" << r.planner << "\t" << r.lengths << "\t"
              << num(r.geo) << "\t" << num(r.p95) << "\t" << num(r.max) << "\n";
        }
    }
    return o.str();
}

} // namespace fcp::analysis::outcomes
