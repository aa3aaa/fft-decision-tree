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

// ---- Not implemented yet: runners and the session driver ------------------------------------

namespace {

[[noreturn]] void todo()
{
    throw std::runtime_error("clockdiag: not implemented");
}

} // namespace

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

session_result run_session(const env &, const config &, const schedule &, const registry &,
                           const session_hooks &, std::uint64_t, session_data &)
{
    todo();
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
