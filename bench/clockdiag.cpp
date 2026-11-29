// fcp_clockdiag's logic and runners (bench/clockdiag.hpp). Nothing here reads a clock or the
// system directly: every timing, spin, sleep, clock read, CPU sample and energy read goes through
// the injected env.
#include "clockdiag.hpp"

#include <algorithm>
#include <cerrno>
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

std::string lower(std::string s)
{
    for (char &ch : s) {
        if (ch >= 'A' && ch <= 'Z') {
            ch = static_cast<char>(ch - 'A' + 'a');
        }
    }
    return s;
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
        c.spin_traces.push_back(spin_cell(ms, 16384, 24));
    }
    // 24 trials per pause: with fewer, a perfect share's effective-n Wilson lower bound cannot
    // reach the pick's 0.80 floor, so these workloads' picks could never pass.
    for (std::uint64_t n : {std::uint64_t{663552}, std::uint64_t{1048576}}) {
        for (double ms : kSpinGrid) {
            c.spin_traces.push_back(spin_cell(ms, n, 24));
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

session_config std_ref_session(const config &cfg)
{
    session_config s = cfg.session;
    s.batch_pause_s = 0;
    s.probe_pause_s = 0;
    return s;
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
    // The Mac's APFS volume is case-insensitive, so RESULTS/PREREG is results/prereg there.
    for (std::size_t i = 0; i < comps.size(); ++i) {
        if (lower(comps[i]) != "results") {
            continue;
        }
        if (mode == run_mode::smoke) {
            return refuse("smoke output may not go under results/");
        }
        const std::string next = i + 1 < comps.size() ? lower(comps[i + 1]) : std::string();
        if (next == "raw" || next == "prereg") {
            return refuse("results/" + next + " holds pre-registered data only");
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
    // A symbolic link could still lead into results/prereg: check where the path really goes.
    if (h.resolve) {
        const std::string real = h.resolve(out);
        if (!real.empty() && !out_dir_ok(cfg.mode, real, &why)) {
            say("fcp_clockdiag: refusing --out " + out + " (it resolves to " + real + "): " + why);
            r.exit = 2;
            return r;
        }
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

double best_lo(const pick_cell &c)
{
    const double n = std::isfinite(c.n_eff) ? c.n_eff : c.n;
    return wilson(n, n).lo;
}

double pick_floor(std::vector<pick_cell> cells, double min_lo)
{
    std::sort(cells.begin(), cells.end(),
              [](const pick_cell &a, const pick_cell &b) { return a.ms < b.ms; });
    double floor = kNaN;
    for (std::size_t i = cells.size(); i-- > 0;) {
        if (!(best_lo(cells[i]) >= min_lo)) {
            break;
        }
        floor = cells[i].ms;
    }
    return floor;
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
        out.push_back(pick_cell{ms[i], st[i].p, st[i].eff.lo, st[i].n, st[i].n_eff, st[i].deff});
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

// worst: band-3 plan and twin batches take 1 + max_reruns tries each (every one repeating the
// pause), as when ms-long calls fall to the low clock and stay flag-2 on every try.
double unit_estimate(const config &cfg, const unit &u, bool worst)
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
        const double tries =
            worst && band(u.n) == 3 ? 1.0 + cfg.session.max_reruns : 1 + kBatchRerunRate;
        const double round = sentinel * (1 + kBatchRerunRate) + 2 * batch * tries;
        const double rr = round_rerun_rate(c);
        return cfg.session.load_window_s +
               u.rounds * (round * (1 + rr) + rr * cfg.session.round_pause_s);
    }
    case unit_type::proc_ref:
        return cfg.ref_warm_s + cfg.ref_batches * (pause_s(u) + build_s(kSentinelN));
    }
    return 0;
}

} // namespace

double unit_estimate_s(const config &cfg, const unit &u)
{
    return unit_estimate(cfg, u, false);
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
    double worst_sub = 0;
    for (const auto &u : s.phase1) {
        worst_sub += u.type == unit_type::subunit ? unit_estimate(cfg, u, true) : 0.0;
    }
    e.worst_s = e.total_s - p1_sub + worst_sub;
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

} // namespace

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
                ++res.sentinel_flagged; // run_length counts candidates only as flagged after
                                        // re-runs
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

// ---- Helpers of the rows and summaries ----------------------------------------------------------

namespace {

double mean(const std::vector<double> &v)
{
    double s = 0;
    std::size_t n = 0;
    for (double x : v) {
        if (!std::isnan(x)) {
            s += x;
            ++n;
        }
    }
    return n == 0 ? kNaN : s / static_cast<double>(n);
}

std::string hex64(std::uint64_t v)
{
    char buf[24];
    std::snprintf(buf, sizeof buf, "0x%016" PRIx64, v);
    return buf;
}

// One TSV line, field by field.
class tsv {
  public:
    tsv &s(const std::string &v)
    {
        add(v.empty() ? std::string("NA") : v);
        return *this;
    }
    tsv &u(std::uint64_t v)
    {
        add(std::to_string(v));
        return *this;
    }
    tsv &i(long long v)
    {
        add(std::to_string(v));
        return *this;
    }
    tsv &d(double v, int decimals = -1)
    {
        add(fmt(v, decimals));
        return *this;
    }
    tsv &b(bool v)
    {
        add(v ? "1" : "0");
        return *this;
    }
    const std::string &str() const
    {
        return out_;
    }

  private:
    void add(const std::string &v)
    {
        if (!first_) {
            out_ += '\t';
        }
        out_ += v;
        first_ = false;
    }
    std::string out_;
    bool first_ = true;
};

} // namespace

// ---- Rows -------------------------------------------------------------------------------------

namespace {

std::string join(std::initializer_list<const char *> names)
{
    std::string out;
    for (const char *n : names) {
        if (!out.empty()) {
            out += '\t';
        }
        out += n;
    }
    return out;
}

// The batch's own fields, as the ledger writes them.
void batch_fields(tsv &t, const batch &b, double ns_per_call)
{
    t.u(b.ticks)
        .d(ns_per_call, 3)
        .u(b.cycles)
        .u(b.pcycles)
        .u(b.instructions)
        .u(b.csw)
        .u(b.pageouts)
        .d(b.frequency_hz, 0)
        .b(b.counters_ok);
}

double d_or_na(bool ok, double v)
{
    return ok ? v : kNaN;
}

} // namespace

std::string proc_row::header()
{
    return join({"unit",
                 "cond",
                 "placement",
                 "pause_ms",
                 "n",
                 "band",
                 "round",
                 "round_try",
                 "id",
                 "batch_try",
                 "logical",
                 "m",
                 "t0_us",
                 "pause_actual_us",
                 "make_us",
                 "untimed_us",
                 "gap_est_us",
                 "since_prev_batch_us",
                 "ticks",
                 "ns_per_call",
                 "cycles",
                 "pcycles",
                 "instructions",
                 "csw",
                 "pageouts",
                 "frequency_hz",
                 "counters_ok",
                 "build_wall_us",
                 "energy_nj",
                 "penergy_nj",
                 "f_ratio_ref",
                 "f_ratio_std",
                 "ns_ratio_ref",
                 "ns_ratio_std",
                 "flags_ref",
                 "flags_std",
                 "accepted",
                 "f6_cause"});
}

std::string proc_row::format() const
{
    tsv t;
    t.u(unit)
        .s(cond)
        .s(name(where))
        .d(pause_ms)
        .u(n)
        .i(band)
        .i(round)
        .i(round_try)
        .s(id)
        .i(batch_try);
    t.i(logical).u(rec.b.m).d(t0_us, 3).d(rec.pause_actual_us, 3).d(rec.make_us, 3);
    t.d(rec.untimed_us, 3).d(rec.gap_est_us, 3).d(since_prev_batch_us, 3);
    batch_fields(t, rec.b, ns_per_call);
    t.d(rec.build_wall_us, 3).d(energy_delta(rec.e0, rec.e1)).d(energy_delta(rec.e0, rec.e1, true));
    t.d(f_ratio_ref, 6).d(f_ratio_std, 6).d(ns_ratio_ref, 6).d(ns_ratio_std, 6);
    t.u(flags_ref).u(flags_std).b(accepted).s(f6_cause);
    return t.str();
}

std::string round_row::header()
{
    return join({"unit", "cond", "n", "round", "round_try", "t_start_us", "wall_us", "host_load",
                 "flag4", "flag6", "f6_cause", "round_ok", "p_other_busy", "e_busy"});
}

std::string round_row::format() const
{
    tsv t;
    t.u(unit).s(cond).u(n).i(round).i(round_try).d(t_start_us, 3).d(wall_us, 3).d(host_load, 4);
    t.b(flag4).b(flag6).s(f6_cause).b(round_ok).d(p_other_busy, 4).d(e_busy, 4);
    return t.str();
}

std::string trace_row::header()
{
    return join({"unit", "part", "seg", "m", "t_start_us", "since_pause_us", "work_since_pause_us",
                 "wall_us", "ticks", "ns_per_call", "cycles", "pcycles", "instructions", "csw",
                 "pageouts", "frequency_hz", "counters_ok", "energy_nj"});
}

std::string trace_row::format() const
{
    tsv t;
    t.u(unit).s(name(part)).i(seg).u(b.m).d(t_start_us, 3).d(since_pause_us, 3);
    t.d(work_since_pause_us, 3).d(wall_us, 3);
    batch_fields(t, b, ns_per_call);
    t.d(energy_nj, 0);
    return t.str();
}

std::string trial_row::header()
{
    return join({"unit",
                 "phase",
                 "kind",
                 "pause_ms",
                 "n",
                 "rep",
                 "block",
                 "t_start_us",
                 "reset_s",
                 "reset_ok",
                 "m_probe",
                 "make_us",
                 "untimed_us",
                 "null_cycles_pre",
                 "null_cycles_post",
                 "null_span_ns",
                 "cond_ms",
                 "cond_capped",
                 "tail_rows",
                 "tail_ratio1",
                 "tail_ratio2",
                 "tail_offp",
                 "pre_state",
                 "pause_actual_us",
                 "pause_cycles",
                 "pause_frequency_hz",
                 "pause_csw",
                 "pause_offp",
                 "segments",
                 "trace_wall_us",
                 "trace_work_us",
                 "first_m",
                 "first_ratio",
                 "first_cycles_per_call",
                 "first_cycles_per_call_corr",
                 "first_ns_per_call",
                 "first_offp",
                 "onset_us",
                 "onset_work_us",
                 "censored",
                 "call0_ratio",
                 "call1_ratio",
                 "call0_high_ms_est",
                 "energy_tail_nj",
                 "energy_trace_0_4_nj",
                 "energy_trace_4_16_nj",
                 "energy_trace_16_end_nj",
                 "p_other_busy",
                 "e_busy",
                 "context"});
}

std::string trial_row::format() const
{
    tsv t;
    t.u(unit).i(phase).s(name(kind)).d(pause_ms).u(n).i(rep).i(block).d(t_start_us, 3);
    t.d(reset_s, 4);
    if (reset_ok < 0) {
        t.s("NA");
    } else {
        t.i(reset_ok);
    }
    t.u(m_probe).d(make_us, 3).d(untimed_us, 3).d(null_cycles_pre, 0).d(null_cycles_post, 0);
    t.d(null_span_ns, 1).d(cond_ms, 3).b(cond_capped).i(tail_rows).d(tail_ratio1, 6);
    t.d(tail_ratio2, 6).b(tail_offp).s(name(pre)).d(pause_actual_us, 3).d(pause_cycles, 0);
    t.d(pause_frequency_hz, 0).d(pause_csw, 0).b(pause_offp).i(segments).d(trace_wall_us, 3);
    t.d(trace_work_us, 3).u(first_m).d(first_ratio, 6).d(first_cycles_per_call, 2);
    t.d(first_cycles_per_call_corr, 2).d(first_ns_per_call, 3).b(first_offp).d(onset_us, 3);
    t.d(onset_work_us, 3).b(censored).d(call0_ratio, 6).d(call1_ratio, 6);
    t.d(call0_high_ms_est, 4).d(energy_tail_nj, 0).d(energy_trace_0_4_nj, 0);
    t.d(energy_trace_4_16_nj, 0).d(energy_trace_16_end_nj, 0).d(p_other_busy, 4).d(e_busy, 4);
    t.i(context);
    return t.str();
}

std::string ref_row::header()
{
    return join({"ref",         "phase",         "placement", "pause_kind",  "pause_ms",
                 "idx",         "try",           "m",         "t0_us",       "pause_actual_us",
                 "make_us",     "untimed_us",    "ticks",     "ns_per_call", "cycles",
                 "pcycles",     "instructions",  "csw",       "pageouts",    "frequency_hz",
                 "counters_ok", "build_wall_us", "energy_nj", "penergy_nj",  "flags",
                 "accepted"});
}

std::string ref_row::format() const
{
    tsv w;
    w.s(ref).s(phase).s(name(where)).s(name(kind)).d(pause_ms).i(idx).i(t).u(rec.b.m);
    w.d(d_or_na(stamps, t0_us), 3).d(d_or_na(stamps, rec.pause_actual_us), 3);
    w.d(d_or_na(stamps, rec.make_us), 3).d(d_or_na(stamps, rec.untimed_us), 3);
    batch_fields(w, rec.b, ns_per_call);
    w.d(d_or_na(stamps, rec.build_wall_us), 3);
    w.d(d_or_na(stamps, energy_delta(rec.e0, rec.e1)));
    w.d(d_or_na(stamps, energy_delta(rec.e0, rec.e1, true)));
    w.u(flags).b(accepted);
    return w.str();
}

std::string subunit_row::header()
{
    return join({"unit",
                 "sub",
                 "cond",
                 "placement",
                 "pause_ms",
                 "n",
                 "band",
                 "rounds_planned",
                 "rounds_done",
                 "censored",
                 "abandoned",
                 "logical_batches",
                 "batches",
                 "batch_reruns",
                 "round_reruns",
                 "flagged_after_reruns",
                 "sentinel_flagged",
                 "wall_s",
                 "energy_nj",
                 "ctx_before",
                 "ctx_after",
                 "rng_seed"});
}

std::string subunit_row::format() const
{
    tsv t;
    t.u(unit).i(sub).s(cond).s(name(where)).d(pause_ms).u(n).i(band).i(rounds_planned);
    t.i(r.rounds_done).b(r.censored).b(r.abandoned).i(r.logical_batches).i(r.batches);
    t.i(r.batch_reruns).i(r.round_reruns).i(r.flagged_after_reruns).i(r.sentinel_flagged);
    t.d(r.wall_s, 3);
    t.d(r.energy_nj, 0).i(ctx_before).i(ctx_after).s(hex64(rng_seed));
    return t.str();
}

std::string context_row::header()
{
    return join({"sample",
                 "t_s",
                 "phase",
                 "before_unit",
                 "after_unit",
                 "instant_amperage_ma",
                 "amperage_ma",
                 "voltage_mv",
                 "battery_temp_c",
                 "external_connected",
                 "is_charging",
                 "adapter_watts_ips",
                 "adapter_watts_battery",
                 "system_load",
                 "system_power_in",
                 "battery_power",
                 "acc_system_load",
                 "acc_count",
                 "acc_system_energy",
                 "acc_system_power_in",
                 "acc_battery_power",
                 "acc_adapter_eff_loss",
                 "avg_system_load_interval",
                 "thermal_level",
                 "load1",
                 "load5",
                 "load15",
                 "host_load",
                 "p_other_busy",
                 "e_busy",
                 "pageouts_delta",
                 "bench_cpu_s"});
}

std::string context_row::format() const
{
    tsv t;
    t.i(sample).d(t_s, 3).s(phase).s(before_unit).s(after_unit);
    for (double v : {instant_amperage_ma,
                     amperage_ma,
                     voltage_mv,
                     battery_temp_c,
                     external_connected,
                     is_charging,
                     adapter_watts_ips,
                     adapter_watts_battery,
                     system_load,
                     system_power_in,
                     battery_power,
                     acc_system_load,
                     acc_count,
                     acc_system_energy,
                     acc_system_power_in,
                     acc_battery_power,
                     acc_adapter_eff_loss,
                     avg_system_load_interval,
                     thermal_level,
                     load1,
                     load5,
                     load15,
                     host_load,
                     p_other_busy,
                     e_busy,
                     pageouts_delta,
                     bench_cpu_s}) {
        t.d(v);
    }
    return t.str();
}

std::string summary_row::header()
{
    return join({"q",         "table",      "phase",      "cond",      "kind",      "pause_ms",
                 "placement", "n",          "band",       "id",        "pre_state", "normaliser",
                 "threshold", "bin_basis",  "bin_lo_ms",  "bin_hi_ms", "stat",      "value",
                 "k",         "count",      "clusters",   "deff",      "n_eff",     "lo_naive",
                 "hi_naive",  "lo_cluster", "hi_cluster", "lo_eff",    "hi_eff"});
}

std::string summary_row::format() const
{
    tsv t;
    const summary_key &k_ = key;
    t.s(k_.q).s(k_.table).s(k_.phase).s(k_.cond).s(k_.kind).d(k_.pause_ms).s(k_.where);
    if (k_.n == 0) {
        t.s("NA");
    } else {
        t.u(k_.n);
    }
    if (k_.band < 0) {
        t.s("NA");
    } else {
        t.i(k_.band);
    }
    t.s(k_.id).s(k_.pre).s(k_.normaliser).d(k_.threshold).s(k_.bin_basis).d(k_.bin_lo_ms);
    t.d(k_.bin_hi_ms).s(stat).d(value).d(k).d(count);
    if (is_share) {
        t.i(s.clusters).d(s.deff, 4).d(s.n_eff, 3).d(s.naive.lo, 6).d(s.naive.hi, 6);
        t.d(s.cluster.lo, 6).d(s.cluster.hi, 6).d(s.eff.lo, 6).d(s.eff.hi, 6);
    } else {
        for (int i = 0; i < 9; ++i) {
            t.s("NA");
        }
    }
    return t.str();
}

// ---- Summaries --------------------------------------------------------------------------------

namespace {

std::uint64_t name_hash(const std::string &s)
{
    std::uint64_t h = 0xcbf29ce484222325ULL; // FNV-1a
    for (char c : s) {
        h = (h ^ static_cast<unsigned char>(c)) * 0x100000001b3ULL;
    }
    return h;
}

// Collects summary rows. Shares are finished per table, so that a cell whose own design effect
// is undefined (a share of 0 or 1) takes the table's pooled median one.
class sink {
  public:
    sink(std::vector<summary_row> &rows, int reps) : rows_(rows), reps_(reps) {}
    void stat(const summary_key &k, const std::string &st, double v, double count = kNaN)
    {
        summary_row r;
        r.key = k;
        r.stat = st;
        r.value = v;
        r.count = count;
        rows_.push_back(r);
    }
    void share(const summary_key &k, const std::string &st, std::vector<int> v,
               std::vector<std::uint64_t> c)
    {
        if (v.empty()) {
            return;
        }
        pend_.push_back(pending{rows_.size(), share_input{std::move(v), std::move(c)}});
        summary_row r;
        r.key = k;
        r.stat = st;
        r.is_share = true;
        rows_.push_back(r);
    }
    void finish()
    {
        std::map<std::string, std::vector<std::size_t>> by_table;
        for (std::size_t i = 0; i < pend_.size(); ++i) {
            by_table[rows_[pend_[i].row].key.table].push_back(i);
        }
        for (const auto &kv : by_table) {
            std::vector<share_input> cells;
            for (std::size_t i : kv.second) {
                cells.push_back(pend_[i].in);
            }
            const std::vector<share_stat> st =
                table_shares(cells, reps_, kBootstrapSeed ^ name_hash(kv.first));
            for (std::size_t j = 0; j < kv.second.size(); ++j) {
                summary_row &r = rows_[pend_[kv.second[j]].row];
                r.s = st[j];
                r.value = st[j].p;
                r.k = st[j].k;
                r.count = st[j].n;
            }
        }
        pend_.clear();
    }

  private:
    struct pending {
        std::size_t row;
        share_input in;
    };
    std::vector<summary_row> &rows_;
    int reps_;
    std::vector<pending> pend_;
};

summary_key key(const char *q, const char *table)
{
    summary_key k;
    k.q = q;
    k.table = table;
    return k;
}

std::uint64_t clus(const trial_row &t)
{
    return static_cast<std::uint64_t>(t.block + 1);
}

std::string phase_name(int phase)
{
    return "P" + std::to_string(phase);
}

void quantile_stats(sink &out, const summary_key &k, const std::string &prefix,
                    const std::vector<double> &v)
{
    for (double q : kQuantiles) {
        out.stat(k, prefix + "_q" + fmt(q * 100, 0), quantile_nr(v, q),
                 static_cast<double>(v.size()));
    }
}

std::vector<double> finite(const std::vector<double> &v)
{
    std::vector<double> out;
    for (double x : v) {
        if (std::isfinite(x)) {
            out.push_back(x);
        }
    }
    return out;
}

// Trace rows of one unit, by part.
struct unit_rows {
    std::vector<const trace_row *> trace, tail, slice;
};

std::map<std::uint64_t, unit_rows> index_trace(const session_data &d)
{
    std::map<std::uint64_t, unit_rows> m;
    for (const auto &r : d.trace) {
        switch (r.part) {
        case trace_part::trace:
            m[r.unit].trace.push_back(&r);
            break;
        case trace_part::tail:
            m[r.unit].tail.push_back(&r);
            break;
        case trace_part::slice:
            m[r.unit].slice.push_back(&r);
            break;
        case trace_part::null_pre:
        case trace_part::pause:
        case trace_part::null_post:
            break;
        }
    }
    return m;
}

double slice_start_ms(int idx, const config &cfg)
{
    const double fine_n = cfg.slice_switch_ms / cfg.slice_fine_ms;
    return idx < fine_n ? idx * cfg.slice_fine_ms
                        : cfg.slice_switch_ms + (idx - fine_n) * cfg.slice_coarse_ms;
}

} // namespace

double f_hi_emp(const config &cfg, const session_data &d)
{
    std::vector<double> f;
    for (const auto &t : d.trials) {
        if (t.n == kSentinelN && t.kind == pause_kind::spin && t.pause_ms >= cfg.f_hi_emp_min_ms &&
            t.pre == pre_state::low && !t.first_offp) {
            f.push_back(t.first_ratio * d.std_open.frequency_hz);
        }
    }
    return med(f);
}

void summarise_traces(const config &cfg, const session_data &d, std::vector<summary_row> &rows)
{
    sink out(rows, cfg.bootstrap_reps);
    const double f_ref = d.std_open.frequency_hz;
    const double f_hi = f_hi_emp(cfg, d);
    const double tol = cfg.session.th.frequency_tol;
    const std::map<std::uint64_t, unit_rows> idx = index_trace(d);
    const unit_rows none_rows;
    auto rows_of = [&](const trial_row &t) -> const unit_rows & {
        const auto it = idx.find(t.unit);
        return it == idx.end() ? none_rows : it->second;
    };
    std::map<std::tuple<int, int, double, std::uint64_t>, std::vector<const trial_row *>> groups;
    for (const auto &t : d.trials) {
        groups[{t.phase, static_cast<int>(t.kind), t.pause_ms, t.n}].push_back(&t);
    }
    {
        summary_key k = key("Q1", "normalisers");
        out.stat(k, "f_ref_hz", f_ref);
        out.stat(k, "f_hi_emp_hz", f_hi);
        out.stat(k, "f_ref_over_f_hi_emp", f_ref / f_hi);
        // Checks that f_ref is the high level, for when f_hi_emp cannot be had: std_open's
        // upper batches, and how many phase-1 trials conditioning brought below kLowCut f_ref.
        std::vector<double> std_f;
        for (const auto &r : d.refs) {
            if (r.ref == "std" && r.phase == "open" && r.accepted) {
                std_f.push_back(r.rec.b.frequency_hz);
            }
        }
        const double p90 = quantile_nr(std_f, 0.9);
        out.stat(k, "std_open_p90_hz", p90, static_cast<double>(std_f.size()));
        out.stat(k, "f_ref_over_std_open_p90", f_ref / p90);
        double n1 = 0, low1 = 0;
        for (const auto &t : d.trials) {
            if (t.phase == 1) {
                ++n1;
                low1 += t.pre == pre_state::low ? 1 : 0;
            }
        }
        out.stat(k, "phase1_pre_low_share", n1 > 0 ? low1 / n1 : kNaN, n1);
    }
    for (const auto &g : groups) {
        const trial_row &t0 = *g.second.front();
        auto base = [&](const char *q, const char *table) {
            summary_key k = key(q, table);
            k.phase = phase_name(t0.phase);
            k.kind = name(t0.kind);
            k.pause_ms = t0.pause_ms;
            k.n = t0.n;
            k.band = band(t0.n);
            return k;
        };
        for (const char *pre : {"low", "all", "high"}) {
            std::vector<const trial_row *> ts;
            for (const trial_row *t : g.second) {
                if (std::string(pre) == "all" || std::string(name(t->pre)) == pre) {
                    ts.push_back(t);
                }
            }
            summary_key k = base("Q1", "first_batch");
            k.pre = pre;
            out.stat(k, "trials", static_cast<double>(ts.size()), static_cast<double>(ts.size()));
            if (std::string(pre) == "all") {
                std::vector<int> v;
                std::vector<std::uint64_t> c;
                for (const trial_row *t : ts) {
                    v.push_back(t->pre == pre_state::low ? 1 : 0);
                    c.push_back(clus(*t));
                }
                out.share(k, "pre_low", v, c);
            }
            for (int norm = 0; norm < 2; ++norm) {
                summary_key kn = k;
                kn.normaliser = norm == 0 ? "f_ref" : "f_hi_emp";
                const double scale = norm == 0 ? 1.0 : f_ref / f_hi;
                for (double thr : kFlag2Grid) {
                    std::vector<int> v;
                    std::vector<std::uint64_t> c;
                    for (const trial_row *t : ts) {
                        if (!std::isnan(t->first_ratio) && std::isfinite(scale)) {
                            v.push_back(within(t->first_ratio * scale, 1.0, thr) ? 1 : 0);
                            c.push_back(clus(*t));
                        }
                    }
                    kn.threshold = thr;
                    out.share(kn, "within", v, c);
                }
            }
            std::vector<double> ratio, cpc, cpc_corr, ns;
            for (const trial_row *t : ts) {
                ratio.push_back(t->first_ratio);
                cpc.push_back(t->first_cycles_per_call);
                cpc_corr.push_back(t->first_cycles_per_call_corr);
                ns.push_back(t->first_ns_per_call);
            }
            k.normaliser = "f_ref";
            out.stat(k, "ratio_median", med(ratio));
            out.stat(k, "cycles_per_call_median", med(cpc));
            out.stat(k, "cycles_per_call_corr_median", med(cpc_corr));
            out.stat(k, "ns_per_call_median", med(ns));
        }

        for (const char *pre : {"low", "all"}) {
            std::vector<const trial_row *> ts;
            for (const trial_row *t : g.second) {
                if (std::string(pre) == "all" || t->pre == pre_state::low) {
                    ts.push_back(t);
                }
            }
            // Onset: the first of two consecutive segments outside 2%.
            summary_key ko = base("Q1", "onset");
            ko.pre = pre;
            ko.threshold = tol;
            std::vector<double> on, on_work;
            std::vector<int> cens;
            std::vector<std::uint64_t> cc;
            for (const trial_row *t : ts) {
                if (!t->censored) {
                    on.push_back(t->onset_us / 1e3);
                    on_work.push_back(t->onset_work_us / 1e3);
                }
                cens.push_back(t->censored ? 1 : 0);
                cc.push_back(clus(*t));
            }
            out.stat(ko, "onset_ms_median", med(on), static_cast<double>(on.size()));
            out.stat(ko, "onset_ms_q25", quantile_nr(on, 0.25));
            out.stat(ko, "onset_ms_q75", quantile_nr(on, 0.75));
            out.stat(ko, "onset_work_ms_median", med(on_work));
            out.share(ko, "censored", cens, cc);

            // Bins of time since the pause (wall time at segment start, and work done).
            for (int basis = 0; basis < 2; ++basis) {
                const int nb = static_cast<int>(kBinEdgesMs.size()) - 1;
                std::vector<std::vector<int>> in(static_cast<std::size_t>(nb)),
                    below(static_cast<std::size_t>(nb));
                std::vector<std::vector<std::uint64_t>> cl(static_cast<std::size_t>(nb));
                std::vector<std::vector<double>> ratio(static_cast<std::size_t>(nb)),
                    cpc(static_cast<std::size_t>(nb)), ipc(static_cast<std::size_t>(nb));
                for (const trial_row *t : ts) {
                    for (const trace_row *r : rows_of(*t).trace) {
                        const int b = time_bin(basis == 0 ? r->since_pause_us / 1e3
                                                          : r->work_since_pause_us / 1e3);
                        if (b < 0 || r->b.m == 0) {
                            continue;
                        }
                        const std::size_t bi = static_cast<std::size_t>(b);
                        const double rr = r->b.frequency_hz / f_ref;
                        in[bi].push_back(within(rr, 1.0, tol) ? 1 : 0);
                        below[bi].push_back(rr < kLowCut ? 1 : 0);
                        cl[bi].push_back(clus(*t));
                        ratio[bi].push_back(rr);
                        cpc[bi].push_back(static_cast<double>(r->b.cycles) /
                                          static_cast<double>(r->b.m));
                        ipc[bi].push_back(r->b.cycles > 0 ? static_cast<double>(r->b.instructions) /
                                                                static_cast<double>(r->b.cycles)
                                                          : kNaN);
                    }
                }
                summary_key kb = base("Q1", "bins");
                kb.pre = pre;
                kb.bin_basis = basis == 0 ? "wall" : "work";
                kb.normaliser = "f_ref";
                double t50 = kNaN;
                for (int b = 0; b < nb; ++b) {
                    const std::size_t bi = static_cast<std::size_t>(b);
                    if (in[bi].empty()) {
                        continue;
                    }
                    kb.bin_lo_ms = kBinEdgesMs[bi];
                    kb.bin_hi_ms = kBinEdgesMs[bi + 1];
                    kb.threshold = tol;
                    out.share(kb, "within", in[bi], cl[bi]);
                    kb.threshold = kLowCut;
                    out.share(kb, "below_low_cut", below[bi], cl[bi]);
                    kb.threshold = kNaN;
                    out.stat(kb, "ratio_median", med(ratio[bi]),
                             static_cast<double>(ratio[bi].size()));
                    out.stat(kb, "cycles_per_call_median", med(cpc[bi]));
                    out.stat(kb, "ipc_median", med(ipc[bi]));
                    double outside = 0;
                    for (int x : in[bi]) {
                        outside += x == 0 ? 1 : 0;
                    }
                    if (std::isnan(t50) && outside / static_cast<double>(in[bi].size()) >= 0.5) {
                        t50 = kBinEdgesMs[bi];
                    }
                }
                summary_key kt = base("Q1", "t50");
                kt.pre = pre;
                kt.bin_basis = kb.bin_basis;
                kt.threshold = tol;
                out.stat(kt, "t50_bin_lo_ms", t50, static_cast<double>(ts.size()));
            }
        }

        // The pause's own clock.
        if (t0.kind != pause_kind::none) {
            summary_key k = base("Q1", "spin_clock");
            std::vector<double> ratio, actual;
            std::vector<int> off;
            std::vector<std::uint64_t> c;
            for (const trial_row *t : g.second) {
                ratio.push_back(t->pause_frequency_hz / f_ref);
                actual.push_back(t->pause_actual_us / 1e3);
                off.push_back(t->pause_offp ? 1 : 0);
                c.push_back(clus(*t));
            }
            out.stat(k, "pause_ratio_median", med(ratio), static_cast<double>(ratio.size()));
            out.stat(k, "pause_actual_ms_median", med(actual));
            out.share(k, "pause_offp", off, c);
        }

        // Q3: the sentinel workload's cycles and time per call at constant m over 0-16 ms.
        if (t0.n == kSentinelN) {
            for (int subset = 0; subset < 2; ++subset) {
                const int nb = time_bin(cfg.segment_switch_ms - 1e-9) + 1;
                std::vector<std::vector<double>> cpc(static_cast<std::size_t>(nb)),
                    corr(static_cast<std::size_t>(nb)), ns(static_cast<std::size_t>(nb)),
                    cpc_tail(static_cast<std::size_t>(nb)), ns_tail(static_cast<std::size_t>(nb));
                for (const trial_row *t : g.second) {
                    const unit_rows &ur = rows_of(*t);
                    std::vector<double> tc, tn;
                    for (const trace_row *r : ur.tail) {
                        if (r->b.m == t->m_probe && r->b.m > 0) {
                            tc.push_back(static_cast<double>(r->b.cycles) /
                                         static_cast<double>(r->b.m));
                            tn.push_back(r->ns_per_call);
                        }
                    }
                    const double tail_c = med(tc), tail_n = med(tn);
                    const double null_med = med({t->null_cycles_pre, t->null_cycles_post});
                    for (const trace_row *r : ur.trace) {
                        if (r->b.m != t->m_probe || r->b.m == 0) {
                            continue;
                        }
                        const int b = time_bin(r->since_pause_us / 1e3);
                        if (b < 0 || b >= nb) {
                            continue;
                        }
                        if (subset == 1 && !within(r->b.frequency_hz, f_ref, tol)) {
                            continue;
                        }
                        const std::size_t bi = static_cast<std::size_t>(b);
                        const double m = static_cast<double>(r->b.m);
                        const double c = static_cast<double>(r->b.cycles) / m;
                        cpc[bi].push_back(c);
                        corr[bi].push_back((static_cast<double>(r->b.cycles) - null_med) / m);
                        ns[bi].push_back(r->ns_per_call);
                        cpc_tail[bi].push_back(c / tail_c);
                        ns_tail[bi].push_back(r->ns_per_call / tail_n);
                    }
                }
                for (int b = 0; b < nb; ++b) {
                    const std::size_t bi = static_cast<std::size_t>(b);
                    if (cpc[bi].empty()) {
                        continue;
                    }
                    summary_key k = base("Q3", "sentinel_bins");
                    k.id = subset == 0 ? "all" : "high";
                    k.bin_basis = "wall";
                    k.bin_lo_ms = kBinEdgesMs[bi];
                    k.bin_hi_ms = kBinEdgesMs[bi + 1];
                    const double cnt = static_cast<double>(cpc[bi].size());
                    out.stat(k, "cycles_per_call_median", med(cpc[bi]), cnt);
                    out.stat(k, "cycles_per_call_corr_median", med(corr[bi]), cnt);
                    out.stat(k, "ns_per_call_median", med(ns[bi]), cnt);
                    out.stat(k, "cycles_over_ref", med(cpc[bi]) / d.cycles_ref, cnt);
                    out.stat(k, "ns_over_ref", med(ns[bi]) / d.std_open.sentinel_ns, cnt);
                    summary_key kt = k;
                    kt.table = "sentinel_bins_tail";
                    out.stat(kt, "cycles_over_own_tail", med(cpc_tail[bi]), cnt);
                    out.stat(kt, "ns_over_own_tail", med(ns_tail[bi]), cnt);
                }
            }
        }

        // Q2: per-call clock of the m = 1 workloads in band 3.
        if (band(t0.n) == 3 && t0.m_probe == 1) {
            for (int c = 0; c < 16; ++c) {
                std::vector<double> ratio;
                std::vector<int> w05, w1, w2;
                std::vector<std::uint64_t> cl;
                for (const trial_row *t : g.second) {
                    const unit_rows &ur = rows_of(*t);
                    if (static_cast<std::size_t>(c) >= ur.trace.size()) {
                        continue;
                    }
                    const double r = ur.trace[static_cast<std::size_t>(c)]->b.frequency_hz / f_ref;
                    ratio.push_back(r);
                    w05.push_back(within(r, 1.0, 0.005) ? 1 : 0);
                    w1.push_back(within(r, 1.0, 0.01) ? 1 : 0);
                    w2.push_back(within(r, 1.0, 0.02) ? 1 : 0);
                    cl.push_back(clus(*t));
                }
                if (ratio.empty()) {
                    continue;
                }
                summary_key k = base("Q2", "call_index");
                k.id = "call" + std::to_string(c);
                k.normaliser = "f_ref";
                out.stat(k, "ratio_median", med(ratio), static_cast<double>(ratio.size()));
                k.threshold = 0.005;
                out.share(k, "within", w05, cl);
                k.threshold = 0.01;
                out.share(k, "within", w1, cl);
                k.threshold = 0.02;
                out.share(k, "within", w2, cl);
            }
            for (int norm = 0; norm < 2; ++norm) {
                std::vector<double> hm, tm;
                for (const trial_row *t : g.second) {
                    const unit_rows &ur = rows_of(*t);
                    if (ur.trace.empty()) {
                        continue;
                    }
                    const trace_row &r0 = *ur.trace.front();
                    const double fh = norm == 0 ? f_ref : f_hi;
                    hm.push_back(high_ms_two_level(r0.ns_per_call / 1e6, r0.b.frequency_hz, fh,
                                                   kLowLevelRatio * fh));
                    tm.push_back(r0.ns_per_call / 1e6);
                }
                summary_key k = base("Q2", "call0_high_ms");
                k.normaliser = norm == 0 ? "f_ref" : "f_hi_emp";
                out.stat(k, "high_ms_median", med(hm), static_cast<double>(hm.size()));
                out.stat(k, "high_ms_q25", quantile_nr(hm, 0.25));
                out.stat(k, "high_ms_q75", quantile_nr(hm, 0.75));
                out.stat(k, "call_ms_median", med(tm));
            }
        }
    }

    // The pick (rule fixed in advance) and the labelled per-workload lines.
    std::set<std::uint64_t> workloads{cfg.pick_workload};
    for (const auto &c : cfg.spin_traces) {
        workloads.insert(c.n);
    }
    for (std::uint64_t n : workloads) {
        for (int low = 1; low >= 0; --low) {
            const std::vector<pick_cell> cells =
                pick_cells(d.trials, n, low == 1, tol, cfg.bootstrap_reps, kBootstrapSeed ^ n);
            for (const char *table : {"pick", "band3_pick"}) {
                const bool b3 = std::string(table) == "band3_pick";
                if (b3 && band(n) != 3) {
                    continue;
                }
                summary_key k = key(b3 ? "Q2" : "Q1", table);
                k.phase = "P1";
                k.kind = "spin";
                k.n = n;
                k.band = band(n);
                k.pre = low == 1 ? "low" : "all";
                k.threshold = tol;
                k.normaliser = "f_ref";
                k.id = (n == cfg.pick_workload && low == 1 && !b3) ? "pick" : "labelled";
                double trials = 0, grid_min = kNaN;
                std::vector<double> deffs;
                for (const auto &pc : cells) {
                    trials += pc.n;
                    grid_min = std::isnan(grid_min) ? pc.ms : std::min(grid_min, pc.ms);
                    deffs.push_back(pc.deff);
                    summary_key kc = k;
                    kc.pause_ms = pc.ms;
                    out.stat(kc, "cell_share", pc.p, pc.n);
                    out.stat(kc, "cell_lo_eff", pc.lo, pc.n);
                    out.stat(kc, "cell_n_eff", pc.n_eff, pc.n);
                    out.stat(kc, "cell_best_lo", best_lo(pc), pc.n);
                }
                out.stat(k, "pick_ms",
                         shortest_reliable(cells, cfg.pick_min_share, cfg.pick_min_lo), trials);
                // No data can put the pick below the floor: cells under it cannot reach min_lo
                // at their n_eff even with a share of 1.
                const double floor = pick_floor(cells, cfg.pick_min_lo);
                double n_eff_short = kNaN;
                for (const auto &pc : cells) {
                    if ((std::isnan(floor) || pc.ms < floor) && std::isfinite(pc.n_eff)) {
                        n_eff_short =
                            std::isnan(n_eff_short) ? pc.n_eff : std::max(n_eff_short, pc.n_eff);
                    }
                }
                out.stat(k, "pick_floor_ms", floor, trials);
                out.stat(k, "grid_min_ms", grid_min, static_cast<double>(cells.size()));
                out.stat(k, "n_eff_max_below_floor", n_eff_short);
                out.stat(k, "deff_median", med(deffs), static_cast<double>(cells.size()));
            }
        }
    }

    // Sliced spins: the spin's own clock over time.
    std::map<double, std::vector<const trial_row *>> sliced;
    for (const auto &t : d.trials) {
        if (t.kind == pause_kind::spin_sliced) {
            sliced[t.pause_ms].push_back(&t);
        }
    }
    for (const auto &kv : sliced) {
        std::map<double, std::vector<double>> ratio, power;
        std::vector<double> stays;
        std::vector<int> ends;
        std::vector<std::uint64_t> ends_c;
        for (const trial_row *t : kv.second) {
            const unit_rows &ur = rows_of(*t);
            double from = kNaN;
            for (std::size_t i = ur.slice.size(); i-- > 0;) {
                if (!within(ur.slice[i]->b.frequency_hz, f_ref, tol)) {
                    break;
                }
                from = slice_start_ms(ur.slice[i]->seg, cfg);
            }
            stays.push_back(from); // NaN when the last slice is outside
            ends.push_back(std::isnan(from) ? 0 : 1);
            ends_c.push_back(clus(*t));
            for (const trace_row *r : ur.slice) {
                const double st = slice_start_ms(r->seg, cfg);
                ratio[st].push_back(r->b.frequency_hz / f_ref);
                power[st].push_back(r->wall_us > 0 ? r->energy_nj / (r->wall_us * 1e3) : kNaN);
            }
        }
        summary_key k = key("Q1", "slices");
        k.kind = "sliced";
        k.pause_ms = kv.first;
        k.n = kSentinelN;
        k.band = band(kSentinelN);
        k.threshold = tol;
        // Over the trials that end within 2% only; ends_within gives their share of all.
        const std::vector<double> stays_f = finite(stays);
        out.stat(k, "stays_within_from_ms_median", med(stays_f),
                 static_cast<double>(stays_f.size()));
        out.share(k, "ends_within", ends, ends_c);
        k.threshold = kNaN;
        for (const auto &r : ratio) {
            summary_key ks = k;
            ks.bin_basis = "slice_start";
            ks.bin_lo_ms = r.first;
            out.stat(ks, "ratio_median", med(r.second), static_cast<double>(r.second.size()));
            out.stat(ks, "power_w_median", med(power[r.first]));
        }
    }
    out.finish();
}

namespace {

struct lb_view {
    const proc_row *first = nullptr, *last = nullptr;
    logical_batch lb;
};

std::map<std::pair<std::uint64_t, int>, lb_view> logical_batches(const session_data &d,
                                                                 const std::string &cond)
{
    std::map<std::pair<std::uint64_t, int>, lb_view> m;
    for (const auto &p : d.proc) {
        if (p.cond != cond) {
            continue;
        }
        lb_view &v = m[{p.unit, p.logical}];
        if (v.first == nullptr) {
            v.first = &p;
        }
        v.last = &p;
        v.lb.tries.push_back(try_outcome{p.f_ratio_ref, p.flags_ref});
        v.lb.accepted = p.accepted;
    }
    return m;
}

// The subsets a proc row belongs to: overall, its band, its id and its length.
struct subset {
    int band;
    std::string id;
    std::uint64_t n;
    bool operator<(const subset &o) const
    {
        return std::tie(band, id, n) < std::tie(o.band, o.id, o.n);
    }
};

std::vector<subset> subsets_of(const proc_row &p)
{
    return {{-1, "NA", 0}, {p.band, "NA", 0}, {-1, p.id, 0}, {p.band, "NA", p.n}};
}

summary_key proc_key(const char *table, const cond_spec &c, const subset &s)
{
    summary_key k = key("Q4", table);
    k.phase = "P1";
    k.cond = c.id;
    k.kind = name(c.kind);
    k.pause_ms = c.ms;
    k.where = name(c.where);
    k.band = s.band;
    k.id = s.id;
    k.n = s.n;
    return k;
}

// Accumulates one share per (stat, normaliser, threshold, subset).
class share_acc {
  public:
    void add(const std::string &stat, const std::string &norm, double thr, const proc_row &p,
             bool v)
    {
        for (const subset &s : subsets_of(p)) {
            add_to(stat, norm, thr, s, p.unit, v);
        }
    }
    // One subset only, clustered by unit.
    void add_to(const std::string &stat, const std::string &norm, double thr, const subset &s,
                std::uint64_t unit, bool v)
    {
        // NaN is unordered, so it never goes into a map key: -1 stands for "no threshold".
        const double key_thr = std::isnan(thr) ? -1.0 : thr;
        auto &c = m_[{stat, norm, key_thr, s}];
        c.v.push_back(v ? 1 : 0);
        c.c.push_back(unit);
    }
    void emit(sink &out, const char *table, const cond_spec &c) const
    {
        for (const auto &kv : m_) {
            summary_key k = proc_key(table, c, std::get<3>(kv.first));
            k.normaliser = std::get<1>(kv.first);
            k.threshold = std::get<2>(kv.first) < 0 ? kNaN : std::get<2>(kv.first);
            out.share(k, std::get<0>(kv.first), kv.second.v, kv.second.c);
        }
    }

  private:
    std::map<std::tuple<std::string, std::string, double, subset>, share_input> m_;
};

} // namespace

void summarise_proc(const config &cfg, const session_data &d, std::vector<summary_row> &rows)
{
    sink out(rows, cfg.bootstrap_reps);
    const double tol = cfg.session.th.frequency_tol;
    const double stol = cfg.session.th.sentinel_tol;
    double t_lo = kInf, t_hi = -kInf;
    for (const auto &p : d.proc) {
        if (std::isfinite(p.t0_us)) {
            t_lo = std::min(t_lo, p.t0_us);
            t_hi = std::max(t_hi, p.t0_us);
        }
    }
    for (std::size_t ci = 0; ci < cfg.conds.size(); ++ci) {
        const cond_spec &c = cfg.conds[ci];
        std::vector<const proc_row *> rs;
        for (const auto &p : d.proc) {
            if (p.cond == c.id) {
                rs.push_back(&p);
            }
        }
        if (rs.empty()) {
            continue;
        }
        const auto lbs = logical_batches(d, c.id);
        const subset overall{-1, "NA", 0};

        // Where a row stands against the spins: each sub-unit opens with a spin of
        // load_window_s, so round 0 try 0 of every part follows one, where fcp_aa opens a length
        // once (part 0). Round re-runs follow a spin in both. no_spin: rounds after another
        // round; aa_cadence: everything but the extra opening rounds of parts 1 and later.
        auto cadence_ids = [](const proc_row &p) {
            std::vector<std::string> ids;
            if (p.round > 0 && p.round_try == 0) {
                ids.push_back("no_spin");
            }
            if (!(p.part > 0 && p.round == 0 && p.round_try == 0)) {
                ids.push_back("aa_cadence");
            }
            return ids;
        };

        // First tries.
        share_acc first, bimodal, pos, thirds, cadence;
        std::map<subset, std::vector<double>> dev_f, dev_fs, dev_ns;
        for (const proc_row *p : rs) {
            if (p->batch_try != 0) {
                continue;
            }
            for (double thr : kFlag2Grid) {
                first.add("flag2", "ref", thr, *p, !within(p->f_ratio_ref, 1.0, thr));
                first.add("flag2", "std", thr, *p, !within(p->f_ratio_std, 1.0, thr));
            }
            first.add("flag1", "NA", kNaN, *p, (p->flags_ref & kFlagOffPCore) != 0);
            first.add("flag3", "NA", kNaN, *p, (p->flags_ref & kFlagContext) != 0);
            first.add("flag5", "NA", kNaN, *p, (p->flags_ref & kFlagPageout) != 0);
            const bool hi = within(p->f_ratio_ref, 1.0, tol);
            const bool lo = within(p->f_ratio_ref, kLowLevelRatio, tol);
            bimodal.add("near_high", "ref", tol, *p, hi);
            bimodal.add("near_low", "ref", tol, *p, lo);
            bimodal.add("between", "ref", tol, *p, !hi && !lo);
            proc_row q = *p;
            q.id = p->round == 0 ? "first_round" : "later_rounds";
            pos.add("flag2", "ref", tol, q, !within(p->f_ratio_ref, 1.0, tol));
            for (const std::string &id : cadence_ids(*p)) {
                for (int b : {-1, p->band}) {
                    cadence.add_to("flag2", "ref", tol, subset{b, id, 0}, p->unit,
                                   !within(p->f_ratio_ref, 1.0, tol));
                }
            }
            const double th =
                t_hi > t_lo ? std::floor(3 * (p->t0_us - t_lo) / (t_hi - t_lo)) : kNaN;
            if (std::isfinite(th)) {
                q.id = "third" + std::to_string(static_cast<int>(std::min(2.0, th)) + 1);
                thirds.add("flag2", "ref", tol, q, !within(p->f_ratio_ref, 1.0, tol));
            }
            for (const subset &s : subsets_of(*p)) {
                dev_f[s].push_back(std::fabs(p->f_ratio_ref - 1));
                dev_fs[s].push_back(std::fabs(p->f_ratio_std - 1));
                if (p->id == "sentinel") {
                    dev_ns[s].push_back(std::fabs(p->ns_ratio_ref - 1));
                }
            }
        }
        // Flag 6 on batch-clean round sentinels by the same positions.
        for (const proc_row *p : rs) {
            if (p->id != "sentinel" || (p->flags_ref & kBatchFlags) != 0) {
                continue;
            }
            std::vector<std::string> ids = cadence_ids(*p);
            ids.push_back(p->round == 0 ? "first_round" : "later_rounds");
            for (const std::string &id : ids) {
                cadence.add_to("flag6", "ref", stol, subset{-1, id, 0}, p->unit,
                               sentinel_off(p->ns_ratio_ref, 1.0, stol));
            }
        }
        first.emit(out, "proc_first_try", c);
        bimodal.emit(out, "proc_bimodal", c);
        pos.emit(out, "proc_round_pos", c);
        cadence.emit(out, "proc_round_pos", c);
        thirds.emit(out, "proc_thirds", c);
        for (const auto &kv : dev_f) {
            summary_key k = proc_key("proc_dev_quantiles", c, kv.first);
            k.normaliser = "ref";
            quantile_stats(out, k, "dev_f", kv.second);
            k.normaliser = "std";
            quantile_stats(out, k, "dev_f", dev_fs[kv.first]);
            if (!dev_ns[kv.first].empty()) {
                k.normaliser = "ref";
                quantile_stats(out, k, "dev_ns_sentinel", dev_ns[kv.first]);
            }
        }

        // Logical batches: after re-runs, replays, void-(b) and rescues.
        share_acc after, replay, voidb, rescue;
        for (const auto &kv : lbs) {
            const proc_row &p0 = *kv.second.first;
            const bool flagged = !kv.second.lb.accepted;
            after.add("flagged_after_reruns", "ref", tol, p0, flagged);
            voidb.add("void_b", "NA", kNaN, p0, flagged);
            if (!p0.accepted) {
                rescue.add("rescue", "NA", kNaN, p0, kv.second.lb.accepted);
            }
            if (p0.id == "sentinel") {
                const std::string &cause = kv.second.last->f6_cause;
                after.add("flag6", "ref", stol, p0, cause == "time" || cause == "extra");
            }
            for (double thr : kFlag2Grid) {
                const int r = replay_after_reruns(kv.second.lb, thr, tol);
                if (r >= 0) {
                    replay.add("flagged_after_reruns", "ref_replay", thr, p0, r == 1);
                }
            }
        }
        after.emit(out, "proc_after_reruns", c);
        replay.emit(out, "proc_replay", c);
        voidb.emit(out, "proc_void_b", c);
        rescue.emit(out, "proc_rescue", c);

        // Q3: round sentinels, judged on batch-clean tries.
        {
            share_acc f6;
            std::vector<double> ratio, ratio_std;
            for (const proc_row *p : rs) {
                if (p->id != "sentinel" || (p->flags_ref & kBatchFlags) != 0) {
                    continue;
                }
                ratio.push_back(p->ns_ratio_ref);
                ratio_std.push_back(p->ns_ratio_std);
                for (double thr : kFlag6Grid) {
                    f6.add("flag6", "ref", thr, *p, sentinel_off(p->ns_ratio_ref, 1.0, thr));
                    f6.add("flag6", "std", thr, *p, sentinel_off(p->ns_ratio_std, 1.0, thr));
                }
            }
            summary_key k = proc_key("round_sentinels", c, overall);
            k.q = "Q3";
            k.normaliser = "ref";
            quantile_stats(out, k, "ns_ratio", ratio);
            k.normaliser = "std";
            quantile_stats(out, k, "ns_ratio", ratio_std);
            f6.emit(out, "round_sentinels", c);
        }

        // Rounds and sub-units.
        {
            double kept = 0, reruns = 0, f4 = 0, f6t = 0, f6x = 0, wall = 0, tries = 0;
            for (const auto &r : d.rounds) {
                if (r.cond != c.id) {
                    continue;
                }
                ++tries;
                kept += r.round_ok ? 1 : 0;
                reruns += r.round_try > 0 ? 1 : 0;
                f4 += r.flag4 ? 1 : 0;
                f6t += r.flag6 && r.f6_cause == "time" ? 1 : 0;
                f6x += r.flag6 && r.f6_cause == "extra" ? 1 : 0;
                wall += r.wall_us;
            }
            int abandoned = 0, censored = 0;
            for (const auto &su : d.subunits) {
                if (su.cond == c.id) {
                    abandoned += su.r.abandoned ? 1 : 0;
                    censored += su.r.censored ? 1 : 0;
                }
            }
            summary_key k = proc_key("proc_rounds", c, overall);
            auto per = [&](double x) { return kept > 0 ? x / kept : kNaN; };
            out.stat(k, "rounds_kept", kept, tries);
            out.stat(k, "round_reruns_per_round", per(reruns), kept);
            out.stat(k, "flag4_per_round", per(f4), kept);
            out.stat(k, "flag6_time_per_round", per(f6t), kept);
            out.stat(k, "flag6_extra_per_round", per(f6x), kept);
            out.stat(k, "round_wall_ms_mean", tries > 0 ? wall / tries / 1e3 : kNaN, tries);
            out.stat(k, "abandoned_subunits", abandoned);
            out.stat(k, "censored_subunits", censored);
        }

        // Lengths with no missing cell, and a per length.
        {
            std::map<std::uint64_t, bool> clean;
            for (std::uint64_t n : c.lengths) {
                clean[n] = false;
            }
            std::map<std::uint64_t, int> parts;
            std::map<std::uint64_t, bool> bad;
            for (const auto &su : d.subunits) {
                if (su.cond != c.id) {
                    continue;
                }
                ++parts[su.n];
                if (su.r.censored || su.r.abandoned || su.r.rounds_done != su.rounds_planned) {
                    bad[su.n] = true;
                }
            }
            for (const auto &kv : lbs) {
                const proc_row &p0 = *kv.second.first;
                if (p0.id != "sentinel" && kv.second.last->round_ok && !kv.second.lb.accepted) {
                    bad[p0.n] = true;
                }
            }
            double n_clean = 0, n_any = 0;
            const int want_parts = static_cast<int>(cfg.subunit_rounds.size());
            for (auto &kv : clean) {
                if (parts[kv.first] == 0) {
                    continue;
                }
                ++n_any;
                kv.second = parts[kv.first] == want_parts && !bad[kv.first];
                n_clean += kv.second ? 1 : 0;
            }
            out.stat(proc_key("proc_lengths_clean", c, overall), "lengths_no_missing_cell", n_clean,
                     n_any);
            std::vector<double> abs_a;
            for (std::uint64_t n : c.lengths) {
                std::vector<double> plan_k, twin_k, plan_a, twin_a;
                for (const proc_row *p : rs) {
                    if (p->n != n || !p->accepted || p->id == "sentinel") {
                        continue;
                    }
                    (p->id == "twin" ? twin_a : plan_a).push_back(p->ns_per_call);
                    if (p->round_ok) {
                        (p->id == "twin" ? twin_k : plan_k).push_back(p->ns_per_call);
                    }
                }
                if (plan_a.empty() && twin_a.empty()) {
                    continue;
                }
                const subset s{band(n), "NA", n};
                const double a = log_ratio_of_medians(twin_k, plan_k);
                out.stat(proc_key("proc_a", c, s), "a_rounds", a,
                         static_cast<double>(std::min(plan_k.size(), twin_k.size())));
                out.stat(proc_key("proc_a", c, s), "a_all", log_ratio_of_medians(twin_a, plan_a),
                         static_cast<double>(std::min(plan_a.size(), twin_a.size())));
                if (std::isfinite(a)) {
                    abs_a.push_back(std::fabs(a));
                }
            }
            out.stat(proc_key("proc_a", c, overall), "mean_abs_a", mean(abs_a),
                     static_cast<double>(abs_a.size()));
        }

        // Lag-1 persistence of first-try flag 2, within each sub-unit in run order.
        {
            std::map<std::uint64_t, std::vector<bool>> seq;
            for (const proc_row *p : rs) {
                if (p->batch_try == 0) {
                    seq[p->unit].push_back(!within(p->f_ratio_ref, 1.0, tol));
                }
            }
            double af = 0, ac = 0, hf = 0, hc = 0;
            for (const auto &kv : seq) {
                const lag1_result l = lag1_shares(kv.second);
                af += l.n_after_flag;
                ac += l.n_after_clean;
                hf += std::isnan(l.after_flag) ? 0 : l.after_flag * l.n_after_flag;
                hc += std::isnan(l.after_clean) ? 0 : l.after_clean * l.n_after_clean;
            }
            summary_key k = proc_key("proc_lag1", c, overall);
            k.threshold = tol;
            out.stat(k, "p_flag_after_flag", af > 0 ? hf / af : kNaN, af);
            out.stat(k, "p_flag_after_clean", ac > 0 ? hc / ac : kNaN, ac);
        }

        // Wall time per batch.
        {
            std::vector<double> wall, pause;
            for (const proc_row *p : rs) {
                wall.push_back(p->rec.build_wall_us / 1e3);
                pause.push_back(p->rec.pause_actual_us / 1e3);
            }
            double total = 0;
            for (double w : wall) {
                total += std::isnan(w) ? 0 : w;
            }
            summary_key k = proc_key("proc_wall", c, overall);
            out.stat(k, "ms_per_batch", mean(wall), static_cast<double>(wall.size()));
            out.stat(k, "ms_per_logical_batch",
                     lbs.empty() ? kNaN : total / static_cast<double>(lbs.size()),
                     static_cast<double>(lbs.size()));
            out.stat(k, "pause_ms_mean", mean(pause));
            out.stat(k, "batches_per_logical",
                     lbs.empty()
                         ? kNaN
                         : static_cast<double>(rs.size()) / static_cast<double>(lbs.size()));
        }

        // Q2: the as-built band-3 timed batches.
        {
            share_acc w;
            std::map<subset, std::vector<double>> gap, ratio;
            for (const proc_row *p : rs) {
                if (p->band != 3 || p->id == "sentinel" || p->batch_try != 0) {
                    continue;
                }
                proc_row q = *p;
                const subset s{p->band, p->id, p->n};
                w.add("within", "ref", tol, q, within(p->f_ratio_ref, 1.0, tol));
                gap[s].push_back(p->rec.gap_est_us);
                ratio[s].push_back(p->f_ratio_ref);
            }
            w.emit(out, "asbuilt_band3", c);
            for (const auto &kv : gap) {
                summary_key k = proc_key("asbuilt_band3", c, kv.first);
                k.q = "Q2";
                out.stat(k, "gap_est_us_median", med(kv.second),
                         static_cast<double>(kv.second.size()));
                out.stat(k, "f_ratio_median", med(ratio[kv.first]));
            }
        }
    }
    // Q2's and Q3's tables share this function: fix their q.
    for (auto &r : rows) {
        if (r.key.table == "asbuilt_band3") {
            r.key.q = "Q2";
        } else if (r.key.table == "round_sentinels") {
            r.key.q = "Q3";
        }
    }
    out.finish();
}

void summarise_refs(const config &cfg, const session_data &d, std::vector<summary_row> &rows)
{
    sink out(rows, cfg.bootstrap_reps);
    auto find_ref = [&](const std::string &id, const std::string &phase) -> const ref_summary * {
        for (const auto &r : d.ref_summaries) {
            if (r.id == id && r.phase == phase) {
                return &r;
            }
        }
        return nullptr;
    };
    const ref_summary *std_open = find_ref("std", "open");
    std::vector<std::string> ids{"std"};
    for (const auto &c : cfg.conds) {
        if (c.kind != pause_kind::none && c.where != placement::none) {
            ids.push_back(c.id);
        }
    }
    for (const std::string &id : ids) {
        const ref_summary *o = find_ref(id, "open");
        const ref_summary *cl = find_ref(id, "close");
        summary_key k = key("Q3", "refs");
        k.cond = id;
        k.phase = "open";
        if (o != nullptr) {
            out.stat(k, "frequency_hz", o->frequency_hz, o->accepted);
            out.stat(k, "sentinel_ns", o->sentinel_ns, o->accepted);
            out.stat(k, "cycles_per_call", o->cycles_per_call, o->accepted);
            out.stat(k, "tries", o->tries);
            if (std_open != nullptr) {
                out.stat(k, "f_over_std", o->frequency_hz / std_open->frequency_hz);
                out.stat(k, "ns_over_std", o->sentinel_ns / std_open->sentinel_ns);
                out.stat(k, "cycles_over_std", o->cycles_per_call / std_open->cycles_per_call);
            }
        }
        if (o != nullptr && cl != nullptr) {
            summary_key kd = key("Q3", "refs_drift");
            kd.cond = id;
            kd.phase = "close";
            out.stat(kd, "f_close_over_open", cl->frequency_hz / o->frequency_hz);
            out.stat(kd, "ns_close_over_open", cl->sentinel_ns / o->sentinel_ns);
            out.stat(kd, "cycles_close_over_open", cl->cycles_per_call / o->cycles_per_call);
            out.stat(kd, "close_ok", cl->ok ? 1.0 : 0.0);
        }
    }
    out.finish();
}

namespace {

double adapter_w(const context_row &r)
{
    return std::isnan(r.adapter_watts_ips) ? r.adapter_watts_battery : r.adapter_watts_ips;
}

void context_stats(sink &out, summary_key k, const std::vector<const context_row *> &cs)
{
    std::vector<double> amps, watts, load, thermal, host;
    for (const context_row *r : cs) {
        amps.push_back(r->instant_amperage_ma);
        watts.push_back(adapter_w(*r));
        load.push_back(r->avg_system_load_interval);
        thermal.push_back(r->thermal_level);
        host.push_back(r->host_load);
    }
    const double n = static_cast<double>(cs.size());
    for (const auto &v :
         {std::make_pair("instant_amperage_ma", &amps), std::make_pair("adapter_w", &watts),
          std::make_pair("avg_system_load", &load)}) {
        const std::vector<double> f = finite(*v.second);
        out.stat(k, std::string(v.first) + "_min", quantile_nr(f, 0), n);
        out.stat(k, std::string(v.first) + "_median", med(f), n);
        out.stat(k, std::string(v.first) + "_max", quantile_nr(f, 1), n);
    }
    out.stat(k, "thermal_level_max", quantile_nr(finite(thermal), 1), n);
    out.stat(k, "host_load_max", quantile_nr(finite(host), 1), n);
    double negative = 0;
    for (double a : amps) {
        negative += a < 0 ? 1 : 0;
    }
    out.stat(k, "instant_amperage_negative", negative, n);
}

} // namespace

void summarise_context(const config &cfg, const session_data &d, std::vector<summary_row> &rows)
{
    sink out(rows, cfg.bootstrap_reps);
    // Phases in run order, then all samples.
    std::vector<std::pair<std::string, std::vector<const context_row *>>> by_phase;
    std::vector<const context_row *> all;
    for (const auto &r : d.context) {
        auto it = std::find_if(by_phase.begin(), by_phase.end(),
                               [&](const auto &kv) { return kv.first == r.phase; });
        if (it == by_phase.end()) {
            by_phase.push_back({r.phase, {}});
            it = by_phase.end() - 1;
        }
        it->second.push_back(&r);
        all.push_back(&r);
    }
    by_phase.push_back({"all", all});
    for (const auto &kv : by_phase) {
        summary_key k = key("Q5", "context_phase");
        k.phase = kv.first;
        context_stats(out, k, kv.second);
    }
    for (const auto &c : cfg.conds) {
        std::vector<const context_row *> cs;
        for (const auto &su : d.subunits) {
            if (su.cond != c.id) {
                continue;
            }
            for (int i : {su.ctx_before, su.ctx_after}) {
                if (i >= 0 && static_cast<std::size_t>(i) < d.context.size()) {
                    cs.push_back(&d.context[static_cast<std::size_t>(i)]);
                }
            }
        }
        if (cs.empty()) {
            continue;
        }
        summary_key k = key("Q5", "context_cond");
        k.cond = c.id;
        context_stats(out, k, cs);
    }
    // Energy per trial phase and per batch build.
    std::map<std::pair<int, std::uint64_t>, std::vector<const trial_row *>> tg;
    for (const auto &t : d.trials) {
        tg[{static_cast<int>(t.kind), t.n}].push_back(&t);
    }
    for (const auto &kv : tg) {
        summary_key k = key("Q5", "energy_groups");
        k.kind = name(static_cast<pause_kind>(kv.first.first));
        k.n = kv.first.second;
        k.band = band(k.n);
        auto emit = [&](const char *part, double trial_row::*field) {
            std::vector<double> v;
            double zero = 0;
            for (const trial_row *t : kv.second) {
                v.push_back(t->*field);
                zero += t->*field == 0 ? 1 : 0;
            }
            summary_key kp = k;
            kp.id = part;
            out.stat(kp, "energy_nj_median", med(v), static_cast<double>(v.size()));
            out.stat(kp, "zero_delta", zero, static_cast<double>(v.size()));
        };
        emit("tail", &trial_row::energy_tail_nj);
        emit("trace_0_4", &trial_row::energy_trace_0_4_nj);
        emit("trace_4_16", &trial_row::energy_trace_4_16_nj);
        emit("trace_16_end", &trial_row::energy_trace_16_end_nj);
    }
    for (const auto &c : cfg.conds) {
        std::vector<double> v;
        double zero = 0;
        for (const auto &p : d.proc) {
            if (p.cond == c.id) {
                const double en = energy_delta(p.rec.e0, p.rec.e1);
                v.push_back(en);
                zero += en == 0 ? 1 : 0;
            }
        }
        if (v.empty()) {
            continue;
        }
        summary_key k = key("Q5", "energy_groups");
        k.cond = c.id;
        k.id = "batch_build";
        out.stat(k, "energy_nj_median", med(v), static_cast<double>(v.size()));
        out.stat(k, "zero_delta", zero, static_cast<double>(v.size()));
    }
    // Per-cluster activity.
    for (int phase : {1, 2}) {
        std::vector<double> p, e;
        for (const auto &t : d.trials) {
            if (t.phase == phase) {
                p.push_back(t.p_other_busy);
                e.push_back(t.e_busy);
            }
        }
        if (p.empty()) {
            continue;
        }
        summary_key k = key("Q5", "percpu");
        k.phase = phase_name(phase);
        k.id = "trials";
        out.stat(k, "p_other_busy_median", med(p), static_cast<double>(p.size()));
        out.stat(k, "e_busy_median", med(e), static_cast<double>(e.size()));
        out.stat(k, "p_other_busy_max", quantile_nr(finite(p), 1));
    }
    for (const auto &c : cfg.conds) {
        std::vector<double> p, e;
        for (const auto &r : d.rounds) {
            if (r.cond == c.id) {
                p.push_back(r.p_other_busy);
                e.push_back(r.e_busy);
            }
        }
        if (p.empty()) {
            continue;
        }
        summary_key k = key("Q5", "percpu");
        k.cond = c.id;
        k.id = "rounds";
        out.stat(k, "p_other_busy_median", med(p), static_cast<double>(p.size()));
        out.stat(k, "e_busy_median", med(e), static_cast<double>(e.size()));
        out.stat(k, "p_other_busy_max", quantile_nr(finite(p), 1));
    }
    out.finish();
}

void summarise_cost(const config &cfg, const session_data &d, std::vector<summary_row> &rows)
{
    sink out(rows, cfg.bootstrap_reps);
    const double tol = cfg.session.th.frequency_tol;
    const double rounds_aa = static_cast<double>(kAaBatches) / 3.0;
    std::set<double> grid;
    for (const auto &c : cfg.spin_traces) {
        if (c.kind == pause_kind::spin) {
            grid.insert(c.ms);
        }
    }
    for (double ms : grid) {
        std::vector<double> actual;
        double outside = 0, n = 0;
        for (const auto &t : d.trials) {
            if (t.phase == 1 && t.kind == pause_kind::spin && t.pause_ms == ms) {
                actual.push_back(t.pause_actual_us / 1e3);
                if (!std::isnan(t.first_ratio)) {
                    ++n;
                    outside += within(t.first_ratio, 1.0, tol) ? 0 : 1;
                }
            }
        }
        summary_key k = key("Q6", "cost");
        k.kind = "spin";
        k.pause_ms = ms;
        const double pause = mean(actual);
        const double added = added_seconds(pause);
        out.stat(k, "mean_pause_ms", pause, static_cast<double>(actual.size()));
        out.stat(k, "added_s", added);
        out.stat(k, "added_h", added / 3600);
        out.stat(k, "added_s_nominal", added_seconds(ms));
        // Untested P: first-try shares under an assumption of independent re-runs.
        const double q = n > 0 ? outside / n : kNaN;
        const double mult = 1 + q + q * q + q * q * q;
        out.stat(k, "rerun_multiplier_independence", mult, n);
        out.stat(k, "added_s_independence", added * mult, n);
    }
    for (const auto &c : cfg.conds) {
        double batches = 0, pause_sum = 0, pause_n = 0, kept = 0, reruns = 0, wall = 0, tries = 0;
        std::set<std::pair<std::uint64_t, int>> logical;
        for (const auto &p : d.proc) {
            if (p.cond != c.id) {
                continue;
            }
            ++batches;
            logical.insert({p.unit, p.logical});
            if (!std::isnan(p.rec.pause_actual_us)) {
                pause_sum += p.rec.pause_actual_us / 1e3;
                ++pause_n;
            }
        }
        for (const auto &r : d.rounds) {
            if (r.cond == c.id) {
                ++tries;
                kept += r.round_ok ? 1 : 0;
                reruns += r.round_try > 0 ? 1 : 0;
                wall += r.wall_us;
            }
        }
        if (batches == 0) {
            continue;
        }
        summary_key k = key("Q6", "cost");
        k.cond = c.id;
        k.kind = name(c.kind);
        k.pause_ms = c.ms;
        k.where = name(c.where);
        const double mult = batches / static_cast<double>(logical.size());
        const double rr = kept > 0 ? reruns / kept : kNaN;
        const double round_wall_s = tries > 0 ? wall / tries / 1e6 : kNaN;
        const double pause = pause_n > 0 ? pause_sum / pause_n : 0.0;
        const double round_cost = rr * rounds_aa * (cfg.session.round_pause_s + round_wall_s);
        out.stat(k, "rerun_multiplier", mult, static_cast<double>(logical.size()));
        out.stat(k, "round_reruns_per_round", rr, kept);
        out.stat(k, "added_s_asbuilt", added_seconds(pause) * mult + round_cost);
        out.stat(k, "round_rerun_s", round_cost);
    }
    out.finish();
}

std::vector<summary_row> summarise(const config &cfg, const session_data &d)
{
    std::vector<summary_row> rows;
    summarise_traces(cfg, d, rows);
    summarise_refs(cfg, d, rows);
    summarise_proc(cfg, d, rows);
    summarise_context(cfg, d, rows);
    summarise_cost(cfg, d, rows);
    return rows;
}

// ---- The digest -------------------------------------------------------------------------------

namespace {

struct finder {
    const std::vector<summary_row> &rows;
    template <class Pred> const summary_row *operator()(Pred p) const
    {
        for (const auto &r : rows) {
            if (p(r)) {
                return &r;
            }
        }
        return nullptr;
    }
};

std::string share_text(const summary_row *r)
{
    if (r == nullptr) {
        return "NA";
    }
    return fmt(r->value, 3) + " (" + fmt(r->k, 0) + "/" + fmt(r->count, 0) + ") naive [" +
           fmt(r->s.naive.lo, 3) + ", " + fmt(r->s.naive.hi, 3) + "] cluster [" +
           fmt(r->s.cluster.lo, 3) + ", " + fmt(r->s.cluster.hi, 3) + "] eff [" +
           fmt(r->s.eff.lo, 3) + ", " + fmt(r->s.eff.hi, 3) + "] clusters " +
           std::to_string(r->s.clusters) + " deff " + fmt(r->s.deff, 2) +
           (r->s.deff_pooled ? " (pooled)" : "");
}

std::string val(const summary_row *r, int decimals = 4)
{
    return r == nullptr ? "NA" : fmt(r->value, decimals);
}

// The digest's cautions about f_ref (descriptive only).
constexpr double kRefCautionPreLow = 0.5; // phase-1 pre-low share below this
constexpr double kRefCautionP90 = 0.98;   // f_ref over std_open's 90th percentile below this

std::string ms_text(double ms)
{
    return std::isnan(ms) ? "none on the grid" : fmt(ms, 0) + " ms";
}

std::string lengths_text(const std::vector<std::uint64_t> &ns)
{
    std::string out;
    for (std::size_t i = 0; i < ns.size(); ++i) {
        out += (i == 0 ? "" : i + 1 == ns.size() ? " and " : ", ") + u64s(ns[i]);
    }
    return out;
}

std::string share_short(const summary_row *r)
{
    return r == nullptr ? "NA"
                        : fmt(r->value, 3) + " (" + fmt(r->k, 0) + "/" + fmt(r->count, 0) + ")";
}

// What the cells let a pick be whatever the data: its floor, and the cells' median deff.
std::string reach_text(const finder &find, const summary_row &pick, double min_lo)
{
    auto same = [&](const char *stat) {
        return find([&](const summary_row &r) {
            return r.key.table == pick.key.table && r.key.n == pick.key.n &&
                   r.key.pre == pick.key.pre && r.key.id == pick.key.id &&
                   std::isnan(r.key.pause_ms) && r.stat == stat;
        });
    };
    const summary_row *floor = same("pick_floor_ms");
    const summary_row *grid_min = same("grid_min_ms");
    const summary_row *n_eff = same("n_eff_max_below_floor");
    const summary_row *deff = same("deff_median");
    std::string t = "; median cell deff " + val(deff, 2);
    if (floor == nullptr || grid_min == nullptr || std::isnan(grid_min->value)) {
        return t; // no cells
    }
    const std::string bound = fmt(min_lo, 2);
    if (std::isnan(floor->value)) {
        t += "; no pick is possible here whatever the data: the longest P's cell cannot reach "
             "the " +
             bound + " bound at its n_eff (largest n_eff " + val(n_eff, 1) + ")";
    } else if (floor->value > grid_min->value) {
        t += "; cells below " + fmt(floor->value, 0) + " ms cannot reach the " + bound +
             " bound at their n_eff (at most " + val(n_eff, 1) +
             "), so this pick cannot be below " + fmt(floor->value, 0) + " ms whatever the data";
    } else {
        t += "; every cell can reach the bound";
    }
    return t;
}

} // namespace

std::vector<std::string> digest(const config &cfg, const session_data &d,
                                const std::vector<summary_row> &rows)
{
    std::vector<std::string> out;
    const finder find{rows};
    const double tol = cfg.session.th.frequency_tol;
    out.push_back("digest: diagnostic only, no pass/fail, no coverage verdict");
    auto normaliser = [&](const char *stat) {
        return find(
            [&](const summary_row &r) { return r.key.table == "normalisers" && r.stat == stat; });
    };
    const summary_row *p90 = normaliser("std_open_p90_hz");
    const summary_row *pre_low = normaliser("phase1_pre_low_share");
    out.push_back("f_ref " + fmt(d.std_open.frequency_hz / 1e9, 4) + " GHz (std_open), f_hi_emp " +
                  fmt(f_hi_emp(cfg, d) / 1e9, 4) +
                  " GHz, std_open's accepted batches' 90th "
                  "percentile " +
                  (p90 == nullptr ? std::string("NA") : fmt(p90->value / 1e9, 4)) +
                  " GHz, phase-1 trials pre-low " + val(pre_low, 3));

    // Q1.
    out.push_back("Q1 first batch after the pause; share within 2% of f_ref with naive, cluster "
                  "and effective-n intervals:");
    std::set<std::tuple<int, std::uint64_t, std::string, double>> groups;
    for (const auto &t : d.trials) {
        groups.insert({t.phase, t.n, name(t.kind), t.pause_ms});
    }
    for (const auto &g : groups) {
        const std::string ph = phase_name(std::get<0>(g));
        auto is = [&](const summary_row &r, const char *table, const char *pre) {
            return r.key.table == table && r.key.phase == ph && r.key.n == std::get<1>(g) &&
                   r.key.kind == std::get<2>(g) && r.key.pause_ms == std::get<3>(g) &&
                   r.key.pre == pre;
        };
        const summary_row *trials = find([&](const summary_row &r) {
            return is(r, "first_batch", "all") && r.stat == "trials";
        });
        const summary_row *prelow = find([&](const summary_row &r) {
            return is(r, "first_batch", "all") && r.stat == "pre_low";
        });
        const summary_row *low = find([&](const summary_row &r) {
            return is(r, "first_batch", "low") && r.stat == "within" &&
                   r.key.normaliser == "f_ref" && r.key.threshold == tol;
        });
        const summary_row *all = find([&](const summary_row &r) {
            return is(r, "first_batch", "all") && r.stat == "within" &&
                   r.key.normaliser == "f_ref" && r.key.threshold == tol;
        });
        const summary_row *ratio = find([&](const summary_row &r) {
            return is(r, "first_batch", "all") && r.stat == "ratio_median";
        });
        const summary_row *cpc = find([&](const summary_row &r) {
            return is(r, "first_batch", "all") && r.stat == "cycles_per_call_median";
        });
        const summary_row *onset = find([&](const summary_row &r) {
            return is(r, "onset", "all") && r.stat == "onset_ms_median";
        });
        const summary_row *t50 = find(
            [&](const summary_row &r) { return is(r, "t50", "all") && r.key.bin_basis == "wall"; });
        out.push_back("  " + ph + " n " + u64s(std::get<1>(g)) + " " + std::get<2>(g) + " " +
                      fmt(std::get<3>(g), 0) + " ms: trials " + val(trials, 0) + ", pre-low " +
                      val(prelow, 3) + "; pre-low " + share_text(low) + "; all " + share_text(all) +
                      "; ratio " + val(ratio) + ", cycles/call " + val(cpc, 0) + ", onset median " +
                      val(onset, 2) + " ms, t50 " + val(t50, 2) + " ms");
    }
    const summary_row *pick = find([&](const summary_row &r) {
        return r.key.table == "pick" && r.key.id == "pick" && r.stat == "pick_ms";
    });
    out.push_back("Q1 pick (rule fixed in advance: workload " + u64s(cfg.pick_workload) +
                  ", pre-low trials, the shortest spin P whose first-batch share within 2% is at "
                  "least " +
                  fmt(cfg.pick_min_share, 2) +
                  " with an effective-n Wilson lower bound of at "
                  "least " +
                  fmt(cfg.pick_min_lo, 2) + ", at that P and every longer P): " +
                  ms_text(pick != nullptr ? pick->value : kNaN) +
                  (pick != nullptr ? reach_text(find, *pick, cfg.pick_min_lo) : std::string()));
    for (const auto &r : rows) {
        if (r.key.table == "pick" && r.key.id == "labelled" && r.stat == "pick_ms") {
            out.push_back("  labelled: workload " + u64s(r.key.n) + ", " +
                          (r.key.pre == "low" ? "pre-low" : "all trials") + ": " +
                          ms_text(r.value) + reach_text(find, r, cfg.pick_min_lo));
        }
    }
    for (const auto &c : cfg.conds) {
        if (c.kind == pause_kind::none) {
            continue;
        }
        const summary_row *s = find([&](const summary_row &r) {
            return r.key.table == "proc_first_try" && r.key.cond == c.id && r.stat == "flag2" &&
                   r.key.normaliser == "ref" && r.key.threshold == tol && r.key.band < 0 &&
                   r.key.id == "NA" && r.key.n == 0;
        });
        out.push_back("  beside: Q4 as-built first-try flag-2 share at 2%, " + c.id + ": " +
                      share_text(s));
    }

    // Q2.
    out.push_back("Q2 band-3 workloads (m = 1): call 0 and call 1 against f_ref, call 0's "
                  "high-clock ms by the two-level model:");
    for (const auto &g : groups) {
        if (band(std::get<1>(g)) != 3) {
            continue;
        }
        const std::string ph = phase_name(std::get<0>(g));
        auto is = [&](const summary_row &r, const char *table) {
            return r.key.table == table && r.key.phase == ph && r.key.n == std::get<1>(g) &&
                   r.key.kind == std::get<2>(g) && r.key.pause_ms == std::get<3>(g);
        };
        const summary_row *c0 = find([&](const summary_row &r) {
            return is(r, "call_index") && r.key.id == "call0" && r.stat == "ratio_median";
        });
        const summary_row *c0w = find([&](const summary_row &r) {
            return is(r, "call_index") && r.key.id == "call0" && r.stat == "within" &&
                   r.key.threshold == tol;
        });
        const summary_row *c1 = find([&](const summary_row &r) {
            return is(r, "call_index") && r.key.id == "call1" && r.stat == "ratio_median";
        });
        const summary_row *hm = find([&](const summary_row &r) {
            return is(r, "call0_high_ms") && r.key.normaliser == "f_ref" &&
                   r.stat == "high_ms_median";
        });
        const summary_row *cm = find([&](const summary_row &r) {
            return is(r, "call0_high_ms") && r.key.normaliser == "f_ref" &&
                   r.stat == "call_ms_median";
        });
        out.push_back("  " + ph + " n " + u64s(std::get<1>(g)) + " " + std::get<2>(g) + " " +
                      fmt(std::get<3>(g), 0) + " ms: call0 ratio " + val(c0) + ", within 2% " +
                      val(c0w, 3) + ", call1 ratio " + val(c1) + ", call0 high " + val(hm, 2) +
                      " of " + val(cm, 2) + " ms");
    }
    for (const auto &r : rows) {
        if (r.key.table == "spin_clock" && r.stat == "pause_ratio_median" &&
            r.key.n == kSentinelN) {
            out.push_back("  the pause's own clock: " + r.key.phase + " " + r.key.kind + " " +
                          fmt(r.key.pause_ms, 0) + " ms ratio " + fmt(r.value, 4));
        }
        if (r.key.table == "slices" && r.stat == "stays_within_from_ms_median") {
            const summary_row *ends = find([&](const summary_row &x) {
                return x.key.table == "slices" && x.stat == "ends_within" &&
                       x.key.pause_ms == r.key.pause_ms;
            });
            out.push_back("  sliced spin " + fmt(r.key.pause_ms, 0) + " ms: within 2% from " +
                          fmt(r.value, 1) + " ms on (median of the " + fmt(r.count, 0) + " of " +
                          (ends == nullptr ? std::string("NA") : fmt(ends->count, 0)) +
                          " trials that end within 2%)");
        }
        if (r.key.table == "band3_pick" && r.stat == "pick_ms") {
            out.push_back("  band-3 pick, labelled: workload " + u64s(r.key.n) + ", " +
                          (r.key.pre == "low" ? "pre-low" : "all trials") + ": " +
                          ms_text(r.value) + reach_text(find, r, cfg.pick_min_lo));
        }
    }

    // Q3.
    out.push_back("Q3 sentinel workload (1024, constant m) by time since the pause: cycles and "
                  "ns per call, all segments:");
    for (double p : {0.0, 10.0, 100.0, 1000.0}) {
        std::string line = "  P1 " + fmt(p, 0) + " ms:";
        bool any = false;
        for (const auto &r : rows) {
            if (r.key.table == "sentinel_bins" && r.key.phase == "P1" && r.key.pause_ms == p &&
                r.key.id == "all" && r.stat == "cycles_per_call_median" &&
                (r.key.kind == "spin" || r.key.kind == "none")) {
                const summary_row *ns = find([&](const summary_row &x) {
                    return x.key.table == "sentinel_bins" && x.key.phase == "P1" &&
                           x.key.pause_ms == p && x.key.id == "all" &&
                           x.key.bin_lo_ms == r.key.bin_lo_ms && x.stat == "ns_per_call_median";
                });
                line += " [" + fmt(r.key.bin_lo_ms, 2) + "," + fmt(r.key.bin_hi_ms, 2) + ") " +
                        fmt(r.value, 0) + "/" + val(ns, 1);
                any = true;
            }
        }
        if (any) {
            out.push_back(line);
        }
    }
    for (const auto &r : rows) {
        if (r.key.table == "refs" && r.stat == "f_over_std" && r.key.cond != "std") {
            const summary_row *ns = find([&](const summary_row &x) {
                return x.key.table == "refs" && x.key.cond == r.key.cond && x.stat == "ns_over_std";
            });
            const summary_row *cy = find([&](const summary_row &x) {
                return x.key.table == "refs" && x.key.cond == r.key.cond &&
                       x.stat == "cycles_over_std";
            });
            out.push_back("  ref " + r.key.cond + " / std_open: f " + fmt(r.value, 4) + ", ns " +
                          val(ns) + ", cycles " + val(cy));
        }
    }

    // Q4.
    out.push_back("Q4 the candidate procedure, one row per condition (control first); shares "
                  "of first tries against the condition's own reference:");
    for (const auto &c : cfg.conds) {
        auto one = [&](const char *table, const char *stat, const char *norm, double thr, int b,
                       const std::string &id) {
            return find([&](const summary_row &r) {
                return r.key.table == table && r.key.cond == c.id && r.stat == stat &&
                       r.key.normaliser == norm &&
                       (std::isnan(thr) ? std::isnan(r.key.threshold) : r.key.threshold == thr) &&
                       r.key.band == b && r.key.id == id && r.key.n == 0;
            });
        };
        if (one("proc_first_try", "flag2", "ref", tol, -1, "NA") == nullptr) {
            continue;
        }
        const reference &ref = d.cond_refs.size() == cfg.conds.size()
                                   ? d.cond_refs[static_cast<std::size_t>(&c - cfg.conds.data())]
                                   : d.std_open;
        std::string line = "  " + c.id + " (ref " + fmt(ref.frequency_hz / 1e9, 4) +
                           " GHz): flag 2 " +
                           share_text(one("proc_first_try", "flag2", "ref", tol, -1, "NA"));
        out.push_back(line);
        std::string ids = "    by id:";
        for (const char *id : {"sentinel", "plan", "twin"}) {
            ids += std::string(" ") + id + " " +
                   val(one("proc_first_try", "flag2", "ref", tol, -1, id), 3);
        }
        ids += "; by band:";
        for (int b = 0; b < 4; ++b) {
            ids += " " + std::to_string(b) + " " +
                   val(one("proc_first_try", "flag2", "ref", tol, b, "NA"), 3);
        }
        out.push_back(ids);
        {
            const double stol = cfg.session.th.sentinel_tol;
            auto at = [&](const char *stat, double thr, const char *id) {
                return share_short(one("proc_round_pos", stat, "ref", thr, -1, id));
            };
            out.push_back("    cadence: first-try flag 2 at 2%, no spin just before " +
                          at("flag2", tol, "no_spin") + "; as fcp_aa would see it " +
                          at("flag2", tol, "aa_cadence") + "; first rounds " +
                          at("flag2", tol, "first_round") + ", later rounds " +
                          at("flag2", tol, "later_rounds") +
                          "; flag 6 at 3%, no spin just before " + at("flag6", stol, "no_spin") +
                          ", as fcp_aa would see it " + at("flag6", stol, "aa_cadence") +
                          "; each length runs " + std::to_string(cfg.subunit_rounds.size()) +
                          " sub-units here, each opening with a " + fmt(cfg.session.load_window_s) +
                          " s spin, where fcp_aa opens a length once");
        }
        const summary_row *f6r =
            one("round_sentinels", "flag6", "ref", cfg.session.th.sentinel_tol, -1, "NA");
        const summary_row *f6s =
            one("round_sentinels", "flag6", "std", cfg.session.th.sentinel_tol, -1, "NA");
        out.push_back("    flag 6 (clean round sentinels, 3%) against ref " + val(f6r, 3) +
                      ", against std " + val(f6s, 3) + "; void-(b) " +
                      val(one("proc_void_b", "void_b", "NA", kNaN, -1, "NA"), 3) + "; rescue " +
                      val(one("proc_rescue", "rescue", "NA", kNaN, -1, "NA"), 3));
        out.push_back(
            "    round re-runs per kept round " +
            val(one("proc_rounds", "round_reruns_per_round", "NA", kNaN, -1, "NA"), 3) +
            " (flag 4 " + val(one("proc_rounds", "flag4_per_round", "NA", kNaN, -1, "NA"), 3) +
            ", flag-6 time " +
            val(one("proc_rounds", "flag6_time_per_round", "NA", kNaN, -1, "NA"), 3) +
            ", flag-6 extra " +
            val(one("proc_rounds", "flag6_extra_per_round", "NA", kNaN, -1, "NA"), 3) +
            "); lengths with no missing cell " +
            val(one("proc_lengths_clean", "lengths_no_missing_cell", "NA", kNaN, -1, "NA"), 0) +
            " of " + std::to_string(c.lengths.size()) +
            " (a plain count, not a verdict); mean |a| " +
            val(one("proc_a", "mean_abs_a", "NA", kNaN, -1, "NA"), 5) + "; ms per batch " +
            val(one("proc_wall", "ms_per_batch", "NA", kNaN, -1, "NA"), 2));
        std::string a = "    a per length:";
        for (std::uint64_t n : c.lengths) {
            const summary_row *r = find([&](const summary_row &x) {
                return x.key.table == "proc_a" && x.key.cond == c.id && x.key.n == n &&
                       x.stat == "a_rounds";
            });
            a += " " + u64s(n) + " " + val(r, 5);
        }
        out.push_back(a);
    }

    // Q5.
    out.push_back("Q5 power and load context (min/median/max):");
    bool negative = false;
    for (const auto &r : rows) {
        if (r.key.table != "context_phase" || r.stat != "instant_amperage_ma_median") {
            continue;
        }
        auto st = [&](const char *s) {
            return val(find([&](const summary_row &x) {
                           return x.key.table == "context_phase" && x.key.phase == r.key.phase &&
                                  x.stat == s;
                       }),
                       1);
        };
        out.push_back("  " + r.key.phase + ": InstantAmperage " + st("instant_amperage_ma_min") +
                      "/" + st("instant_amperage_ma_median") + "/" + st("instant_amperage_ma_max") +
                      " mA; adapter W " + st("adapter_w_min") + "/" + st("adapter_w_median") + "/" +
                      st("adapter_w_max") + "; average SystemLoad " + st("avg_system_load_min") +
                      "/" + st("avg_system_load_median") + "/" + st("avg_system_load_max") +
                      "; thermal level max " + st("thermal_level_max") + "; host load max " +
                      st("host_load_max"));
        const summary_row *neg = find([&](const summary_row &x) {
            return x.key.table == "context_phase" && x.key.phase == r.key.phase &&
                   x.stat == "instant_amperage_negative";
        });
        negative = negative || (neg != nullptr && neg->value > 0);
    }
    if (negative) {
        out.push_back("  CAUTION: InstantAmperage was below 0 at least once (the battery drained)");
    }
    const double fh = f_hi_emp(cfg, d);
    if (std::isfinite(fh) && std::fabs(d.std_open.frequency_hz / fh - 1) > 0.01) {
        out.push_back("  CAUTION: f_ref is more than 1% off f_hi_emp");
    }
    // f_ref on the low level would leave f_hi_emp NA (no trial reads pre-low), so it is checked
    // two more ways.
    if (!std::isfinite(fh)) {
        out.push_back("  CAUTION: f_hi_emp is NA (no pre-low " + u64s(kSentinelN) +
                      " trial after a spin of " + fmt(cfg.f_hi_emp_min_ms, 0) +
                      " ms or more), so f_ref was not checked against the high level");
    }
    if (pre_low != nullptr && pre_low->value < kRefCautionPreLow) {
        out.push_back("  CAUTION: only " + fmt(pre_low->value, 3) +
                      " of the phase-1 trials were pre-low (fewer than half): f_ref may sit on "
                      "the low level, and the shares within 2% of f_ref would then count "
                      "high-clock batches as off");
    }
    const summary_row *over_p90 = normaliser("f_ref_over_std_open_p90");
    if (over_p90 != nullptr && over_p90->value < kRefCautionP90) {
        out.push_back("  CAUTION: f_ref is below " + fmt(kRefCautionP90, 2) +
                      " of the 90th percentile of std_open's accepted batch frequencies (" +
                      fmt(p90->value / 1e9, 4) + " GHz): std_open's median may be the low level");
    }
    if (d.failed_resets > 0) {
        out.push_back("  CAUTION: " + std::to_string(d.failed_resets) + " phase-2 resets failed");
    }
    if (d.censored_subunits > 0) {
        out.push_back("  CAUTION: " + std::to_string(d.censored_subunits) +
                      " sub-units were censored by their cap");
    }
    if (d.stopped_early) {
        out.push_back("  CAUTION: the guard stopped scheduling early");
    }

    // Q6.
    std::string cost = "Q6 cost added to a full A/A (" + u64s(kAaBatches) +
                       " batches, before re-runs), measured pause:";
    for (const auto &r : rows) {
        if (r.key.table == "cost" && r.stat == "added_s" && r.key.cond == "NA") {
            cost += " P" + fmt(r.key.pause_ms, 0) + " " + fmt(r.value, 0) + " s";
        }
    }
    out.push_back(cost);
    for (const auto &r : rows) {
        if (r.key.table == "cost" && r.stat == "added_s_asbuilt") {
            const summary_row *m = find([&](const summary_row &x) {
                return x.key.table == "cost" && x.key.cond == r.key.cond &&
                       x.stat == "rerun_multiplier";
            });
            out.push_back("  as built, " + r.key.cond + ": " + fmt(r.value, 0) + " s (" +
                          fmt(r.value / 3600, 2) + " h) with re-runs (x" + val(m, 3) +
                          " batches per logical batch, plus round re-runs)");
        }
    }

    // What has as-built data.
    std::map<double, std::pair<std::set<std::string>, std::vector<std::uint64_t>>> asbuilt;
    std::vector<std::uint64_t> control_lengths;
    for (const auto &c : cfg.conds) {
        if (c.kind == pause_kind::none) {
            control_lengths = c.lengths;
            continue;
        }
        auto &a = asbuilt[c.ms];
        a.first.insert(c.where == placement::before_make ? "A" : "B");
        if (a.second.empty() || c.lengths.size() < a.second.size()) {
            a.second = c.lengths;
        }
    }
    std::string ab = "as-built data exist only for ";
    std::size_t i = 0;
    for (const auto &kv : asbuilt) {
        std::string pl;
        for (const auto &s : kv.second.first) {
            pl += (pl.empty() ? "" : " and ") + s;
        }
        ab += (i == 0                    ? ""
               : i + 1 == asbuilt.size() ? ", and "
                                         : ", ") +
              std::string("P") + fmt(kv.first, 0) + " under " + pl;
        if (kv.second.second != control_lengths) {
            ab += " on " + lengths_text(kv.second.second);
        }
        ++i;
    }
    out.push_back(ab);
    out.push_back("diagnostic only, no pass/fail, no coverage verdict");
    return out;
}

// ---- config.tsv -------------------------------------------------------------------------------

std::vector<std::pair<std::string, std::string>> config_lines(const config &cfg, const schedule &s,
                                                              const estimate &est)
{
    std::vector<std::pair<std::string, std::string>> kv;
    auto add = [&](const std::string &k, const std::string &v) { kv.emplace_back(k, v); };
    auto list = [](const auto &xs, int decimals = -1) {
        std::string out;
        for (const auto &x : xs) {
            out += (out.empty() ? "" : ",") + fmt(static_cast<double>(x), decimals);
        }
        return out;
    };
    auto cells = [](const std::vector<trace_cell> &cs) {
        std::string out;
        for (const auto &c : cs) {
            out += (out.empty() ? "" : ",") + u64s(c.n) + ":" + name(c.kind) + ":" + fmt(c.ms, 0) +
                   "x" + std::to_string(c.reps);
        }
        return out;
    };
    add("tool", "fcp_clockdiag");
    add("mode", cfg.mode == run_mode::smoke ? "smoke" : "full");
    add("seed", hex64(cfg.seed));
    add("schedule_seed", hex64(cfg.seed ^ kScheduleSalt));
    add("unit_salt", hex64(kUnitSalt));
    add("bootstrap_seed", hex64(kBootstrapSeed));
    add("lengths_sha256", std::string(builtin_lengths_sha256()));
    const length_table &table = length_table::builtin();
    std::string ls, em;
    for (std::uint64_t n : timed_lengths(cfg)) {
        ls += (ls.empty() ? "" : ",") + u64s(n) + ":" + split_name(table.of(n));
        const length_info *l = find_length(n);
        em += (em.empty() ? "" : ",") + u64s(n) + ":" +
              (l == nullptr ? std::string("NA")
                            : u64s(l->m_r3) + "/" + u64s(l->m_r4) + "/" + u64s(l->m_r5));
    }
    add("lengths", ls);
    add("expected_m", em);
    add("frequency_tol", fmt(cfg.session.th.frequency_tol));
    add("sentinel_tol", fmt(cfg.session.th.sentinel_tol));
    add("max_csw", u64s(cfg.session.th.max_csw));
    add("max_host_load", fmt(cfg.session.th.max_host_load));
    add("rounds", std::to_string(cfg.session.rounds));
    add("subunit_rounds", list(cfg.subunit_rounds, 0));
    add("max_reruns", std::to_string(cfg.session.max_reruns));
    add("round_pause_s", fmt(cfg.session.round_pause_s));
    add("load_window_s", fmt(cfg.session.load_window_s));
    add("batch_pause_s",
        fmt(cfg.session.batch_pause_s) +
            " (only the std reference overrides it, to 0; the conditions use their own pause)");
    add("probe_pause_s",
        fmt(cfg.session.probe_pause_s) + " (only the std reference overrides it, to 0)");
    add("low_level_ratio", fmt(kLowLevelRatio));
    add("low_cut", fmt(kLowCut));
    add("flag2_grid", list(kFlag2Grid));
    add("flag6_grid", list(kFlag6Grid));
    add("quantiles", list(kQuantiles));
    add("bins_ms", list(kBinEdgesMs));
    add("block_s", fmt(cfg.block_s));
    add("bootstrap_reps", std::to_string(cfg.bootstrap_reps));
    add("ref_cautions", "phase-1 pre-low share < " + fmt(kRefCautionPreLow) +
                            ", f_ref / std_open accepted p90 < " + fmt(kRefCautionP90) +
                            ", f_hi_emp NA, |f_ref / f_hi_emp - 1| > 0.01 (digest only)");
    add("pick_rule", "workload " + u64s(cfg.pick_workload) +
                         ", pre_state low, first segment within frequency_tol of f_ref, "
                         "min_share " +
                         fmt(cfg.pick_min_share) + ", min_lo " + fmt(cfg.pick_min_lo) +
                         " (effective-n Wilson), at that P and every longer spin P");
    add("spin_grid", cells(cfg.spin_traces));
    add("sliced", cells(cfg.sliced_traces));
    add("sleep", cells(cfg.sleep_traces));
    add("anchors", cells(cfg.anchor_traces));
    std::string conds;
    for (const auto &c : cfg.conds) {
        conds += (conds.empty() ? "" : ";") + c.id + ":" + name(c.where) + ":" + fmt(c.ms, 0) +
                 ":" + list(c.lengths, 0);
    }
    add("conds", conds);
    add("ref_batches", std::to_string(cfg.ref_batches));
    add("cond_ms", fmt(cfg.cond_min_ms) + "/" + fmt(cfg.cond_step_ms) + "/" + fmt(cfg.cond_max_ms) +
                       " (min/step/max)");
    add("tail_check", std::to_string(cfg.tail_check));
    add("horizon_work_ms", fmt(cfg.horizon_work_ms));
    add("segment_rule", "m_probe calls until " + fmt(cfg.segment_switch_ms) + " ms of work, then " +
                            u64s(cfg.segment_mult) + " x m_probe; 1 call when m_probe is 1");
    add("slice_rule", fmt(cfg.slice_fine_ms) + " ms slices until " + fmt(cfg.slice_switch_ms) +
                          " ms, then " + fmt(cfg.slice_coarse_ms) + " ms");
    add("nulls", std::to_string(cfg.nulls) + "+" + std::to_string(cfg.nulls));
    add("ref_warm_s", fmt(cfg.ref_warm_s));
    add("probe_warm_s", fmt(cfg.probe_warm_s));
    add("reset", fmt(cfg.reset_warm_s) + "/" + fmt(cfg.reset_step_s) + "/" + fmt(cfg.reset_max_s) +
                     " (warm/step/max s)");
    add("context_every_s", fmt(cfg.context_every_s));
    add("subunit_cap",
        fmt(cfg.subunit_cap_mult) + " x planned + " + fmt(cfg.subunit_cap_extra_s) + " s");
    add("guard_s", fmt(cfg.guard_s));
    add("units_phase1", std::to_string(s.phase1.size()));
    add("units_phase2", std::to_string(s.phase2.size()));
    add("refs", std::to_string(s.refs_open.size()) + "+" + std::to_string(s.refs_close.size()));
    add("estimate_s", fmt(est.total_s, 1));
    add("estimate_worst_s", fmt(est.worst_s, 1));
    for (const auto &b : est.breakdown) {
        add("estimate_" + b.first + "_s", fmt(b.second, 1));
    }
    return kv;
}

std::string start_line(const config &cfg, const std::vector<std::uint64_t> &lengths,
                       const std::string &lengths_sha256, const estimate &est)
{
    const length_table &table = length_table::builtin();
    std::string ls;
    for (std::uint64_t n : lengths) {
        ls += (ls.empty() ? "" : ",") + u64s(n) + ":" + split_name(table.of(n));
    }
    return std::string("fcp_clockdiag mode ") + (cfg.mode == run_mode::smoke ? "smoke" : "full") +
           " seed " + hex64(cfg.seed) + " lengths " + ls + " lengths table " + lengths_sha256 +
           " estimate " + fmt(est.total_s, 0) + " s (" + fmt(est.total_s / 60, 1) +
           " min), worst case " + fmt(est.worst_s, 0) + " s (" + fmt(est.worst_s / 60, 1) + " min)";
}

// ---- Output files -----------------------------------------------------------------------------

tsv_file::tsv_file(std::FILE *f, std::string name) : f_(f), name_(std::move(name))
{
    if (f_ == nullptr) {
        ok_ = false;
        err_ = EBADF;
    }
}

tsv_file::tsv_file(tsv_file &&o) noexcept
    : f_(o.f_), name_(std::move(o.name_)), written_(o.written_), ok_(o.ok_), err_(o.err_)
{
    o.f_ = nullptr;
}

tsv_file &tsv_file::operator=(tsv_file &&o) noexcept
{
    if (this != &o) {
        f_ = o.f_;
        name_ = std::move(o.name_);
        written_ = o.written_;
        ok_ = o.ok_;
        err_ = o.err_;
        o.f_ = nullptr;
    }
    return *this;
}

bool tsv_file::fail()
{
    if (ok_) {
        ok_ = false;
        err_ = errno != 0 ? errno : EIO;
    }
    return false;
}

bool tsv_file::line(const std::string &s)
{
    if (!ok_ || f_ == nullptr) {
        errno = EBADF;
        return fail();
    }
    errno = 0;
    if (std::fputs(s.c_str(), f_) == EOF || std::fputc('\n', f_) == EOF) {
        return fail();
    }
    return true;
}

bool tsv_file::flush()
{
    if (!ok_ || f_ == nullptr) {
        errno = EBADF;
        return fail();
    }
    errno = 0;
    if (std::fflush(f_) != 0) {
        return fail();
    }
    return true;
}

bool tsv_file::close()
{
    if (f_ == nullptr) {
        return ok_;
    }
    errno = 0;
    const bool had_error = std::ferror(f_) != 0;
    const int rc = std::fclose(f_);
    f_ = nullptr;
    if (rc != 0 || had_error) {
        fail();
    }
    return ok_;
}

int final_exit(int session_exit, bool write_failed)
{
    if (session_exit != 0) {
        return session_exit;
    }
    return write_failed ? 3 : 0;
}

} // namespace fcp::bench::clockdiag
