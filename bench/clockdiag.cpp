// fcp_clockdiag's logic and runners (bench/clockdiag.hpp). Nothing here reads a clock or the
// system directly: every timing, spin, sleep, clock read, CPU sample and energy read goes through
// the injected env.
#include "clockdiag.hpp"

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <stdexcept>
#include <tuple>

namespace fcp::bench::clockdiag {

namespace {

// The median, NaN when empty (bench::median returns 0 there).
double med(std::vector<double> v)
{
    v.erase(std::remove_if(v.begin(), v.end(), [](double x) { return std::isnan(x); }), v.end());
    return v.empty() ? kNaN : median(std::move(v));
}

std::string u64s(std::uint64_t v)
{
    return std::to_string(v);
}

} // namespace

std::string fmt(double v, int decimals)
{
    if (std::isnan(v)) {
        return "NA";
    }
    if (std::isinf(v)) {
        return v > 0 ? "inf" : "-inf";
    }
    char buf[64];
    if (decimals < 0) {
        std::snprintf(buf, sizeof buf, "%.6g", v);
    } else {
        std::snprintf(buf, sizeof buf, "%.*f", decimals, v);
    }
    return buf;
}

// ---- Names, the compiled-in lengths and the configurations ------------------------------------

const length_info *find_length(std::uint64_t n)
{
    for (const auto &l : kLengths) {
        if (l.n == n) {
            return &l;
        }
    }
    return nullptr;
}

const char *name(pause_kind k)
{
    switch (k) {
    case pause_kind::none:
        return "none";
    case pause_kind::spin:
        return "spin";
    case pause_kind::sleep:
        return "sleep";
    case pause_kind::spin_sliced:
        return "sliced";
    }
    return "?";
}

const char *name(placement p)
{
    switch (p) {
    case placement::none:
        return "none";
    case placement::before_make:
        return "make";
    case placement::before_timed:
        return "timed";
    }
    return "?";
}

const char *name(pre_state s)
{
    switch (s) {
    case pre_state::low:
        return "low";
    case pre_state::mid:
        return "mid";
    case pre_state::high:
        return "high";
    case pre_state::offp:
        return "offp";
    }
    return "?";
}

const char *name(trace_part p)
{
    switch (p) {
    case trace_part::null_pre:
        return "null_pre";
    case trace_part::tail:
        return "tail";
    case trace_part::pause:
        return "pause";
    case trace_part::slice:
        return "slice";
    case trace_part::trace:
        return "trace";
    case trace_part::null_post:
        return "null_post";
    }
    return "?";
}

namespace {

const char *split_name(split s)
{
    switch (s) {
    case split::unlisted:
        return "unlisted";
    case split::train:
        return "train";
    case split::test_a:
        return "testA";
    case split::test_b:
        return "testB";
    case split::stress:
        return "stress";
    }
    return "?";
}

constexpr std::array<double, 10> kSpinGrid{0, 2, 5, 10, 20, 50, 100, 200, 500, 1000};

trace_cell spin_cell(double ms, std::uint64_t n, int reps)
{
    return trace_cell{ms == 0 ? pause_kind::none : pause_kind::spin, ms, n, reps};
}

} // namespace

config default_config()
{
    config c;
    for (double ms : kSpinGrid) {
        c.spin_traces.push_back(spin_cell(ms, kSentinelN, 30));
    }
    for (double ms : kSpinGrid) {
        c.spin_traces.push_back(spin_cell(ms, 16384, 8));
    }
    for (std::uint64_t n : {std::uint64_t{663552}, std::uint64_t{1048576}}) {
        for (double ms : kSpinGrid) {
            const int reps = (ms == 0 || ms == 2 || ms == 5 || ms == 20) ? 6
                             : (ms == 10 || ms == 50)                    ? 12
                                                                         : 18;
            c.spin_traces.push_back(spin_cell(ms, n, reps));
        }
    }
    for (double ms : {10.0, 50.0, 200.0, 1000.0}) {
        c.sliced_traces.push_back(trace_cell{pause_kind::spin_sliced, ms, kSentinelN, 6});
    }
    for (std::uint64_t n : {kSentinelN, std::uint64_t{1048576}}) {
        for (double ms : {2.0, 10.0, 50.0, 200.0, 1000.0}) {
            c.sleep_traces.push_back(trace_cell{pause_kind::sleep, ms, n, 8});
        }
    }
    for (double ms : {0.0, 10.0, 200.0, 1000.0}) {
        c.anchor_traces.push_back(spin_cell(ms, kSentinelN, 8));
    }
    for (double ms : {0.0, 200.0, 1000.0}) {
        c.anchor_traces.push_back(spin_cell(ms, 1048576, 4));
    }
    const std::vector<std::uint64_t> eight{64, 168, 256, 2016, 16384, 54880, 663552, 1048576};
    c.conds = {
        cond_spec{"control", placement::none, pause_kind::none, 0, eight},
        cond_spec{"p10_make", placement::before_make, pause_kind::spin, 10, eight},
        cond_spec{"p10_timed", placement::before_timed, pause_kind::spin, 10, eight},
        cond_spec{"p100_make", placement::before_make, pause_kind::spin, 100, eight},
        cond_spec{"p100_timed", placement::before_timed, pause_kind::spin, 100, eight},
        cond_spec{"p1000_timed",
                  placement::before_timed,
                  pause_kind::spin,
                  1000,
                  {64, 2016, 54880, 1048576}},
    };
    return c;
}

config smoke_config()
{
    config c;
    c.mode = run_mode::smoke;
    c.session.load_window_s = 0.1;
    c.session.round_pause_s = 0.1;
    c.spin_traces = {spin_cell(0, kSentinelN, 1), spin_cell(2, kSentinelN, 1),
                     spin_cell(10, kSentinelN, 1), spin_cell(0, 1048576, 1),
                     spin_cell(10, 1048576, 1)};
    c.sliced_traces = {trace_cell{pause_kind::spin_sliced, 10, kSentinelN, 1}};
    c.sleep_traces = {trace_cell{pause_kind::sleep, 2, kSentinelN, 1}};
    c.anchor_traces = {spin_cell(0, kSentinelN, 1)};
    const std::vector<std::uint64_t> two{64, 663552};
    c.conds = {
        cond_spec{"control", placement::none, pause_kind::none, 0, two},
        cond_spec{"p10_make", placement::before_make, pause_kind::spin, 10, two},
        cond_spec{"p10_timed", placement::before_timed, pause_kind::spin, 10, two},
    };
    c.subunit_rounds = {3};
    c.ref_batches = 5;
    c.cond_min_ms = 8;
    c.cond_step_ms = 4;
    c.cond_max_ms = 24;
    c.horizon_work_ms = 16;
    c.ref_warm_s = 0.1;
    c.probe_warm_s = 0.1;
    c.reset_warm_s = 0.05;
    c.reset_step_s = 0.05;
    c.reset_max_s = 0.2;
    c.guard_s = 9;
    return c;
}

std::vector<std::uint64_t> timed_lengths(const config &cfg)
{
    std::set<std::uint64_t> s{kSentinelN};
    for (const auto *cells :
         {&cfg.spin_traces, &cfg.sliced_traces, &cfg.sleep_traces, &cfg.anchor_traces}) {
        for (const auto &c : *cells) {
            s.insert(c.n);
        }
    }
    for (const auto &c : cfg.conds) {
        s.insert(c.lengths.begin(), c.lengths.end());
    }
    return {s.begin(), s.end()};
}

// ---- Length policy, registry ------------------------------------------------------------------

train_check check_train_only(const length_table &table, const std::vector<std::uint64_t> &ns)
{
    train_check out;
    if (!table.ok()) {
        out.why = "the lengths table did not parse, so every length is refused";
        return out;
    }
    if (ns.empty()) {
        out.why = "no lengths to time";
        return out;
    }
    for (std::uint64_t n : ns) {
        const split s = table.of(n);
        if (s != split::train) {
            out.why = "length " + u64s(n) + " is " + split_name(s) +
                      ", and this tool times train lengths only";
            return out;
        }
    }
    out.ok = true;
    out.lengths = ns;
    return out;
}

train_check startup_check(const length_table &table, const config &cfg)
{
    return check_train_only(table, timed_lengths(cfg));
}

registry::registry(const train_check &tc, const std::function<factory(std::uint64_t)> &make_factory)
{
    if (!tc.ok || tc.lengths.empty()) {
        throw std::logic_error("clockdiag: a registry needs an approved length list");
    }
    ns_ = tc.lengths;
    for (std::uint64_t n : ns_) {
        f_.push_back(make_factory(n));
    }
}

const factory &registry::get(std::uint64_t n) const
{
    for (std::size_t i = 0; i < ns_.size(); ++i) {
        if (ns_[i] == n) {
            return f_[i];
        }
    }
    throw std::logic_error("clockdiag: length " + u64s(n) + " is not approved");
}

// ---- Startup ----------------------------------------------------------------------------------

bool gate_ok(run_mode mode, const std::vector<check> &checks)
{
    if (mode == run_mode::full) {
        return !checks.empty() &&
               std::all_of(checks.begin(), checks.end(), [](const check &c) { return c.ok; });
    }
    auto passed = [&](const char *nm) {
        return std::any_of(checks.begin(), checks.end(),
                           [&](const check &c) { return c.name == nm && c.ok; });
    };
    return passed("bench_lock") && passed("no_fuzz_processes");
}

bool out_dir_ok(run_mode mode, const std::string &path, std::string *why)
{
    auto refuse = [&](const std::string &w) {
        if (why != nullptr) {
            *why = w;
        }
        return false;
    };
    if (path.empty()) {
        return refuse("no output directory given");
    }
    std::vector<std::string> comps;
    std::size_t pos = 0;
    while (pos <= path.size()) {
        const std::size_t slash = path.find('/', pos);
        const std::string c =
            path.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
        if (c == "..") {
            return refuse("a '..' component");
        }
        if (!c.empty() && c != ".") {
            comps.push_back(c);
        }
        if (slash == std::string::npos) {
            break;
        }
        pos = slash + 1;
    }
    for (std::size_t i = 0; i < comps.size(); ++i) {
        if (comps[i] != "results") {
            continue;
        }
        if (mode == run_mode::smoke) {
            return refuse("smoke output may not go under results/");
        }
        if (i + 1 < comps.size() && (comps[i + 1] == "raw" || comps[i + 1] == "prereg")) {
            return refuse("results/" + comps[i + 1] + " holds pre-registered data only");
        }
    }
    return true;
}

std::string redact_home(const std::string &text, const std::string &home)
{
    if (home.size() <= 1) {
        return text;
    }
    auto path_char = [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
               ch == '.' || ch == '_' || ch == '-';
    };
    std::string out;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t hit = text.find(home, pos);
        if (hit == std::string::npos) {
            out += text.substr(pos);
            break;
        }
        const std::size_t end = hit + home.size();
        out += text.substr(pos, hit - pos);
        if (end == text.size() || !path_char(text[end])) {
            out += '~';
        } else {
            out += home;
        }
        pos = end;
    }
    return out;
}

startup_result startup(const length_table &table, const config &cfg, const std::string &out,
                       const std::string &home, const startup_hooks &h)
{
    startup_result r;
    auto say = [&](const std::string &s) {
        if (h.say) {
            h.say(redact_home(s, home));
        }
    };
    r.tc = startup_check(table, cfg);
    if (!r.tc.ok) {
        say("fcp_clockdiag: refusing to start: " + r.tc.why);
        r.exit = 2;
        return r;
    }
    std::string why;
    if (!out_dir_ok(cfg.mode, out, &why)) {
        say("fcp_clockdiag: refusing --out " + out + ": " + why);
        r.exit = 2;
        return r;
    }
    if (!h.files_absent(why)) {
        say("fcp_clockdiag: " + why + " (results are never overwritten); nothing timed");
        r.exit = 1;
        return r;
    }
    r.checks = h.preflight();
    for (const auto &c : r.checks) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "preflight %s %-22s ", c.ok ? "ok  " : "FAIL",
                      c.name.c_str());
        say(buf + c.detail);
    }
    if (!gate_ok(cfg.mode, r.checks)) {
        say(cfg.mode == run_mode::smoke
                ? "fcp_clockdiag: smoke needs the bench lock and no fuzz processes; nothing timed"
                : "fcp_clockdiag: preflight failed; nothing timed");
        r.exit = 1;
        return r;
    }
    if (!h.qos()) {
        say("fcp_clockdiag: could not set QOS_CLASS_USER_INTERACTIVE");
        r.exit = 1;
        return r;
    }
    say("qos  user-interactive");
    return r;
}

// ---- Statistics -------------------------------------------------------------------------------

std::uint64_t segment_m(std::uint64_t m, double work_ms, double switch_ms, std::uint64_t mult)
{
    if (m <= 1) {
        return m;
    }
    if (work_ms < switch_ms) {
        return m;
    }
    if (mult != 0 && m > ~std::uint64_t{0} / mult) {
        return ~std::uint64_t{0};
    }
    return m * mult;
}

double slice_ms(double elapsed_ms, double remaining_ms, double fine_ms, double switch_ms,
                double coarse_ms)
{
    const double s = elapsed_ms < switch_ms ? fine_ms : coarse_ms;
    return std::min(s, remaining_ms);
}

int band(std::uint64_t n)
{
    return n < (1u << 8) ? 0 : n < (1u << 12) ? 1 : n < (1u << 16) ? 2 : 3;
}

int time_bin(double ms)
{
    if (!(ms >= 0)) {
        return -1;
    }
    for (std::size_t i = 0; i + 1 < kBinEdgesMs.size(); ++i) {
        if (ms < kBinEdgesMs[i + 1]) {
            return static_cast<int>(i);
        }
    }
    return static_cast<int>(kBinEdgesMs.size()) - 2;
}

bool within(double x, double r, double tol)
{
    return !(std::fabs(x - r) > tol * r);
}

bool sentinel_off(double x, double r, double tol)
{
    return std::fabs(x - r) > tol * r;
}

interval wilson(double k, double n)
{
    if (!(n > 0)) {
        return {};
    }
    const double z = kWilsonZ, z2 = z * z;
    const double p = k / n;
    const double den = 1 + z2 / n;
    const double centre = (p + z2 / (2 * n)) / den;
    const double half = z * std::sqrt(std::max(0.0, p * (1 - p) / n + z2 / (4 * n * n))) / den;
    return {std::max(0.0, centre - half), std::min(1.0, centre + half)};
}

share_stat cluster_share(const std::vector<int> &values, const std::vector<std::uint64_t> &clusters,
                         int reps, std::uint64_t seed, double fallback_deff)
{
    share_stat s;
    const std::size_t n = std::min(values.size(), clusters.size());
    s.n = static_cast<double>(n);
    if (n == 0) {
        return s;
    }
    std::map<std::uint64_t, std::pair<double, double>> agg; // cluster -> (sum, size)
    for (std::size_t i = 0; i < n; ++i) {
        const double v = values[i] != 0 ? 1.0 : 0.0;
        s.k += v;
        auto &a = agg[clusters[i]];
        a.first += v;
        a.second += 1;
    }
    s.p = s.k / s.n;
    s.naive = wilson(s.k, s.n);
    s.clusters = static_cast<int>(agg.size());
    std::vector<double> y, m;
    for (const auto &kv : agg) {
        y.push_back(kv.second.first);
        m.push_back(kv.second.second);
    }
    double deff = kNaN;
    if (s.clusters >= 2 && s.p > 0 && s.p < 1) {
        double ss = 0;
        for (std::size_t c = 0; c < y.size(); ++c) {
            ss += (y[c] - s.p * m[c]) * (y[c] - s.p * m[c]);
        }
        const double cl = static_cast<double>(s.clusters);
        const double var_cluster = cl / (cl - 1) * ss / (s.n * s.n);
        const double var_binomial = s.p * (1 - s.p) / s.n;
        deff = var_cluster / var_binomial;
    }
    if (!std::isfinite(deff)) {
        deff = std::isfinite(fallback_deff) ? std::max(1.0, fallback_deff) : 1.0;
        s.deff_pooled = true;
    }
    s.deff = deff;
    s.n_eff = std::min(s.n / std::max(deff, 1.0), static_cast<double>(s.clusters));
    s.eff = wilson(s.p * s.n_eff, s.n_eff);
    if (reps >= 40) {
        ref::SplitMix64 rng(seed);
        std::vector<double> boot;
        boot.reserve(static_cast<std::size_t>(reps));
        const std::uint64_t cl = y.size();
        for (int b = 0; b < reps; ++b) {
            double sy = 0, sm = 0;
            for (std::uint64_t j = 0; j < cl; ++j) {
                const std::size_t c = static_cast<std::size_t>(rng.below(cl));
                sy += y[c];
                sm += m[c];
            }
            boot.push_back(sy / sm);
        }
        std::sort(boot.begin(), boot.end());
        const std::size_t k = static_cast<std::size_t>(reps / 40);
        s.cluster = {boot[k - 1], boot[static_cast<std::size_t>(reps) - k]};
    }
    return s;
}

pre_state classify_pre(const std::vector<double> &ratios, const std::vector<bool> &offp,
                       double low_cut, double tol)
{
    if (ratios.size() < 2) {
        return pre_state::mid;
    }
    const std::size_t a = ratios.size() - 2, b = ratios.size() - 1;
    const bool off = (a < offp.size() && offp[a]) || (b < offp.size() && offp[b]);
    if (off) {
        return pre_state::offp;
    }
    if (ratios[a] < low_cut && ratios[b] < low_cut) {
        return pre_state::low;
    }
    if (within(ratios[a], 1.0, tol) && within(ratios[b], 1.0, tol)) {
        return pre_state::high;
    }
    return pre_state::mid;
}

std::ptrdiff_t onset2(const std::vector<bool> &outside)
{
    for (std::size_t i = 0; i + 1 < outside.size(); ++i) {
        if (outside[i] && outside[i + 1]) {
            return static_cast<std::ptrdiff_t>(i);
        }
    }
    return -1;
}

double high_ms_two_level(double T_ms, double fbar, double f_hi, double f_lo)
{
    if (std::isnan(T_ms) || std::isnan(fbar) || std::isnan(f_hi) || std::isnan(f_lo) ||
        !(f_hi > f_lo)) {
        return kNaN;
    }
    const double x = T_ms * (fbar - f_lo) / (f_hi - f_lo);
    return std::min(T_ms, std::max(0.0, x));
}

double log_ratio_of_medians(const std::vector<double> &twin, const std::vector<double> &plan)
{
    const double t = med(twin), p = med(plan);
    if (!(t > 0) || !(p > 0)) {
        return kNaN;
    }
    return std::log(t) - std::log(p);
}

double quantile_nr(std::vector<double> v, double q)
{
    v.erase(std::remove_if(v.begin(), v.end(), [](double x) { return std::isnan(x); }), v.end());
    if (v.empty() || std::isnan(q)) {
        return kNaN;
    }
    std::sort(v.begin(), v.end());
    const double rank = std::ceil(q * static_cast<double>(v.size()) - 1e-9);
    const double idx = std::min(std::max(rank - 1, 0.0), static_cast<double>(v.size() - 1));
    return v[static_cast<std::size_t>(idx)];
}

double added_seconds(double ms, std::uint64_t batches)
{
    return ms / 1000.0 * static_cast<double>(batches);
}

lag1_result lag1_shares(const std::vector<bool> &flags)
{
    lag1_result r;
    int hit_f = 0, hit_c = 0;
    for (std::size_t i = 1; i < flags.size(); ++i) {
        if (flags[i - 1]) {
            ++r.n_after_flag;
            hit_f += flags[i] ? 1 : 0;
        } else {
            ++r.n_after_clean;
            hit_c += flags[i] ? 1 : 0;
        }
    }
    if (r.n_after_flag > 0) {
        r.after_flag = static_cast<double>(hit_f) / r.n_after_flag;
    }
    if (r.n_after_clean > 0) {
        r.after_clean = static_cast<double>(hit_c) / r.n_after_clean;
    }
    return r;
}

double shortest_reliable(std::vector<pick_cell> cells, double min_share, double min_lo)
{
    std::sort(cells.begin(), cells.end(),
              [](const pick_cell &a, const pick_cell &b) { return a.ms < b.ms; });
    double best = kNaN;
    for (std::size_t i = cells.size(); i-- > 0;) {
        if (!(cells[i].p >= min_share) || !(cells[i].lo >= min_lo)) {
            break;
        }
        best = cells[i].ms;
    }
    return best;
}

namespace {

struct share_input {
    std::vector<int> v;
    std::vector<std::uint64_t> c;
};

// cluster_share over several cells of one table: cells whose own deff is undefined (a share of
// 0 or 1, or one cluster) use the median of the others' deff, never below 1.
std::vector<share_stat> table_shares(const std::vector<share_input> &cells, int reps,
                                     std::uint64_t seed)
{
    std::vector<share_stat> out;
    std::vector<double> deffs;
    for (const auto &c : cells) {
        const share_stat s = cluster_share(c.v, c.c, 0, seed, kNaN);
        if (!s.deff_pooled && std::isfinite(s.deff)) {
            deffs.push_back(s.deff);
        }
    }
    const double pooled = deffs.empty() ? 1.0 : std::max(1.0, med(deffs));
    for (std::size_t i = 0; i < cells.size(); ++i) {
        out.push_back(cluster_share(cells[i].v, cells[i].c, reps, seed ^ (i * kUnitMul), pooled));
    }
    return out;
}

} // namespace

std::vector<pick_cell> pick_cells(const std::vector<trial_row> &trials, std::uint64_t n,
                                  bool pre_low_only, double tol, int reps, std::uint64_t seed)
{
    std::map<double, share_input> by_ms;
    for (const auto &t : trials) {
        const bool kind_ok =
            (t.kind == pause_kind::none && t.pause_ms == 0) || t.kind == pause_kind::spin;
        if (t.phase != 1 || t.n != n || !kind_ok || std::isnan(t.first_ratio) ||
            (pre_low_only && t.pre != pre_state::low)) {
            continue;
        }
        auto &c = by_ms[t.pause_ms];
        c.v.push_back(within(t.first_ratio, 1.0, tol) ? 1 : 0);
        c.c.push_back(static_cast<std::uint64_t>(t.block + 1));
    }
    std::vector<share_input> cells;
    std::vector<double> ms;
    for (const auto &kv : by_ms) {
        ms.push_back(kv.first);
        cells.push_back(kv.second);
    }
    const std::vector<share_stat> st = table_shares(cells, reps, seed);
    std::vector<pick_cell> out;
    for (std::size_t i = 0; i < st.size(); ++i) {
        out.push_back(pick_cell{ms[i], st[i].p, st[i].eff.lo, st[i].n});
    }
    return out;
}

double void_b(const std::vector<logical_batch> &lbs)
{
    if (lbs.empty()) {
        return kNaN;
    }
    std::size_t bad = 0;
    for (const auto &lb : lbs) {
        bad += lb.accepted ? 0 : 1;
    }
    return static_cast<double>(bad) / static_cast<double>(lbs.size());
}

int replay_after_reruns(const logical_batch &lb, double tol, double as_run_tol)
{
    if (tol < as_run_tol - 1e-12) {
        return -1;
    }
    for (const auto &t : lb.tries) {
        const unsigned other = t.flags & kBatchFlags & ~unsigned{kFlagFrequency};
        if (other == 0 && within(t.f_ratio, 1.0, tol)) {
            return 0;
        }
    }
    return 1;
}

// ---- Schedule and estimate --------------------------------------------------------------------

std::uint64_t unit_seed(std::uint64_t seed, std::uint64_t id)
{
    return seed ^ kUnitSalt ^ (id * kUnitMul);
}

schedule build_schedule(const config &cfg)
{
    schedule s;
    std::uint64_t id = 0;
    auto add = [&](std::vector<unit> &list, unit u) {
        u.id = id++;
        u.rng_seed = unit_seed(cfg.seed, u.id);
        list.push_back(u);
    };
    auto refs = [&](std::vector<unit> &list, int phase) {
        for (std::size_t ci = 0; ci < cfg.conds.size(); ++ci) {
            const cond_spec &c = cfg.conds[ci];
            if (c.where == placement::none || c.kind == pause_kind::none) {
                continue;
            }
            unit u;
            u.type = unit_type::proc_ref;
            u.phase = phase;
            u.kind = c.kind;
            u.ms = c.ms;
            u.where = c.where;
            u.n = kSentinelN;
            u.cond = static_cast<int>(ci);
            add(list, u);
        }
    };
    auto traces = [&](std::vector<unit> &list, const std::vector<trace_cell> &cells, int phase) {
        for (const auto &cell : cells) {
            for (int r = 0; r < cell.reps; ++r) {
                unit u;
                u.type = unit_type::trace;
                u.phase = phase;
                u.kind =
                    cell.ms == 0 && cell.kind == pause_kind::spin ? pause_kind::none : cell.kind;
                u.ms = cell.ms;
                u.n = cell.n;
                u.rep = r;
                add(list, u);
            }
        }
    };
    s.std_open_id = id++;
    refs(s.refs_open, 0);
    traces(s.phase1, cfg.spin_traces, 1);
    traces(s.phase1, cfg.sliced_traces, 1);
    for (std::size_t ci = 0; ci < cfg.conds.size(); ++ci) {
        const cond_spec &c = cfg.conds[ci];
        for (std::uint64_t n : c.lengths) {
            for (std::size_t p = 0; p < cfg.subunit_rounds.size(); ++p) {
                unit u;
                u.type = unit_type::subunit;
                u.phase = 1;
                u.kind = c.kind;
                u.ms = c.ms;
                u.where = c.where;
                u.n = n;
                u.cond = static_cast<int>(ci);
                u.part = static_cast<int>(p);
                u.rounds = cfg.subunit_rounds[p];
                add(s.phase1, u);
            }
        }
    }
    s.std_close_id = id++;
    refs(s.refs_close, 3);
    traces(s.phase2, cfg.sleep_traces, 2);
    traces(s.phase2, cfg.anchor_traces, 2);
    ref::SplitMix64 rng(cfg.seed ^ kScheduleSalt);
    shuffle(s.refs_open, rng);
    shuffle(s.phase1, rng);
    shuffle(s.refs_close, rng);
    shuffle(s.phase2, rng);
    return s;
}

namespace {

// The time model's assumptions (estimate only; nothing is decided by them).
constexpr double kBatchRerunRate = 0.09;  // share of batches re-run once (the pause repeats)
constexpr double kContextSampleS = 0.02;  // one IOKit/notify/host context sample
constexpr double kMakeNsPerElement = 25;  // make(): blob load, allocations and input
constexpr double kMakeFixedS = 50e-6;     // make(): the fixed part
constexpr double kTrialOverheadS = 0.003; // counter reads, row bookkeeping

double call_s(std::uint64_t n)
{
    const length_info *l = find_length(n);
    return (l != nullptr ? l->call_ns : 12.0 * static_cast<double>(n)) * 1e-9;
}

std::uint64_t m_est(std::uint64_t n)
{
    const length_info *l = find_length(n);
    return l != nullptr ? l->m_r5 : 1;
}

double make_s(std::uint64_t n)
{
    return kMakeFixedS + kMakeNsPerElement * 1e-9 * static_cast<double>(n);
}

double build_s(std::uint64_t n)
{
    return make_s(n) + static_cast<double>(1 + m_est(n)) * call_s(n);
}

double round_rerun_rate(const cond_spec &c)
{
    if (c.kind == pause_kind::none || c.where == placement::none) {
        return 0.4; // A/A runs 3-5
    }
    return c.ms <= 10 ? 0.1 : c.ms <= 100 ? 0.05 : 0.03;
}

double pause_s(const unit &u)
{
    return u.kind == pause_kind::none ? 0.0 : u.ms / 1000.0;
}

} // namespace

double unit_estimate_s(const config &cfg, const unit &u)
{
    switch (u.type) {
    case unit_type::trace: {
        const double c = call_s(u.n);
        const double mc = static_cast<double>(std::max<std::uint64_t>(1, m_est(u.n))) * c;
        const double horizon = cfg.horizon_work_ms / 1000.0;
        const double trace = std::ceil(horizon / mc - 1e-9) * mc;
        double s = make_s(u.n) + c + cfg.cond_min_ms / 1000.0 + cfg.cond_step_ms / 1000.0 +
                   2.0 * cfg.tail_check * mc + pause_s(u) + trace + kTrialOverheadS;
        if (u.phase == 2) {
            s += cfg.reset_warm_s + 2 * cfg.reset_step_s + build_s(kSentinelN);
        }
        return s;
    }
    case unit_type::subunit: {
        const cond_spec &c = cfg.conds[static_cast<std::size_t>(u.cond)];
        const double p = pause_s(u);
        const double sentinel = p + build_s(kSentinelN);
        const double batch = p + build_s(u.n);
        const double round = (sentinel + 2 * batch) * (1 + kBatchRerunRate);
        const double rr = round_rerun_rate(c);
        return cfg.session.load_window_s +
               u.rounds * (round * (1 + rr) + rr * cfg.session.round_pause_s);
    }
    case unit_type::proc_ref:
        return cfg.ref_warm_s + cfg.ref_batches * (pause_s(u) + build_s(kSentinelN));
    }
    return 0;
}

estimate estimate_seconds(const config &cfg, const schedule &s)
{
    estimate e;
    const double std_ref = cfg.ref_warm_s + cfg.ref_batches * build_s(kSentinelN) + 0.01;
    double probes = 0;
    for (std::uint64_t n : timed_lengths(cfg)) {
        if (n != kSentinelN) {
            const double one = cfg.probe_warm_s + make_s(n) + call_s(n) +
                               2 * std::max(cfg.probe_min_ns * 1e-9, call_s(n));
            probes += one;
        }
    }
    auto sum = [&](const std::vector<unit> &list, int type) {
        double t = 0;
        for (const auto &u : list) {
            if (type < 0 || static_cast<int>(u.type) == type) {
                t += unit_estimate_s(cfg, u);
            }
        }
        return t;
    };
    const double r1 = sum(s.refs_open, -1);
    const double p1_traces = sum(s.phase1, static_cast<int>(unit_type::trace));
    const double p1_sub = sum(s.phase1, static_cast<int>(unit_type::subunit));
    const double r2 = std_ref + sum(s.refs_close, -1);
    const double p2 = sum(s.phase2, -1);
    double subunits = 0;
    for (const auto &u : s.phase1) {
        subunits += u.type == unit_type::subunit ? 1 : 0;
    }
    const double samples = 2 * subunits + (p1_traces + p2) / cfg.context_every_s + 3;
    e.breakdown = {{"setup_r0_probes", cfg.setup_s + std_ref + probes},
                   {"r1", r1},
                   {"phase1_traces", p1_traces},
                   {"phase1_subunits", p1_sub},
                   {"context", samples * kContextSampleS},
                   {"r2", r2},
                   {"phase2", p2}};
    for (const auto &kv : e.breakdown) {
        e.total_s += kv.second;
    }
    return e;
}

// ---- Helpers of the runners ------------------------------------------------------------------

namespace {

// Signed microseconds from a to b.
double us_between(const env &e, std::uint64_t a, std::uint64_t b)
{
    return b >= a ? e.to_ns(b - a) / 1e3 : -e.to_ns(a - b) / 1e3;
}

double ns_of(const env &e, const batch &b)
{
    return b.m == 0 ? kNaN : e.to_ns(b.ticks) / static_cast<double>(b.m);
}

bool off_p(const batch &b)
{
    return !b.counters_ok || b.pcycles != b.cycles;
}

double energy_delta(const energy_sample &a, const energy_sample &b, bool p = false)
{
    if (!a.ok || !b.ok) {
        return kNaN;
    }
    return p ? b.pnj - a.pnj : b.nj - a.nj;
}

// Cluster busy over [a, b] in cores: the P cluster less the bench thread, and the E cluster.
std::pair<double, double> cluster_busy(const cpu_sample &a, const cpu_sample &b,
                                       const std::string &map)
{
    if (!a.agg.ok || !b.agg.ok || map.empty() || a.busy.size() != map.size() ||
        b.busy.size() != map.size() || b.agg.ncpu == 0 || b.agg.total <= a.agg.total) {
        return {kNaN, kNaN};
    }
    double p = 0, e = 0;
    for (std::size_t i = 0; i < map.size(); ++i) {
        const double d = b.busy[i] >= a.busy[i] ? static_cast<double>(b.busy[i] - a.busy[i]) : 0.0;
        (map[i] == 'P' ? p : e) += d;
    }
    const double bench = b.agg.thread_ns >= a.agg.thread_ns
                             ? static_cast<double>(b.agg.thread_ns - a.agg.thread_ns) / 1e7
                             : 0.0;
    const double one_core = static_cast<double>(b.agg.total - a.agg.total) / b.agg.ncpu;
    return {std::max(0.0, p - bench) / one_core, e / one_core};
}

} // namespace

// ---- Batch builds -----------------------------------------------------------------------------

namespace {

bool has_pause(const pause_spec &p)
{
    return p.kind != pause_kind::none && p.where != placement::none && p.ms > 0;
}

void do_pause(const env &e, const pause_spec &p)
{
    switch (p.kind) {
    case pause_kind::none:
        return;
    case pause_kind::spin:
    case pause_kind::spin_sliced:
        e.spin(p.ms / 1000.0);
        return;
    case pause_kind::sleep:
        e.sleep(p.ms / 1000.0);
        return;
    }
}

// An instance whose one call is the pause, so a trace can wrap the pause in a timed batch.
struct pause_ctx {
    const env *e = nullptr;
    double s = 0;
    bool sleep = false;
};

void pause_run(void *ctx)
{
    const auto *p = static_cast<const pause_ctx *>(ctx);
    if (p->sleep) {
        p->e->sleep(p->s);
    } else {
        p->e->spin(p->s);
    }
}

instance pause_instance(pause_ctx &c)
{
    instance inst;
    inst.run = pause_run;
    inst.ctx = &c;
    return inst;
}

} // namespace

std::vector<step> batch_steps(placement p)
{
    switch (p) {
    case placement::none:
        return {step::make, step::untimed, step::timed, step::release};
    case placement::before_make:
        return {step::pause, step::make, step::untimed, step::timed, step::release};
    case placement::before_timed:
        return {step::make, step::untimed, step::pause, step::timed, step::release};
    }
    return {};
}

batch_record run_steps(const env &e, candidate &c, ref::SplitMix64 &rng, const pause_spec &p)
{
    batch_record r;
    r.pause = p;
    const bool paused = has_pause(p);
    const placement where = paused ? p.where : placement::none;
    instance inst;
    r.e0 = e.energy();
    r.t0 = e.now();
    for (step st : batch_steps(where)) {
        switch (st) {
        case step::pause:
            if (where == placement::before_timed) {
                r.t_ps = e.now();
            }
            do_pause(e, p);
            r.t_pe = e.now();
            break;
        case step::make:
            inst = c.make(rng);
            r.t_mk = e.now();
            break;
        case step::untimed:
            inst.run(inst.ctx); // the untimed call of the same candidate
            break;
        case step::timed:
            r.b = e.time(inst, c.m);
            break;
        case step::release:
            if (inst.release) {
                inst.release();
            }
            r.t_end = e.now();
            break;
        }
    }
    r.e1 = e.energy();
    const double call_us = ns_of(e, r.b) / 1e3;
    if (where == placement::before_make) {
        r.pause_actual_us = us_between(e, r.t0, r.t_pe);
        r.make_us = us_between(e, r.t_pe, r.t_mk);
        r.gap_est_us = r.make_us + call_us;
    } else if (where == placement::before_timed) {
        r.pause_actual_us = us_between(e, r.t_ps, r.t_pe);
        r.make_us = us_between(e, r.t0, r.t_mk);
        r.untimed_us = us_between(e, r.t_mk, r.t_ps);
        r.gap_est_us = 0;
    } else {
        r.make_us = us_between(e, r.t0, r.t_mk);
    }
    r.build_wall_us = us_between(e, r.t0, r.t_end);
    return r;
}

probe_result probe_m_recorded(const env &e, const instance &inst, double min_ns)
{
    probe_result r;
    for (std::uint64_t m = 1; m != 0; m <<= 1) {
        r.batches.push_back(e.time(inst, m));
        if (e.to_ns(r.batches.back().ticks) >= min_ns) {
            r.m = m;
            return r;
        }
    }
    return r;
}

ref_result run_proc_reference(const env &e, candidate &sentinel, ref::SplitMix64 &rng,
                              const pause_spec &p, const session_config &cfg, int count,
                              double warm_s)
{
    ref_result out;
    if (sentinel.m == 0 || count <= 0) {
        return out; // the sentinel's m comes from std_open
    }
    e.spin(warm_s);
    const reference none; // no reference frequency yet: flag 2 is not decided here
    std::vector<double> freq, ns, cyc;
    for (int i = 0; i < count; ++i) {
        bool accepted = false;
        for (int t = 0; t <= cfg.max_reruns && !accepted; ++t) {
            ref_batch rb;
            rb.rec = run_steps(e, sentinel, rng, p);
            rb.idx = i;
            rb.t = t;
            rb.flags = batch_flags(rb.rec.b, none, cfg.th);
            rb.accepted = accepted = rb.flags == 0;
            ++out.tries;
            if (accepted) {
                freq.push_back(rb.rec.b.frequency_hz);
                ns.push_back(ns_of(e, rb.rec.b));
                cyc.push_back(static_cast<double>(rb.rec.b.cycles) /
                              static_cast<double>(rb.rec.b.m));
                ++out.accepted;
            }
            out.batches.push_back(rb);
        }
        if (!accepted) {
            return out;
        }
    }
    out.ref.frequency_hz = med(freq);
    out.ref.sentinel_ns = med(ns);
    out.ref.sentinel_m = sentinel.m;
    out.cycles_per_call = med(cyc);
    out.ok = out.ref.frequency_hz > 0 && out.ref.sentinel_ns > 0;
    return out;
}

// ---- Procedure sub-units ----------------------------------------------------------------------

std::ptrdiff_t window_start(const std::vector<load_sample> &history, std::uint64_t t_end,
                            std::uint64_t t_round_start, double need_ns,
                            const std::function<double(std::uint64_t)> &to_ns)
{
    std::ptrdiff_t best = -1;
    for (std::size_t i = 0; i < history.size(); ++i) {
        const std::uint64_t t = history[i].t;
        if (t <= t_round_start && t <= t_end && to_ns(t_end - t) >= need_ns) {
            best = static_cast<std::ptrdiff_t>(i); // the latest that still gives a long window
        }
    }
    return best;
}

subunit_result run_proc_subunit(const env &e, std::vector<candidate> &cands, candidate &sentinel,
                                const reference &judge_ref, const reference &std_ref,
                                const session_config &cfg, ref::SplitMix64 &rng,
                                const subunit_spec &spec, std::uint64_t t_origin,
                                std::vector<proc_row> &proc_rows,
                                std::vector<round_row> &round_rows)
{
    subunit_result res;
    const energy_sample e_begin = e.energy();
    const std::uint64_t t_begin = e.now();
    std::vector<load_sample> history;
    {
        const std::uint64_t t = e.now();
        history.push_back({t, e.cpu().agg});
    }
    // The length opens with a spin of load_window_s, as run_length does, so every round has a
    // sample at least that old.
    e.spin(cfg.load_window_s);
    std::uint64_t last_end = 0;
    int logical = 0;
    auto base_row = [&](const candidate &c, int r, int rt, int bt, int lg,
                        const batch_record &rec) {
        proc_row row;
        row.unit = spec.unit;
        row.cond = spec.cond;
        row.where = has_pause(spec.pause) ? spec.pause.where : placement::none;
        row.pause_ms = has_pause(spec.pause) ? spec.pause.ms : 0.0;
        row.n = spec.n;
        row.band = band(spec.n);
        row.part = spec.part;
        row.round = r;
        row.round_try = rt;
        row.id = c.id;
        row.batch_try = bt;
        row.logical = lg;
        row.rec = rec;
        row.ns_per_call = ns_of(e, rec.b);
        row.t0_us = us_between(e, t_origin, rec.t0);
        row.since_prev_batch_us = last_end == 0 ? kNaN : us_between(e, last_end, rec.t0);
        row.f_ratio_ref = rec.b.frequency_hz / judge_ref.frequency_hz;
        row.f_ratio_std = rec.b.frequency_hz / std_ref.frequency_hz;
        row.flags_ref = batch_flags(rec.b, judge_ref, cfg.th);
        row.flags_std = batch_flags(rec.b, std_ref, cfg.th);
        last_end = rec.t_end;
        return row;
    };

    for (int r = 0; r < spec.rounds; ++r) {
        bool round_ok = false;
        for (int rt = 0; rt <= cfg.max_reruns && !round_ok; ++rt) {
            if (e.to_ns(e.now() - t_begin) * 1e-9 > spec.cap_s) {
                res.censored = true;
                break;
            }
            if (rt > 0) {
                ++res.round_reruns;
                // Spins, never sleeps, as run_length does.
                e.spin(cfg.round_pause_s);
            }
            const std::uint64_t t_start = e.now();
            const cpu_sample c_start = e.cpu();
            history.push_back({t_start, c_start.agg});
            const std::size_t first_row = proc_rows.size();
            unsigned round_flags = 0;
            std::string cause = "none";

            // The opening sentinel: its own batch flags are re-run like any batch; flag 6 is
            // judged only when it is batch-clean; if it stays flagged, the round carries flag 6.
            bool sentinel_ok = false;
            const int lg_s = logical++;
            for (int bt = 0; bt <= cfg.max_reruns && !sentinel_ok; ++bt) {
                const batch_record rec = run_steps(e, sentinel, rng, spec.pause);
                proc_row row = base_row(sentinel, r, rt, bt, lg_s, rec);
                ++res.batches;
                if (bt > 0) {
                    ++res.batch_reruns;
                }
                row.ns_ratio_ref = row.ns_per_call / judge_ref.sentinel_ns;
                row.ns_ratio_std = row.ns_per_call / std_ref.sentinel_ns;
                sentinel_ok = (row.flags_ref & kBatchFlags) == 0;
                row.f6_cause = "none";
                if (sentinel_ok &&
                    sentinel_off(row.ns_per_call, judge_ref.sentinel_ns, cfg.th.sentinel_tol)) {
                    row.flags_ref |= kFlagSentinel;
                    round_flags |= kFlagSentinel;
                    row.f6_cause = cause = "time";
                }
                if ((row.flags_std & kBatchFlags) == 0 &&
                    sentinel_off(row.ns_per_call, std_ref.sentinel_ns, cfg.th.sentinel_tol)) {
                    row.flags_std |= kFlagSentinel;
                }
                row.accepted = sentinel_ok;
                proc_rows.push_back(row);
            }
            if (!sentinel_ok) {
                round_flags |= kFlagSentinel;
                cause = "extra";
                proc_rows.back().f6_cause = "extra";
                ++res.flagged_after_reruns;
            }

            std::vector<std::size_t> order(cands.size());
            for (std::size_t i = 0; i < order.size(); ++i) {
                order[i] = i;
            }
            shuffle(order, rng);
            std::vector<double> got(cands.size(), kNaN);
            for (std::size_t k : order) {
                bool accepted = false;
                const int lg = logical++;
                for (int bt = 0; bt <= cfg.max_reruns && !accepted; ++bt) {
                    const batch_record rec = run_steps(e, cands[k], rng, spec.pause);
                    proc_row row = base_row(cands[k], r, rt, bt, lg, rec);
                    ++res.batches;
                    if (bt > 0) {
                        ++res.batch_reruns;
                    }
                    row.accepted = accepted = row.flags_ref == 0;
                    if (accepted) {
                        got[k] = row.ns_per_call;
                    }
                    proc_rows.push_back(row);
                }
                if (!accepted) {
                    ++res.flagged_after_reruns;
                }
            }
            res.logical_batches += 1 + static_cast<int>(cands.size());
            const std::uint64_t t_end = e.now();
            const cpu_sample c_end = e.cpu();
            const std::ptrdiff_t w =
                window_start(history, t_end, t_start, cfg.load_window_s * 1e9, e.to_ns);
            const double hl =
                w < 0 ? kInf : host_load(history[static_cast<std::size_t>(w)].c, c_end.agg);
            if (w < 0 || hl > cfg.th.max_host_load) {
                round_flags |= kFlagHostLoad;
            }
            history.push_back({t_end, c_end.agg});

            round_row rr;
            rr.unit = spec.unit;
            rr.cond = spec.cond;
            rr.n = spec.n;
            rr.part = spec.part;
            rr.round = r;
            rr.round_try = rt;
            rr.t_start_us = us_between(e, t_origin, t_start);
            rr.wall_us = us_between(e, t_start, t_end);
            rr.host_load = hl;
            rr.flag4 = (round_flags & kFlagHostLoad) != 0;
            rr.flag6 = (round_flags & kFlagSentinel) != 0;
            rr.f6_cause = rr.flag6 ? cause : "none";
            rr.round_ok = round_flags == 0;
            const auto busy = cluster_busy(c_start, c_end, e.cluster_map);
            rr.p_other_busy = busy.first;
            rr.e_busy = busy.second;
            round_rows.push_back(rr);
            if (round_flags != 0) {
                continue;
            }
            round_ok = true;
            ++res.rounds_done;
            for (std::size_t i = first_row; i < proc_rows.size(); ++i) {
                proc_rows[i].round_ok = true;
            }
            for (std::size_t k = 0; k < cands.size(); ++k) {
                if (std::isnan(got[k])) {
                    continue;
                }
                (cands[k].id == "twin" ? res.twin_ns : res.plan_ns).push_back(got[k]);
            }
        }
        if (res.censored) {
            break;
        }
        if (!round_ok) {
            res.abandoned = true;
            break;
        }
    }
    res.wall_s = e.to_ns(e.now() - t_begin) * 1e-9;
    res.energy_nj = energy_delta(e_begin, e.energy());
    return res;
}

// ---- Trace trials -----------------------------------------------------------------------------

trial_row run_trace_trial(const env &e, const factory &make, ref::SplitMix64 &rng,
                          const trial_spec &spec, double f_ref, const config &cfg,
                          std::uint64_t t_origin, std::vector<trace_row> &rows)
{
    trial_row tr;
    tr.unit = spec.unit;
    tr.phase = spec.phase;
    tr.kind = spec.kind;
    tr.pause_ms = spec.kind == pause_kind::none ? 0.0 : spec.ms;
    tr.n = spec.n;
    tr.rep = spec.rep;
    const std::uint64_t mp = std::max<std::uint64_t>(1, spec.m_probe);
    tr.m_probe = mp;
    const double tol = cfg.session.th.frequency_tol;

    struct pending {
        trace_row r;
        std::uint64_t t_s = 0, t_e = 0;
    };
    std::vector<pending> out;
    out.reserve(64);
    auto record = [&](trace_part part, int seg, std::uint64_t t_s, std::uint64_t t_e,
                      const batch &b) {
        pending p;
        p.r.unit = spec.unit;
        p.r.part = part;
        p.r.seg = seg;
        p.r.b = b;
        p.r.ns_per_call = ns_of(e, b);
        p.t_s = t_s;
        p.t_e = t_e;
        out.push_back(p);
    };

    const std::uint64_t t_trial = e.now();
    tr.t_start_us = us_between(e, t_origin, t_trial);

    // Make and one untimed call.
    const std::uint64_t ta = e.now();
    instance inst = make(rng);
    const std::uint64_t tb = e.now();
    inst.run(inst.ctx);
    const std::uint64_t tc = e.now();
    tr.make_us = us_between(e, ta, tb);
    tr.untimed_us = us_between(e, tb, tc);

    std::vector<double> nulls_pre, nulls_all, spans;
    auto null_brackets = [&](trace_part part, std::vector<double> &into) {
        for (int i = 0; i < cfg.nulls; ++i) {
            const std::uint64_t t_s = e.now();
            const batch b = e.time(inst, 0);
            const std::uint64_t t_e = e.now();
            record(part, i, t_s, t_e, b);
            into.push_back(static_cast<double>(b.cycles));
            nulls_all.push_back(static_cast<double>(b.cycles));
            if (b.frequency_hz > 0) {
                spans.push_back(static_cast<double>(b.cycles) / b.frequency_hz * 1e9);
            }
        }
    };
    null_brackets(trace_part::null_pre, nulls_pre);

    // Conditioning: unrecorded calls, then tail checks until the clock reads low.
    const energy_sample e_c0 = e.energy();
    const std::uint64_t t_c0 = e.now();
    auto cond_ms = [&] { return e.to_ns(e.now() - t_c0) / 1e6; };
    double target = cfg.cond_min_ms;
    std::vector<double> tail_ratio;
    std::vector<bool> tail_off;
    std::vector<double> tail_cpc;
    const int checks = std::max(1, cfg.tail_check);
    for (;;) {
        while (cond_ms() < target) {
            for (std::uint64_t k = 0; k < mp; ++k) {
                inst.run(inst.ctx);
            }
        }
        for (int j = 0; j < checks; ++j) {
            const std::uint64_t t_s = e.now();
            const batch b = e.time(inst, mp);
            const std::uint64_t t_e = e.now();
            record(trace_part::tail, static_cast<int>(tail_ratio.size()), t_s, t_e, b);
            tail_ratio.push_back(b.frequency_hz / f_ref);
            tail_off.push_back(off_p(b));
            tail_cpc.push_back(static_cast<double>(b.cycles) / static_cast<double>(mp));
        }
        bool low = true;
        for (std::size_t j = tail_ratio.size() - static_cast<std::size_t>(checks);
             j < tail_ratio.size(); ++j) {
            low = low && !tail_off[j] && tail_ratio[j] < kLowCut;
        }
        if (low) {
            break;
        }
        const double el = cond_ms();
        if (target >= cfg.cond_max_ms || el >= cfg.cond_max_ms) {
            tr.cond_capped = true;
            break;
        }
        target = std::min(el + cfg.cond_step_ms, cfg.cond_max_ms);
    }
    tr.cond_ms = cond_ms();
    tr.tail_rows = static_cast<int>(tail_ratio.size());
    tr.pre = classify_pre(tail_ratio, tail_off, kLowCut, tol);
    if (tail_ratio.size() >= 2) {
        tr.tail_ratio1 = tail_ratio[tail_ratio.size() - 2];
        tr.tail_ratio2 = tail_ratio.back();
        tr.tail_offp = tail_off[tail_off.size() - 2] || tail_off.back();
    }

    // Before the pause: energy and the per-CPU sample, then room for every row to come.
    const energy_sample e_pp = e.energy();
    const cpu_sample c_pp = e.cpu();
    {
        const double seg_ns =
            std::max(1.0, med(tail_cpc) / std::max(1.0, f_ref) * 1e9 * static_cast<double>(mp));
        const double fine = cfg.segment_switch_ms * 1e6 / seg_ns;
        const double coarse =
            cfg.horizon_work_ms * 1e6 /
            (seg_ns * static_cast<double>(std::max<std::uint64_t>(1, cfg.segment_mult)));
        const double est = std::min(65536.0, 2 * (fine + coarse) + 64 + 64);
        out.reserve(out.size() + static_cast<std::size_t>(std::isfinite(est) ? est : 4096));
    }
    pause_ctx pc{&e, tr.pause_ms / 1000.0, spec.kind == pause_kind::sleep};
    const instance pinst = pause_instance(pc);
    const std::uint64_t t_ps = e.now();
    double p_cycles = 0, p_csw = 0, p_ticks_ns = 0;
    bool p_off = false;
    switch (spec.kind) {
    case pause_kind::none:
        break;
    case pause_kind::spin:
    case pause_kind::sleep: {
        const batch b = e.time(pinst, 1);
        record(trace_part::pause, 0, t_ps, 0, b);
        p_cycles = static_cast<double>(b.cycles);
        p_csw = static_cast<double>(b.csw);
        p_ticks_ns = e.to_ns(b.ticks);
        p_off = off_p(b);
        break;
    }
    case pause_kind::spin_sliced: {
        double elapsed = 0;
        energy_sample prev = e_pp;
        int idx = 0;
        while (tr.pause_ms - elapsed > 1e-9) {
            const double s = slice_ms(elapsed, tr.pause_ms - elapsed, cfg.slice_fine_ms,
                                      cfg.slice_switch_ms, cfg.slice_coarse_ms);
            pc.s = s / 1000.0;
            const std::uint64_t t_s = e.now();
            const batch b = e.time(pinst, 1);
            const std::uint64_t t_e = e.now();
            const energy_sample en = e.energy();
            record(trace_part::slice, idx++, t_s, t_e, b);
            out.back().r.energy_nj = energy_delta(prev, en);
            prev = en;
            elapsed += s;
            p_cycles += static_cast<double>(b.cycles);
            p_csw += static_cast<double>(b.csw);
            p_ticks_ns += e.to_ns(b.ticks);
            p_off = p_off || off_p(b);
        }
        break;
    }
    }
    const std::uint64_t t_pe = e.now();
    if (spec.kind == pause_kind::spin || spec.kind == pause_kind::sleep) {
        out.back().t_e = t_pe;
    }
    tr.pause_actual_us = us_between(e, t_ps, t_pe);
    if (spec.kind != pause_kind::none) {
        tr.pause_cycles = p_cycles;
        tr.pause_csw = p_csw;
        tr.pause_frequency_hz = p_ticks_ns > 0 ? p_cycles / (p_ticks_ns * 1e-9) : kNaN;
        tr.pause_offp = p_off;
    }

    // The trace: back-to-back segments to the work horizon.
    double work_ns = 0;
    int seg = 0;
    energy_sample e4, e16;
    bool got4 = false, got16 = false;
    const std::size_t first_trace = out.size();
    while (work_ns < cfg.horizon_work_ms * 1e6 && seg < 1000000) {
        const std::uint64_t m =
            segment_m(mp, work_ns / 1e6, cfg.segment_switch_ms, cfg.segment_mult);
        const std::uint64_t t_s = e.now();
        const batch b = e.time(inst, m);
        const std::uint64_t t_e = e.now();
        record(trace_part::trace, seg, t_s, t_e, b);
        out.back().r.work_since_pause_us = work_ns / 1e3;
        const double add = e.to_ns(b.ticks);
        work_ns += add > 0 ? add : 1.0; // never loop forever on a zero-length batch
        ++seg;
        if (!got4 && work_ns >= 4e6) {
            e4 = e.energy();
            got4 = true;
        }
        if (!got16 && work_ns >= 16e6) {
            e16 = e.energy();
            got16 = true;
        }
    }
    const energy_sample e_end = e.energy();
    std::vector<double> nulls_post;
    null_brackets(trace_part::null_post, nulls_post);
    const cpu_sample c_post = e.cpu();
    if (inst.release) {
        inst.release();
    }

    // Derived values, outside every timed region.
    for (auto &p : out) {
        p.r.t_start_us = us_between(e, t_origin, p.t_s);
        p.r.since_pause_us = us_between(e, t_pe, p.t_s);
        p.r.wall_us = p.t_e != 0 ? us_between(e, p.t_s, p.t_e) : kNaN;
    }
    tr.null_cycles_pre = med(nulls_pre);
    tr.null_cycles_post = med(nulls_post);
    tr.null_span_ns = med(spans);
    const double null_med = med(nulls_all);
    tr.segments = seg;
    tr.trace_work_us = work_ns / 1e3;
    std::vector<bool> outside;
    for (std::size_t i = first_trace; i < out.size(); ++i) {
        outside.push_back(!within(out[i].r.b.frequency_hz, f_ref, tol));
    }
    if (seg > 0) {
        const pending &f0 = out[first_trace];
        tr.trace_wall_us = us_between(e, f0.t_s, out.back().t_e);
        tr.first_m = f0.r.b.m;
        tr.first_ratio = f0.r.b.frequency_hz / f_ref;
        const double m0 = static_cast<double>(f0.r.b.m);
        tr.first_cycles_per_call = static_cast<double>(f0.r.b.cycles) / m0;
        tr.first_cycles_per_call_corr = (static_cast<double>(f0.r.b.cycles) - null_med) / m0;
        tr.first_ns_per_call = f0.r.ns_per_call;
        tr.first_offp = off_p(f0.r.b);
    }
    const std::ptrdiff_t on = onset2(outside);
    tr.censored = on < 0;
    if (on >= 0) {
        const trace_row &r = out[first_trace + static_cast<std::size_t>(on)].r;
        tr.onset_us = r.since_pause_us;
        tr.onset_work_us = r.work_since_pause_us;
    }
    if (mp == 1 && seg > 0) {
        const trace_row &r0 = out[first_trace].r;
        tr.call0_ratio = r0.b.frequency_hz / f_ref;
        tr.call0_high_ms_est = high_ms_two_level(r0.ns_per_call / 1e6, r0.b.frequency_hz, f_ref,
                                                 kLowLevelRatio * f_ref);
        if (seg > 1) {
            tr.call1_ratio = out[first_trace + 1].r.b.frequency_hz / f_ref;
        }
    }
    tr.energy_tail_nj = energy_delta(e_c0, e_pp);
    // The first trace window spans the pause too: energy is not read between pause and trace.
    tr.energy_trace_0_4_nj = got4 ? energy_delta(e_pp, e4) : kNaN;
    tr.energy_trace_4_16_nj = got4 && got16 ? energy_delta(e4, e16) : kNaN;
    tr.energy_trace_16_end_nj = got16 ? energy_delta(e16, e_end) : kNaN;
    const auto busy = cluster_busy(c_pp, c_post, e.cluster_map);
    tr.p_other_busy = busy.first;
    tr.e_busy = busy.second;
    for (auto &p : out) {
        rows.push_back(p.r);
    }
    return tr;
}

reset_result adaptive_reset(const env &e, const factory &sentinel, ref::SplitMix64 &rng,
                            std::uint64_t m_s, double f_ref, const reset_params &p)
{
    reset_result r;
    const std::uint64_t t0 = e.now();
    e.spin(p.warm_s);
    instance inst = sentinel(rng);
    inst.run(inst.ctx);
    for (;;) {
        const batch b = e.time(inst, std::max<std::uint64_t>(1, m_s));
        ++r.probes;
        if (!off_p(b) && within(b.frequency_hz, f_ref, p.tol)) {
            r.ok = true;
            break;
        }
        if (e.to_ns(e.now() - t0) * 1e-9 >= p.max_s) {
            break;
        }
        e.spin(p.step_s);
    }
    if (inst.release) {
        inst.release();
    }
    r.s = e.to_ns(e.now() - t0) * 1e-9;
    return r;
}

// ---- The session driver -----------------------------------------------------------------------

namespace {

std::uint64_t m_of(const session_data &d, std::uint64_t n)
{
    for (const auto &kv : d.m) {
        if (kv.first == n) {
            return kv.second;
        }
    }
    return 0;
}

std::string ghz(double hz)
{
    return fmt(hz / 1e9, 3);
}

} // namespace

session_result run_session(const env &e, const config &cfg, const schedule &s, const registry &reg,
                           const session_hooks &h, std::uint64_t t_process_start, session_data &out)
{
    session_result res;
    auto say = [&](const std::string &x) {
        if (h.say) {
            h.say(x);
        }
    };
    auto flush = [&] {
        if (h.flush) {
            h.flush(out);
        }
    };
    auto elapsed_s = [&] { return us_between(e, t_process_start, e.now()) / 1e6; };
    double last_ctx_s = -kInf;
    auto ctx = [&](const std::string &phase, const std::string &before, const std::string &after) {
        context_row r;
        r.sample = static_cast<int>(out.context.size());
        r.t_s = elapsed_s();
        r.phase = phase;
        r.before_unit = before;
        r.after_unit = after;
        if (h.context) {
            h.context(r);
        }
        out.context.push_back(r);
        last_ctx_s = r.t_s;
        return r.sample;
    };
    auto record_std = [&](const sentinel_preflight &sp, const std::string &phase) {
        ref_summary rs;
        rs.id = "std";
        rs.phase = phase;
        rs.ok = sp.ok;
        rs.frequency_hz = sp.ok ? sp.ref.frequency_hz : kNaN;
        rs.sentinel_ns = sp.ok ? sp.ref.sentinel_ns : kNaN;
        rs.m = sp.ref.sentinel_m;
        std::vector<double> cyc;
        int idx = 0, t = 0;
        for (const batch &b : sp.batches) {
            ref_row row;
            row.ref = "std";
            row.phase = phase;
            row.idx = idx;
            row.t = t;
            row.rec.b = b;
            row.ns_per_call = ns_of(e, b);
            row.flags = b.flags;
            row.accepted = b.flags == 0;
            out.refs.push_back(row);
            ++rs.tries;
            if (row.accepted) {
                ++rs.accepted;
                if (b.m > 0) {
                    cyc.push_back(static_cast<double>(b.cycles) / static_cast<double>(b.m));
                }
                ++idx;
                t = 0;
            } else {
                ++t;
            }
        }
        rs.cycles_per_call = med(cyc);
        out.ref_summaries.push_back(rs);
        return rs;
    };
    auto record_ref = [&](const ref_result &rr, const cond_spec &c, const std::string &phase) {
        for (const ref_batch &rb : rr.batches) {
            ref_row row;
            row.ref = c.id;
            row.phase = phase;
            row.where = c.where;
            row.kind = c.kind;
            row.pause_ms = c.ms;
            row.idx = rb.idx;
            row.t = rb.t;
            row.rec = rb.rec;
            row.ns_per_call = ns_of(e, rb.rec.b);
            row.stamps = true;
            row.t0_us = us_between(e, t_process_start, rb.rec.t0);
            row.flags = rb.flags;
            row.accepted = rb.accepted;
            out.refs.push_back(row);
        }
    };
    auto summary_of = [&](const ref_result &rr, const std::string &id, const std::string &phase,
                          int tries) {
        ref_summary rs;
        rs.id = id;
        rs.phase = phase;
        rs.ok = rr.ok;
        rs.frequency_hz = rr.ok ? rr.ref.frequency_hz : kNaN;
        rs.sentinel_ns = rr.ok ? rr.ref.sentinel_ns : kNaN;
        rs.m = rr.ref.sentinel_m;
        rs.cycles_per_call = rr.ok ? rr.cycles_per_call : kNaN;
        rs.accepted = rr.accepted;
        rs.tries = tries;
        out.ref_summaries.push_back(rs);
    };

    ctx("S", "NA", "NA");

    // R0: std_open, exactly as fcp_aa's preflight, then the probes.
    candidate sentinel{"sentinel", reg.get(kSentinelN), 0};
    ref::SplitMix64 rng0(unit_seed(cfg.seed, s.std_open_id));
    const sentinel_preflight sp = h.std_ref(sentinel, rng0, cfg.ref_batches, cfg.ref_warm_s);
    const ref_summary open_std = record_std(sp, "open");
    if (!sp.ok || sentinel.m == 0) {
        say("fcp_clockdiag: a sentinel batch stayed flagged in std_open; nothing else timed");
        res.exit = 1;
        return res;
    }
    out.std_open = sp.ref;
    out.cycles_ref = open_std.cycles_per_call;
    const double f_ref = sp.ref.frequency_hz;
    auto expected = [](std::uint64_t n) -> std::string {
        const length_info *l = find_length(n);
        return l == nullptr ? std::string("NA")
                            : u64s(l->m_r3) + "/" + u64s(l->m_r4) + "/" + u64s(l->m_r5);
    };
    auto matches = [](std::uint64_t n, std::uint64_t m) {
        const length_info *l = find_length(n);
        return l != nullptr && m == l->m_r3 && m == l->m_r4 && m == l->m_r5;
    };
    say("std_open  m " + u64s(sentinel.m) + " (A/A " + expected(kSentinelN) + ")  " +
        fmt(sp.ref.sentinel_ns, 1) + " ns/call  " + ghz(f_ref) + " GHz  " + fmt(out.cycles_ref, 0) +
        " cycles/call");
    if (!matches(kSentinelN, sentinel.m)) {
        say("warning: the sentinel's m differs from A/A runs 3/4/5");
    }
    out.m.push_back({kSentinelN, sentinel.m});
    for (std::uint64_t n : reg.approved()) {
        if (n == kSentinelN) {
            continue;
        }
        std::uint64_t m = 0;
        for (int t = 0; t < 2; ++t) {
            e.spin(cfg.probe_warm_s);
            instance inst = reg.get(n)(rng0);
            inst.run(inst.ctx);
            const probe_result pr = probe_m_recorded(e, inst, cfg.probe_min_ns);
            if (inst.release) {
                inst.release();
            }
            m = pr.m;
            probe_row row;
            row.n = n;
            row.t = t;
            row.m = pr.m;
            if (!pr.batches.empty()) {
                const batch &last = pr.batches.back();
                row.ticks = last.ticks;
                row.frequency_hz = last.frequency_hz;
                row.offp = off_p(last);
                row.ratio_fref = last.frequency_hz / f_ref;
            }
            row.expected_m = expected(n);
            row.match = matches(n, pr.m);
            out.probes.push_back(row);
            say("probe  n " + u64s(n) + "  try " + std::to_string(t) + "  m " + u64s(pr.m) +
                " (A/A " + row.expected_m + ")  f/f_ref " + fmt(row.ratio_fref, 4) +
                (row.offp ? "  off the P-cores" : "") +
                (row.match ? "" : "  warning: m differs from A/A"));
            if (!row.offp && within(row.ratio_fref, 1.0, cfg.session.th.frequency_tol)) {
                break;
            }
        }
        if (m == 0) {
            say("fcp_clockdiag: no m for length " + u64s(n) + "; nothing else timed");
            res.exit = 1;
            return res;
        }
        out.m.push_back({n, m});
    }

    // R1: the five procedure references, each fixed before any batch it judges.
    out.cond_refs.assign(cfg.conds.size(), sp.ref);
    out.cond_cycles.assign(cfg.conds.size(), out.cycles_ref);
    for (const unit &u : s.refs_open) {
        const cond_spec &c = cfg.conds[static_cast<std::size_t>(u.cond)];
        ref::SplitMix64 rng(u.rng_seed);
        const pause_spec p{c.kind, c.ms, c.where};
        ref_result rr =
            run_proc_reference(e, sentinel, rng, p, cfg.session, cfg.ref_batches, cfg.ref_warm_s);
        record_ref(rr, c, "open");
        int tries = rr.tries;
        if (!rr.ok) {
            say("reference " + c.id + " failed; retrying once");
            rr = run_proc_reference(e, sentinel, rng, p, cfg.session, cfg.ref_batches,
                                    cfg.ref_warm_s);
            record_ref(rr, c, "open");
            tries += rr.tries;
        }
        summary_of(rr, c.id, "open", tries);
        if (!rr.ok) {
            say("fcp_clockdiag: the reference " + c.id + " failed twice; nothing else timed");
            res.exit = 1;
            return res;
        }
        out.cond_refs[static_cast<std::size_t>(u.cond)] = rr.ref;
        out.cond_cycles[static_cast<std::size_t>(u.cond)] = rr.cycles_per_call;
        say("ref " + c.id + "  " + ghz(rr.ref.frequency_hz) + " GHz  " +
            fmt(rr.ref.sentinel_ns, 1) + " ns/call  m " + u64s(rr.ref.sentinel_m) + "  " +
            fmt(rr.cycles_per_call, 0) + " cycles/call  f/std " +
            fmt(rr.ref.frequency_hz / f_ref, 4) + "  ns/std " +
            fmt(rr.ref.sentinel_ns / sp.ref.sentinel_ns, 4) + "  cycles/std " +
            fmt(rr.cycles_per_call / out.cycles_ref, 4));
    }
    flush();

    const std::size_t total = s.phase1.size() + s.phase2.size();
    std::size_t done = 0;
    std::string prev_unit = "NA";
    auto progress = [&](const char *phase) {
        if (done % 50 != 0) {
            return;
        }
        int f2 = 0, first = 0, f6 = 0;
        for (const auto &p : out.proc) {
            if (p.batch_try == 0) {
                ++first;
                f2 += (p.flags_ref & kFlagFrequency) != 0 ? 1 : 0;
            }
        }
        for (const auto &r : out.rounds) {
            f6 += r.flag6 ? 1 : 0;
        }
        say("progress unit " + std::to_string(done) + "/" + std::to_string(total) + "  " + phase +
            "  elapsed " + fmt(elapsed_s(), 0) + " s  first-try flag 2 " + std::to_string(f2) +
            "/" + std::to_string(first) + "  flag-6 round tries " + std::to_string(f6) + "/" +
            std::to_string(out.rounds.size()));
    };
    auto run_unit = [&](const unit &u, const char *phase) {
        const std::string label = "u" + u64s(u.id);
        ref::SplitMix64 rng(u.rng_seed);
        if (u.type == unit_type::trace) {
            if (elapsed_s() - last_ctx_s >= cfg.context_every_s) {
                ctx(phase, prev_unit, label);
            }
            reset_result rs;
            const bool reset = u.phase == 2;
            if (reset) {
                rs = adaptive_reset(e, reg.get(kSentinelN), rng, sentinel.m, f_ref,
                                    reset_params{cfg.reset_warm_s, cfg.reset_step_s,
                                                 cfg.reset_max_s, cfg.session.th.frequency_tol});
            }
            trial_spec ts{u.id, u.phase, u.kind, u.ms, u.n, u.rep, m_of(out, u.n)};
            std::vector<trace_row> rows;
            trial_row tr =
                run_trace_trial(e, reg.get(u.n), rng, ts, f_ref, cfg, t_process_start, rows);
            if (reset) {
                tr.reset_s = rs.s;
                tr.reset_ok = rs.ok ? 1 : 0;
                out.failed_resets += rs.ok ? 0 : 1;
            }
            const double blk = std::floor(tr.t_start_us / 1e6 / cfg.block_s);
            tr.block = std::isfinite(blk) && blk >= 0 ? static_cast<long>(blk) : -1;
            tr.context = out.context.empty() ? -1 : out.context.back().sample;
            out.trials.push_back(tr);
            out.trace.insert(out.trace.end(), rows.begin(), rows.end());
        } else if (u.type == unit_type::subunit) {
            const std::size_t ci = static_cast<std::size_t>(u.cond);
            const cond_spec &c = cfg.conds[ci];
            subunit_row row;
            row.ctx_before = ctx(phase, prev_unit, label);
            const std::uint64_t m = m_of(out, u.n);
            std::vector<candidate> cands{candidate{"plan", reg.get(u.n), m},
                                         candidate{"twin", reg.get(u.n), m}};
            subunit_spec spec;
            spec.unit = u.id;
            spec.cond = c.id;
            spec.n = u.n;
            spec.part = u.part;
            spec.rounds = u.rounds;
            spec.cap_s = cfg.subunit_cap_mult * unit_estimate_s(cfg, u) + cfg.subunit_cap_extra_s;
            spec.pause = pause_spec{c.kind, c.ms, c.where};
            std::vector<proc_row> proc;
            std::vector<round_row> rounds;
            row.r = run_proc_subunit(e, cands, sentinel, out.cond_refs[ci], sp.ref, cfg.session,
                                     rng, spec, t_process_start, proc, rounds);
            row.ctx_after = ctx(phase, label, "NA");
            row.unit = u.id;
            row.sub = u.part;
            row.cond = c.id;
            row.where = c.where;
            row.pause_ms = c.ms;
            row.n = u.n;
            row.band = band(u.n);
            row.rounds_planned = u.rounds;
            row.rng_seed = u.rng_seed;
            out.censored_subunits += row.r.censored ? 1 : 0;
            out.subunits.push_back(row);
            out.proc.insert(out.proc.end(), proc.begin(), proc.end());
            out.rounds.insert(out.rounds.end(), rounds.begin(), rounds.end());
        }
        prev_unit = label;
    };

    // Phase 1: traces after spins, and the procedure sub-units.
    for (const unit &u : s.phase1) {
        if (elapsed_s() >= cfg.guard_s) {
            res.stopped_early = true;
            break;
        }
        run_unit(u, "P1");
        ++out.phase1_units_done;
        ++done;
        flush();
        progress("P1");
    }
    if (res.stopped_early) {
        say("guard: scheduling stopped " + fmt(elapsed_s(), 0) +
            " s after process start; the closing references and summaries still run");
    }

    // R2: the closing references measure drift only.
    ctx("R2", prev_unit, "NA");
    ref::SplitMix64 rngc(unit_seed(cfg.seed, s.std_close_id));
    const sentinel_preflight spc = h.std_ref(sentinel, rngc, cfg.ref_batches, cfg.ref_warm_s);
    const ref_summary close_std = record_std(spc, "close");
    say("drift std close/open  f " + fmt(close_std.frequency_hz / f_ref, 4) + "  ns " +
        fmt(close_std.sentinel_ns / sp.ref.sentinel_ns, 4) + "  cycles " +
        fmt(close_std.cycles_per_call / out.cycles_ref, 4) + (spc.ok ? "" : "  (failed)"));
    for (const unit &u : s.refs_close) {
        const std::size_t ci = static_cast<std::size_t>(u.cond);
        const cond_spec &c = cfg.conds[ci];
        ref::SplitMix64 rng(u.rng_seed);
        const ref_result rr =
            run_proc_reference(e, sentinel, rng, pause_spec{c.kind, c.ms, c.where}, cfg.session,
                               cfg.ref_batches, cfg.ref_warm_s);
        record_ref(rr, c, "close");
        summary_of(rr, c.id, "close", rr.tries);
        say("drift " + c.id + " close/open  f " +
            fmt(rr.ok ? rr.ref.frequency_hz / out.cond_refs[ci].frequency_hz : kNaN, 4) + "  ns " +
            fmt(rr.ok ? rr.ref.sentinel_ns / out.cond_refs[ci].sentinel_ns : kNaN, 4) +
            (rr.ok ? "" : "  (failed)"));
    }
    flush();

    // Phase 2: sleeps and spin anchors, each opening with the adaptive reset.
    if (!res.stopped_early) {
        for (const unit &u : s.phase2) {
            if (elapsed_s() >= cfg.guard_s) {
                res.stopped_early = true;
                say("guard: phase 2 stopped " + fmt(elapsed_s(), 0) + " s after process start");
                break;
            }
            run_unit(u, "P2");
            ++out.phase2_units_done;
            ++done;
            flush();
            progress("P2");
        }
    }

    ctx("E", prev_unit, "NA");
    out.stopped_early = res.stopped_early;
    flush();
    return res;
}

// ---- Not implemented yet: rows, summaries, digest and config lines -----------------------------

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
} // namespace fcp::bench::clockdiag
