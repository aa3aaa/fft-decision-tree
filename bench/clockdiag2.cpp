#include "clockdiag2.hpp"

#include "aa_config.hpp"

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>

namespace fcp::bench::clockdiag2 {

namespace {

using clockdiag::fmt;

std::string u64s(std::uint64_t v)
{
    return std::to_string(v);
}

double median_or_nan(std::vector<double> v)
{
    return v.empty() ? kNaN : clockdiag::quantile_nr(std::move(v), 0.5);
}

// The round tries of one length's ledger rows, in the order run: each try's rows in order.
struct try_rows {
    int round = 0, round_try = 0;
    std::vector<const ledger_row *> rows;
};
std::vector<try_rows> group_tries(const std::vector<ledger_row> &ledger)
{
    std::vector<try_rows> out;
    for (const ledger_row &r : ledger) {
        if (out.empty() || out.back().round != r.round || out.back().round_try != r.round_try) {
            out.push_back({r.round, r.round_try, {}});
        }
        out.back().rows.push_back(&r);
    }
    return out;
}

bool kept(const try_rows &t)
{
    return std::none_of(t.rows.begin(), t.rows.end(),
                        [](const ledger_row *r) { return r->id == "round"; });
}

bool is_candidate(const ledger_row &r)
{
    return r.id == "plan" || r.id == "twin";
}

std::string b01(bool v)
{
    return v ? "1" : "0";
}

} // namespace

// ---- Lengths ------------------------------------------------------------------------------------

const top_ref *find_top(std::uint64_t n)
{
    for (const top_ref &t : kTopBand) {
        if (t.n == n) {
            return &t;
        }
    }
    return nullptr;
}

std::vector<std::uint64_t> high_power_lengths()
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t n : kOrder) {
        const top_ref *t = find_top(n);
        if (t != nullptr && t->high_power) {
            out.push_back(n);
        }
    }
    return out;
}

// ---- The battery condition --------------------------------------------------------------------

const char *name(battery_mode m)
{
    switch (m) {
    case battery_mode::charging:
        return "charging";
    case battery_mode::idle:
        return "idle";
    case battery_mode::any:
        return "any";
    }
    return "any";
}

bool parse_mode(const std::string &s, bool smoke, battery_mode &out)
{
    if (s == "charging") {
        out = battery_mode::charging;
        return true;
    }
    if (s == "idle") {
        out = battery_mode::idle;
        return true;
    }
    if (s == "any" && smoke) {
        out = battery_mode::any;
        return true;
    }
    return false;
}

std::string battery_state(const power_sample &p, const gate_values &g)
{
    const double ia = p.instant_amperage_ma, ext = p.external_connected;
    if (std::isnan(ia) || std::isnan(ext)) {
        return "unread";
    }
    if (ext != 1) {
        return "neither";
    }
    if (ia >= g.charging_gate_ma) {
        return "charging";
    }
    // Idle: the band, with the battery full or holding (not charging); NaN in both is neither.
    if (ia >= g.idle_min_ma && ia <= g.idle_max_ma &&
        (p.fully_charged == 1 || p.is_charging == 0)) {
        return "idle";
    }
    return "neither";
}

bool gate_ok(battery_mode m, const power_sample &p, const gate_values &g)
{
    switch (m) {
    case battery_mode::any:
        return true;
    case battery_mode::charging:
        return battery_state(p, g) == "charging";
    case battery_mode::idle:
        return battery_state(p, g) == "idle";
    }
    return false;
}

bool in_condition(battery_mode m, const power_sample &p, const gate_values &g)
{
    if (m == battery_mode::any) {
        return true;
    }
    const double ia = p.instant_amperage_ma;
    if (std::isnan(ia) || p.external_connected != 1) {
        return false;
    }
    if (m == battery_mode::charging) {
        return ia >= g.charging_during_ma;
    }
    return ia >= g.idle_during_lo_ma && ia <= g.idle_during_hi_ma;
}

// ---- The recorder -------------------------------------------------------------------------------

cpu_ticks recorder::sample()
{
    rec_sample s;
    s.t = now_();
    s.cpu = cpu_();
    const cpu_ticks agg = s.cpu.agg;
    s_.push_back(std::move(s));
    return agg;
}

std::vector<rec_sample> recorder::take()
{
    std::vector<rec_sample> out;
    out.swap(s_);
    return out;
}

// ---- Rows ---------------------------------------------------------------------------------------

std::string ledger_header()
{
    return "n\tround\tround_try\tid\tbatch_try\tm\tticks\tns_per_call\tcycles\tpcycles\t"
           "instructions\tcsw\tpageouts\tfrequency_hz\tflags\taccepted\tpause_us\tlayout\tt_us";
}

std::string ledger_line(const ledger_row &r, double t_us)
{
    // fcp_aa's format, field for field (bench/aa_main.cpp, write_row), then t_us.
    char buf[512];
    std::snprintf(buf, sizeof buf,
                  "%" PRIu64 "\t%d\t%d\t%s\t%d\t%" PRIu64 "\t%" PRIu64 "\t%.3f\t%" PRIu64
                  "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%" PRIu64 "\t%.0f\t%u\t%d\t%.3f\t",
                  r.n, r.round, r.round_try, r.id.c_str(), r.batch_try, r.b.m, r.b.ticks,
                  r.b.m != 0 ? r.b.ns_per_call() : 0.0, r.b.cycles, r.b.pcycles, r.b.instructions,
                  r.b.csw, r.b.pageouts, r.b.frequency_hz, r.b.flags, r.accepted ? 1 : 0,
                  r.b.pause_us);
    char tail[40];
    std::snprintf(tail, sizeof tail, "\t%.3f", t_us);
    return std::string(buf) + (r.b.layout.empty() ? "NA" : r.b.layout) + tail;
}

std::string round_row::header()
{
    return "pos\tn\tround\tround_try\tt_start_us\tt_end_us\twindow_start_us\thost_load\tflag4\t"
           "marker_flags\tkept\tflag4_agrees\tp_other_window\te_window\tp_other_round\te_round";
}

std::string round_row::format() const
{
    return std::to_string(pos) + "\t" + u64s(n) + "\t" + std::to_string(round) + "\t" +
           std::to_string(round_try) + "\t" + fmt(t_start_us, 1) + "\t" + fmt(t_end_us, 1) + "\t" +
           fmt(window_start_us, 1) + "\t" + fmt(host_load, 4) + "\t" + b01(flag4) + "\t" +
           std::to_string(marker_flags) + "\t" + b01(kept) + "\t" + b01(flag4_agrees) + "\t" +
           fmt(p_other_window, 4) + "\t" + fmt(e_window, 4) + "\t" + fmt(p_other_round, 4) + "\t" +
           fmt(e_round, 4);
}

rounds_result build_rounds(int pos, std::uint64_t n, const std::vector<rec_sample> &samples,
                           const std::vector<ledger_row> &ledger, const session_config &cfg,
                           const std::string &cluster_map, std::uint64_t t_origin,
                           const std::function<double(std::uint64_t)> &to_ns)
{
    rounds_result out;
    const std::vector<try_rows> tries = group_tries(ledger);
    if (samples.size() != 1 + 2 * tries.size()) {
        out.why = "length " + u64s(n) + ": " + std::to_string(samples.size()) +
                  " CPU samples for " + std::to_string(tries.size()) +
                  " round tries (expected 1 + 2 per try)";
        return out;
    }
    auto us = [&](std::uint64_t t) {
        return t >= t_origin ? to_ns(t - t_origin) / 1e3 : -to_ns(t_origin - t) / 1e3;
    };
    for (std::size_t j = 0; j < tries.size(); ++j) {
        const rec_sample &s0 = samples[2 * j + 1];
        const rec_sample &s1 = samples[2 * j + 2];
        round_row r;
        r.pos = pos;
        r.n = n;
        r.round = tries[j].round;
        r.round_try = tries[j].round_try;
        r.t_start_us = us(s0.t);
        r.t_end_us = us(s1.t);
        // run_length's history when it judges try j: the opening sample, every earlier try's
        // start and end, and this try's start (its end is added only after the judgement).
        std::vector<clockdiag::load_sample> hist;
        for (std::size_t i = 0; i <= 2 * j + 1; ++i) {
            hist.push_back({samples[i].t, samples[i].cpu.agg});
        }
        const std::ptrdiff_t w =
            clockdiag::window_start(hist, s1.t, s0.t, cfg.load_window_s * 1e9, to_ns);
        if (w >= 0) {
            const rec_sample &sw = samples[static_cast<std::size_t>(w)];
            r.window_start_us = us(sw.t);
            r.host_load = bench::host_load(sw.cpu.agg, s1.cpu.agg);
            r.flag4 = r.host_load > cfg.th.max_host_load;
            const auto wb = clockdiag::cluster_busy(sw.cpu, s1.cpu, cluster_map);
            r.p_other_window = wb.first;
            r.e_window = wb.second;
        } else {
            r.flag4 = true; // run_length flags a round with no long enough window
        }
        const auto rb = clockdiag::cluster_busy(s0.cpu, s1.cpu, cluster_map);
        r.p_other_round = rb.first;
        r.e_round = rb.second;
        r.kept = kept(tries[j]);
        for (const ledger_row *row : tries[j].rows) {
            if (row->id == "round") {
                r.marker_flags = row->b.flags;
            }
        }
        r.flag4_agrees = r.flag4 == ((r.marker_flags & kFlagHostLoad) != 0);
        out.rows.push_back(r);
    }
    out.ok = true;
    return out;
}

std::string length_row::header()
{
    return "pos\tn\tm\tband\tplan_missing\ttwin_missing\tall_missing\tlost_flag2\t"
           "lost_other_batch\tlost_round\tround_sentinel_f2\tconsistent\tround_tries\trounds_kept\t"
           "first_tries\tfirst_flag1\tfirst_flag2\tfirst_flag3\tf_ratio_median\tf_ratio_p10\t"
           "ns_median\tipc_median\tinstructions_per_call\tidentity_ratio\tbatch_reruns\t"
           "round_reruns\tbatches\tt_start_us\tt_end_us";
}

std::string length_row::format() const
{
    auto i = [](int v) { return std::to_string(v); };
    return i(pos) + "\t" + u64s(n) + "\t" + u64s(m) + "\t" + i(band) + "\t" + b01(plan_missing) +
           "\t" + b01(twin_missing) + "\t" + b01(all_missing) + "\t" + b01(lost_flag2) + "\t" +
           b01(lost_other_batch) + "\t" + b01(lost_round) + "\t" + b01(round_sentinel_f2) + "\t" +
           b01(consistent) + "\t" + i(round_tries) + "\t" + i(rounds_kept) + "\t" + i(first_tries) +
           "\t" + i(first_flag1) + "\t" + i(first_flag2) + "\t" + i(first_flag3) + "\t" +
           fmt(f_ratio_median, 5) + "\t" + fmt(f_ratio_p10, 5) + "\t" + fmt(ns_median, 1) + "\t" +
           fmt(ipc_median, 3) + "\t" + fmt(instructions_per_call, 0) + "\t" +
           fmt(identity_ratio, 6) + "\t" + i(batch_reruns) + "\t" + i(round_reruns) + "\t" +
           i(batches) + "\t" + fmt(t_start_us, 1) + "\t" + fmt(t_end_us, 1);
}

length_row attribute(int pos, std::uint64_t n, std::uint64_t m, const length_result &r,
                     const std::vector<ledger_row> &ledger, const reference &ref)
{
    length_row out;
    out.pos = pos;
    out.n = n;
    out.m = m;
    out.band = clockdiag::band(n);
    out.all_missing = r.all_missing;
    out.lost_round = r.all_missing;
    std::map<std::string, bool> lost; // a candidate still flagged in a kept round try
    std::vector<double> f, ns, ipc, ipcall;
    const std::vector<try_rows> tries = group_tries(ledger);
    out.round_tries = static_cast<int>(tries.size());
    for (const try_rows &t : tries) {
        const bool k = kept(t);
        out.rounds_kept += k ? 1 : 0;
        std::map<std::string, const ledger_row *> last;
        for (const ledger_row *row : t.rows) {
            if (row->id == "sentinel") {
                last["sentinel"] = row;
                continue;
            }
            if (!is_candidate(*row)) {
                continue;
            }
            last[row->id] = row;
            if (row->batch_try != 0) {
                continue;
            }
            ++out.first_tries;
            out.first_flag1 += (row->b.flags & kFlagOffPCore) != 0 ? 1 : 0;
            out.first_flag2 += (row->b.flags & kFlagFrequency) != 0 ? 1 : 0;
            out.first_flag3 += (row->b.flags & kFlagContext) != 0 ? 1 : 0;
            if (ref.frequency_hz > 0) {
                f.push_back(row->b.frequency_hz / ref.frequency_hz);
            }
            ns.push_back(row->b.ns_per_call());
            if (row->b.cycles > 0) {
                ipc.push_back(static_cast<double>(row->b.instructions) /
                              static_cast<double>(row->b.cycles));
            }
            if (row->b.m > 0) {
                ipcall.push_back(static_cast<double>(row->b.instructions) /
                                 static_cast<double>(row->b.m));
            }
        }
        // Only the round that was lost: run_length stops at the first lost round, so it is the
        // length's last round. A stuck sentinel in a round re-run and then kept lost nothing.
        const auto s = last.find("sentinel");
        if (t.round == tries.back().round && s != last.end() && !s->second->accepted &&
            (s->second->b.flags & kFlagFrequency) != 0) {
            out.round_sentinel_f2 = true;
        }
        if (!k) {
            continue;
        }
        for (const auto &kv : last) {
            if (kv.first == "sentinel" || kv.second->accepted) {
                continue;
            }
            lost[kv.first] = true;
            if ((kv.second->b.flags & kFlagFrequency) != 0) {
                out.lost_flag2 = true;
            } else {
                out.lost_other_batch = true;
            }
        }
    }
    // A sentinel's flag 2 counts only for a length lost to rounds.
    out.round_sentinel_f2 = out.round_sentinel_f2 && out.lost_round;
    for (const cell &c : r.cells) {
        if (c.id == "plan") {
            out.plan_missing = c.missing;
        } else if (c.id == "twin") {
            out.twin_missing = c.missing;
        }
    }
    out.consistent = r.cells.size() == 2;
    for (const cell &c : r.cells) {
        out.consistent = out.consistent && c.missing == (r.all_missing || lost[c.id]);
    }
    out.f_ratio_median = median_or_nan(f);
    out.f_ratio_p10 = f.empty() ? kNaN : clockdiag::quantile_nr(f, 0.10);
    out.ns_median = median_or_nan(ns);
    out.ipc_median = median_or_nan(ipc);
    out.instructions_per_call = median_or_nan(ipcall);
    if (const top_ref *t = find_top(n)) {
        out.identity_ratio = out.instructions_per_call / t->instructions_per_call;
    }
    out.batch_reruns = r.batch_reruns;
    out.round_reruns = r.round_reruns;
    out.batches = r.batches;
    return out;
}

bool lost_to_flag2(const length_row &l)
{
    return l.band == 3 && (l.lost_flag2 || l.round_sentinel_f2);
}

std::string power_row::header()
{
    return "sample\tkind\tpos\tn\tt_us\tia_ma\tamperage_ma\tvoltage_mv\ttemp_c\texternal\t"
           "charging\tfully_charged\tcurrent_capacity\tcharging_current\tnot_charging_reason\t"
           "charger_inhibit_reason\tupdate_time\tadapter_w\tadapter_w_battery\tsystem_power_in\t"
           "system_load\tbattery_power\tthermal_level\tthreads\tread_us";
}

std::string power_row::format() const
{
    return std::to_string(sample) + "\t" + kind + "\t" + std::to_string(pos) + "\t" +
           (n == 0 ? std::string("NA") : u64s(n)) + "\t" + fmt(t_us, 1) + "\t" +
           fmt(p.instant_amperage_ma, 0) + "\t" + fmt(p.amperage_ma, 0) + "\t" +
           fmt(p.voltage_mv, 0) + "\t" + fmt(p.battery_temp_c, 2) + "\t" +
           fmt(p.external_connected, 0) + "\t" + fmt(p.is_charging, 0) + "\t" +
           fmt(p.fully_charged, 0) + "\t" + fmt(p.current_capacity, 0) + "\t" +
           fmt(p.charging_current, 0) + "\t" + fmt(p.not_charging_reason, 0) + "\t" +
           fmt(p.charger_inhibit_reason, 0) + "\t" + fmt(p.update_time, 0) + "\t" +
           fmt(p.adapter_watts_ips, 0) + "\t" + fmt(p.adapter_watts_battery, 0) + "\t" +
           fmt(p.system_power_in, 0) + "\t" + fmt(p.system_load, 0) + "\t" +
           fmt(p.battery_power, 0) + "\t" + fmt(thermal, 0) + "\t" + std::to_string(threads) +
           "\t" + fmt(read_us, 1);
}

// ---- The pass and its reading -------------------------------------------------------------------

namespace {

std::vector<std::string> split(const std::string &s, char sep)
{
    std::vector<std::string> out;
    std::size_t pos = 0;
    while (true) {
        const std::size_t at = s.find(sep, pos);
        out.push_back(s.substr(pos, at == std::string::npos ? std::string::npos : at - pos));
        if (at == std::string::npos) {
            return out;
        }
        pos = at + 1;
    }
}

bool to_int(const std::string &s, int &out)
{
    char *end = nullptr;
    const long v = std::strtol(s.c_str(), &end, 10);
    if (s.empty() || *end != '\0') {
        return false;
    }
    out = static_cast<int>(v);
    return true;
}

bool to_double(const std::string &s, double &out)
{
    if (s == "NA") {
        out = kNaN;
        return true;
    }
    char *end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return !s.empty() && *end == '\0';
}

bool to_bool(const std::string &s, bool &out)
{
    if (s != "0" && s != "1") {
        return false;
    }
    out = s == "1";
    return true;
}

std::string list(const std::vector<double> &v, int decimals)
{
    std::string out;
    for (double x : v) {
        out += (out.empty() ? "" : ",") + fmt(x, decimals);
    }
    return out.empty() ? "NA" : out;
}

bool to_list(const std::string &s, std::vector<double> &out)
{
    out.clear();
    if (s == "NA") {
        return true;
    }
    for (const std::string &x : split(s, ',')) {
        double v = 0;
        if (!to_double(x, v)) {
            return false;
        }
        out.push_back(v);
    }
    return true;
}

const char *const kPassFields[] = {
    "mode",        "smoke",      "exit",        "lengths_planned", "lengths_run",
    "ref_ok",      "ref_hz",     "identity_ok", "adapter_w_min",   "adapter_w_max",
    "updates",     "updates_in", "share_in",    "missing",         "missing_band",
    "coverage_ok", "l2",         "l_round",     "l_other",         "inconsistent",
    "hp_kept20",   "hp_median",  "hp_flag2",    "margin_ok",       "first_tries",
    "first_flag2", "ia_median",  "ia_min",      "ia_max",          "sysin_median",
    "sysin_max",   "temp_start", "temp_end",    "threads_max",     "valid",
    "why_invalid",
};

} // namespace

std::string pass_summary::header()
{
    std::string out;
    for (const char *k : kPassFields) {
        out += (out.empty() ? "" : "\t") + std::string(k);
    }
    return out;
}

std::string pass_summary::format() const
{
    auto i = [](int v) { return std::to_string(v); };
    std::string bands;
    for (int b : missing_band) {
        bands += (bands.empty() ? "" : ",") + i(b);
    }
    return std::string(name(mode)) + "\t" + b01(smoke) + "\t" + i(exit) + "\t" +
           i(lengths_planned) + "\t" + i(lengths_run) + "\t" + b01(ref_ok) + "\t" + fmt(ref_hz, 0) +
           "\t" + b01(identity_ok) + "\t" + fmt(adapter_w_min, 0) + "\t" + fmt(adapter_w_max, 0) +
           "\t" + i(updates) + "\t" + i(updates_in) + "\t" + fmt(share_in, 4) + "\t" + i(missing) +
           "\t" + bands + "\t" + b01(coverage_ok) + "\t" + i(l2) + "\t" + i(l_round) + "\t" +
           i(l_other) + "\t" + i(inconsistent) + "\t" + i(hp_kept20) + "\t" + list(hp_median, 5) +
           "\t" + list(hp_flag2, 4) + "\t" + b01(margin_ok) + "\t" + i(first_tries) + "\t" +
           i(first_flag2) + "\t" + fmt(ia_median, 0) + "\t" + fmt(ia_min, 0) + "\t" +
           fmt(ia_max, 0) + "\t" + fmt(sysin_median, 0) + "\t" + fmt(sysin_max, 0) + "\t" +
           fmt(temp_start, 2) + "\t" + fmt(temp_end, 2) + "\t" + i(threads_max) + "\t" +
           b01(valid) + "\t" + (why_invalid.empty() ? "NA" : why_invalid);
}

bool pass_summary::parse(const std::string &header_line, const std::string &line, pass_summary &out)
{
    const std::vector<std::string> h = split(header_line, '\t'), v = split(line, '\t');
    if (header_line != header() || h.size() != v.size()) {
        return false;
    }
    std::map<std::string, std::string> kv;
    for (std::size_t i = 0; i < h.size(); ++i) {
        kv[h[i]] = v[i];
    }
    pass_summary p;
    const std::string &mode = kv["mode"];
    if (mode == "charging") {
        p.mode = battery_mode::charging;
    } else if (mode == "idle") {
        p.mode = battery_mode::idle;
    } else if (mode == "any") {
        p.mode = battery_mode::any;
    } else {
        return false;
    }
    const std::vector<std::string> bands = split(kv["missing_band"], ',');
    bool ok = bands.size() == 4;
    for (std::size_t b = 0; ok && b < 4; ++b) {
        ok = to_int(bands[b], p.missing_band[b]);
    }
    ok = ok && to_bool(kv["smoke"], p.smoke) && to_int(kv["exit"], p.exit) &&
         to_int(kv["lengths_planned"], p.lengths_planned) &&
         to_int(kv["lengths_run"], p.lengths_run) && to_bool(kv["ref_ok"], p.ref_ok) &&
         to_double(kv["ref_hz"], p.ref_hz) && to_bool(kv["identity_ok"], p.identity_ok) &&
         to_double(kv["adapter_w_min"], p.adapter_w_min) &&
         to_double(kv["adapter_w_max"], p.adapter_w_max) && to_int(kv["updates"], p.updates) &&
         to_int(kv["updates_in"], p.updates_in) && to_double(kv["share_in"], p.share_in) &&
         to_int(kv["missing"], p.missing) && to_bool(kv["coverage_ok"], p.coverage_ok) &&
         to_int(kv["l2"], p.l2) && to_int(kv["l_round"], p.l_round) &&
         to_int(kv["l_other"], p.l_other) && to_int(kv["inconsistent"], p.inconsistent) &&
         to_int(kv["hp_kept20"], p.hp_kept20) && to_list(kv["hp_median"], p.hp_median) &&
         to_list(kv["hp_flag2"], p.hp_flag2) && to_bool(kv["margin_ok"], p.margin_ok) &&
         to_int(kv["first_tries"], p.first_tries) && to_int(kv["first_flag2"], p.first_flag2) &&
         to_double(kv["ia_median"], p.ia_median) && to_double(kv["ia_min"], p.ia_min) &&
         to_double(kv["ia_max"], p.ia_max) && to_double(kv["sysin_median"], p.sysin_median) &&
         to_double(kv["sysin_max"], p.sysin_max) && to_double(kv["temp_start"], p.temp_start) &&
         to_double(kv["temp_end"], p.temp_end) && to_int(kv["threads_max"], p.threads_max) &&
         to_bool(kv["valid"], p.valid);
    if (!ok) {
        return false;
    }
    p.why_invalid = kv["why_invalid"] == "NA" ? "" : kv["why_invalid"];
    out = p;
    return true;
}

pass_summary summarise_pass(battery_mode mode, bool smoke, int exit, int lengths_planned,
                            const std::vector<length_row> &lengths,
                            const std::vector<power_row> &during, bool ref_ok, double ref_hz,
                            const gate_values &g)
{
    pass_summary p;
    p.mode = mode;
    p.smoke = smoke;
    p.exit = exit;
    p.lengths_planned = lengths_planned;
    p.lengths_run = static_cast<int>(lengths.size());
    p.ref_ok = ref_ok;
    p.ref_hz = ref_hz;
    p.identity_ok = true;
    int top_seen = 0;
    std::vector<std::uint64_t> requested, present;
    std::map<std::uint64_t, const length_row *> by_n;
    for (const length_row &l : lengths) {
        by_n[l.n] = &l;
        requested.push_back(l.n);
        const bool miss = l.plan_missing || l.twin_missing;
        if (miss) {
            ++p.missing;
            ++p.missing_band[static_cast<std::size_t>(std::clamp(l.band, 0, 3))];
        } else {
            present.push_back(l.n);
        }
        p.l2 += lost_to_flag2(l) ? 1 : 0;
        p.l_round += l.lost_round ? 1 : 0;
        p.l_other += l.lost_other_batch ? 1 : 0;
        p.inconsistent += l.consistent ? 0 : 1;
        p.first_tries += l.first_tries;
        p.first_flag2 += l.first_flag2;
        if (find_top(l.n) != nullptr) {
            ++top_seen;
            p.identity_ok = p.identity_ok && std::fabs(l.identity_ratio - 1) <= kIdentityTol;
        }
    }
    p.identity_ok = p.identity_ok && top_seen > 0;
    p.coverage_ok = !requested.empty() && aa_coverage(requested, present).ok;
    p.margin_ok = true;
    for (std::uint64_t n : high_power_lengths()) {
        const auto it = by_n.find(n);
        if (it == by_n.end()) {
            p.hp_median.push_back(kNaN);
            p.hp_flag2.push_back(kNaN);
            p.margin_ok = false;
            continue;
        }
        const length_row &l = *it->second;
        const double share =
            l.first_tries > 0 ? static_cast<double>(l.first_flag2) / l.first_tries : kNaN;
        p.hp_median.push_back(l.f_ratio_median);
        p.hp_flag2.push_back(share);
        p.hp_kept20 += l.rounds_kept >= 20 ? 1 : 0;
        p.margin_ok = p.margin_ok && l.f_ratio_median >= 0.99 && share <= 0.05;
    }
    // Distinct battery updates: reads with the same UpdateTime are one update; a read with no
    // UpdateTime counts on its own.
    std::set<double> seen;
    std::vector<double> ia, sysin;
    for (const power_row &r : during) {
        const double w = r.p.adapter_watts_ips;
        if (!std::isnan(w)) {
            p.adapter_w_min = std::isnan(p.adapter_w_min) ? w : std::min(p.adapter_w_min, w);
            p.adapter_w_max = std::isnan(p.adapter_w_max) ? w : std::max(p.adapter_w_max, w);
        }
        if (!std::isnan(r.p.instant_amperage_ma)) {
            ia.push_back(r.p.instant_amperage_ma);
        }
        if (!std::isnan(r.p.system_power_in)) {
            sysin.push_back(r.p.system_power_in);
        }
        p.threads_max = std::max(p.threads_max, r.threads);
        const double u = r.p.update_time;
        if (!std::isnan(u) && !seen.insert(u).second) {
            continue;
        }
        ++p.updates;
        p.updates_in += in_condition(mode, r.p, g) ? 1 : 0;
    }
    if (!during.empty()) {
        p.temp_start = during.front().p.battery_temp_c;
        p.temp_end = during.back().p.battery_temp_c;
    }
    if (!ia.empty()) {
        p.ia_median = median_or_nan(ia);
        p.ia_min = *std::min_element(ia.begin(), ia.end());
        p.ia_max = *std::max_element(ia.begin(), ia.end());
    }
    if (!sysin.empty()) {
        p.sysin_median = median_or_nan(sysin);
        p.sysin_max = *std::max_element(sysin.begin(), sysin.end());
    }
    p.share_in = p.updates > 0 ? static_cast<double>(p.updates_in) / p.updates : kNaN;
    auto invalid = [&](const std::string &why) {
        if (p.why_invalid.empty()) {
            p.why_invalid = why;
        }
    };
    if (smoke) {
        invalid("smoke");
    }
    if (mode == battery_mode::any) {
        invalid("no battery condition");
    }
    if (exit != 0) {
        invalid("exit " + std::to_string(exit));
    }
    if (p.lengths_run != lengths_planned) {
        invalid(std::to_string(p.lengths_run) + " of " + std::to_string(lengths_planned) +
                " lengths run");
    }
    if (!ref_ok) {
        invalid("reference guard failed");
    }
    if (p.inconsistent > 0) {
        invalid(std::to_string(p.inconsistent) + " lengths' losses do not match their cells");
    }
    if (!p.identity_ok) {
        invalid("instructions per call differ from m1-aa-6's");
    }
    if (std::isnan(p.adapter_w_min) || p.adapter_w_min != p.adapter_w_max) {
        invalid("the adapter's watts are unread or changed");
    }
    if (p.updates == 0) {
        invalid("no battery read during lengths");
    } else if (!(p.share_in >= g.valid_share)) {
        invalid("the battery held its condition in " + std::to_string(p.updates_in) + " of " +
                std::to_string(p.updates) + " updates");
    }
    if (p.hp_kept20 < 10) {
        invalid(std::to_string(p.hp_kept20) + " of 11 high-power lengths kept 20 rounds");
    }
    p.valid = p.why_invalid.empty();
    return p;
}

namespace {

// a - b >= 0.005 in whole units of the 5th decimal, the precision pass.tsv records: 0.99001
// against 0.98501 counts, though the doubles differ by slightly less than 0.005.
bool apart(double a, double b)
{
    return std::llround((a - b) * 1e5) >= 500;
}

// The high-power lengths whose medians satisfy pred(a_i, b_i).
int count_hp(const pass_summary &a, const pass_summary &b,
             const std::function<bool(double, double)> &pred)
{
    int k = 0;
    for (std::size_t i = 0; i < a.hp_median.size() && i < b.hp_median.size(); ++i) {
        if (!std::isnan(a.hp_median[i]) && !std::isnan(b.hp_median[i]) &&
            pred(a.hp_median[i], b.hp_median[i])) {
            ++k;
        }
    }
    return k;
}

} // namespace

std::string describe_pass(const std::string &label, const pass_summary *p)
{
    if (p == nullptr) {
        return label + ": no pass";
    }
    char buf[640];
    std::snprintf(buf, sizeof buf,
                  "%s: %s; exit %d; %d of %d lengths missing (bands %d,%d,%d,%d), coverage rule "
                  "%s; L2 %d, lost to rounds %d, to other batch flags %d; idle margin %s; "
                  "first tries with flag 2 %d of %d; InstantAmperage median %s mA (%s to %s), "
                  "in condition in %d of %d battery updates; adapter %s W; system power in "
                  "median %s, max %s; battery %s to %s C",
                  label.c_str(), p->valid ? "valid" : ("INVALID (" + p->why_invalid + ")").c_str(),
                  p->exit, p->missing, p->lengths_run, p->missing_band[0], p->missing_band[1],
                  p->missing_band[2], p->missing_band[3], p->coverage_ok ? "met" : "not met", p->l2,
                  p->l_round, p->l_other, p->margin_ok ? "met" : "not met", p->first_flag2,
                  p->first_tries, fmt(p->ia_median, 0).c_str(), fmt(p->ia_min, 0).c_str(),
                  fmt(p->ia_max, 0).c_str(), p->updates_in, p->updates,
                  fmt(p->adapter_w_min, 0).c_str(), fmt(p->sysin_median, 0).c_str(),
                  fmt(p->sysin_max, 0).c_str(), fmt(p->temp_start, 2).c_str(),
                  fmt(p->temp_end, 2).c_str());
    std::string out = buf;
    out += "; high-power medians " + list(p->hp_median, 4);
    return out;
}

reading read_passes(const pass_summary *charging, const pass_summary *idle1,
                    const pass_summary *idle2)
{
    reading r;
    r.lines.push_back(describe_pass("charging", charging));
    r.lines.push_back(describe_pass("idle-1", idle1));
    r.lines.push_back(describe_pass("idle-2", idle2));
    auto done = [&](const std::string &verdict, const std::string &text) {
        r.verdict = verdict;
        r.lines.push_back("reading: " + verdict + ": " + text);
        return r;
    };
    auto mode_ok = [](const pass_summary *p, battery_mode m) {
        return p == nullptr || p->mode == m;
    };
    if (!mode_ok(charging, battery_mode::charging) || !mode_ok(idle1, battery_mode::idle) ||
        !mode_ok(idle2, battery_mode::idle)) {
        return done("invalid", "a pass's battery mode does not match its place; no decision");
    }
    std::vector<const pass_summary *> idles;
    for (const pass_summary *p : {idle1, idle2}) {
        if (p != nullptr && p->valid) {
            idles.push_back(p);
        }
    }
    if (idles.empty()) {
        return done("invalid", "no valid idle pass; no decision");
    }
    // The adapter rule among the valid passes.
    std::vector<const pass_summary *> valid = idles;
    if (charging != nullptr && charging->valid) {
        valid.push_back(charging);
    }
    for (const pass_summary *p : valid) {
        if (p->adapter_w_min != valid.front()->adapter_w_min) {
            return done("invalid", "the valid passes ran on different adapters; no decision");
        }
    }
    for (const pass_summary *p : idles) {
        if (!p->coverage_ok || p->l2 >= 2) {
            return done("not_enough", "an idle pass failed the coverage rule or lost two or more "
                                      "top-band lengths with flag 2, so a battery rule alone is "
                                      "not enough; back to the author with the data");
        }
    }
    for (const pass_summary *p : idles) {
        if (!p->margin_ok) {
            return done("marginal", "the idle passes met the coverage rule, but not the idle "
                                    "margin; back to the author: a battery rule may pass, without "
                                    "margin");
        }
    }
    const bool null_control = idles.size() == 2;
    if (null_control) {
        const int shift = count_hp(*idles[0], *idles[1],
                                   [](double a, double b) { return apart(a, b) || apart(b, a); });
        r.lines.push_back("null control: the idle passes differ by >= 0.005 on " +
                          std::to_string(shift) + " of 11 high-power lengths");
        if (shift >= 5) {
            return done("noisy", "both idle passes held, but they differ as much as the effect "
                                 "would; back to the author");
        }
    } else {
        r.lines.push_back("null control: only one valid idle pass, so none");
    }
    bool reproduces = false;
    if (charging != nullptr && charging->mode == battery_mode::charging) {
        if (charging->valid) {
            const int lower =
                count_hp(*idles[0], *charging, [](double i, double c) { return apart(i, c); });
            r.lines.push_back(
                "charging lower than " + std::string(idles[0] == idle1 ? "idle-1" : "idle-2") +
                " by >= 0.005 on " + std::to_string(lower) + " of 11 high-power lengths");
            reproduces = charging->l2 >= 5 || lower >= 9;
        } else if (charging->exit == 5 && !charging->ref_ok) {
            r.lines.push_back("the charging pass stopped at the reference guard");
            reproduces = true;
        }
    }
    if (reproduces) {
        return done("battery_rule", "every valid idle pass held with margin and charging "
                                    "reproduced the loss: m1-aa-7's change is the battery rule");
    }
    return done("battery_rule_unconfirmed",
                "every valid idle pass held with margin, but the charging pass is missing, "
                "invalid or did not reproduce the loss: m1-aa-7's change is the battery rule, "
                "since it fixes the condition that held; the cause is reported as not shown");
}

// ---- The driver ---------------------------------------------------------------------------------

pass_config make_config(bool smoke, battery_mode mode, bool release_native, std::uint64_t seed)
{
    pass_config pc;
    pc.smoke = smoke;
    pc.mode = mode;
    pc.seed = seed;
    pc.release_native = release_native;
    if (smoke) {
        pc.lengths.assign(kSmokeLengths.begin(), kSmokeLengths.end());
        pc.cfg.rounds = kSmokeRounds;
    } else {
        pc.lengths.assign(kOrder.begin(), kOrder.end());
    }
    return pc;
}

pass_result run_pass(const length_table &table, const pass_config &pc, const std::string &out,
                     const std::string &home, double max_load15, std::uint64_t t_origin,
                     const pass_hooks &h, pass_data &d)
{
    pass_result res;
    auto say = [&](const std::string &s) {
        if (h.say) {
            h.say(clockdiag::redact_home(s, home));
        }
    };
    auto us = [&](std::uint64_t t) {
        return t >= t_origin ? h.to_ns(t - t_origin) / 1e3 : -h.to_ns(t_origin - t) / 1e3;
    };
    std::vector<power_row> during;
    auto finish = [&](int exit) {
        res.exit = exit;
        res.summary = summarise_pass(pc.mode, pc.smoke, exit, static_cast<int>(pc.lengths.size()),
                                     d.lengths, during, d.ref_ok, d.sp.ref.frequency_hz);
        return res;
    };
    auto read_battery = [&](const std::string &kind, int pos, std::uint64_t n) {
        power_row r;
        r.sample = static_cast<int>(d.power.size());
        r.kind = kind;
        r.pos = pos;
        r.n = n;
        const std::uint64_t t0 = h.env.now();
        r.t_us = us(t0);
        r.p = h.power();
        r.thermal = h.thermal();
        r.threads = h.threads();
        r.read_us = h.to_ns(h.env.now() - t0) / 1e3;
        d.power.push_back(r);
        return r;
    };
    const clockdiag::run_mode rm =
        pc.smoke ? clockdiag::run_mode::smoke : clockdiag::run_mode::full;

    // Lengths and the build, before any hook.
    for (std::uint64_t n : pc.lengths) {
        if (!h.smooth7(n)) {
            say("fcp_clockdiag2: refusing " + u64s(n) + ": not 7-smooth");
            return finish(2);
        }
    }
    std::vector<std::uint64_t> all = pc.lengths;
    all.push_back(aa::kSentinelN);
    const clockdiag::train_check tc = clockdiag::check_train_only(table, all);
    if (!tc.ok) {
        say("fcp_clockdiag2: refusing to start: " + tc.why);
        return finish(2);
    }
    if (!pc.smoke && !pc.release_native) {
        say("fcp_clockdiag2: refusing to start: a full pass needs a Release build with FCP_NATIVE "
            "on, as the pinned fcp_aa was built");
        return finish(2);
    }
    std::string why;
    if (!clockdiag::out_dir_ok(rm, out, &why)) {
        say("fcp_clockdiag2: refusing --out " + out + ": " + why);
        return finish(2);
    }
    if (h.resolve) {
        const std::string real = h.resolve(out);
        if (!real.empty() && !clockdiag::out_dir_ok(rm, real, &why)) {
            say("fcp_clockdiag2: refusing --out " + out + " (it resolves to " + real + "): " + why);
            return finish(2);
        }
    }
    if (!h.files_absent(why)) {
        say("fcp_clockdiag2: " + why + " (results are never overwritten); nothing created");
        return finish(8);
    }
    const std::vector<check> checks = h.preflight();
    for (const auto &c : checks) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "preflight %s %-22s ", c.ok ? "ok  " : "FAIL",
                      c.name.c_str());
        say(buf + c.detail);
    }
    if (!clockdiag::gate_ok(rm, checks)) {
        say(pc.smoke ? "fcp_clockdiag2: smoke needs the bench lock and no fuzz processes; "
                       "nothing created"
                     : "fcp_clockdiag2: preflight failed; nothing created");
        return finish(6);
    }
    if (!h.qos()) {
        say("fcp_clockdiag2: could not set QOS_CLASS_USER_INTERACTIVE; nothing created");
        return finish(6);
    }

    // The battery gate: nothing is created or timed unless it holds.
    const power_row gate = read_battery("gate", 0, 0);
    d.gate = gate.p;
    d.gate_state = battery_state(d.gate);
    say("battery " + d.gate_state + ": InstantAmperage " + fmt(d.gate.instant_amperage_ma, 0) +
        " mA, external " + fmt(d.gate.external_connected, 0) + ", capacity " +
        fmt(d.gate.current_capacity, 0) + "%, adapter " + fmt(d.gate.adapter_watts_ips, 0) +
        " W, temperature " + fmt(d.gate.battery_temp_c, 2) + " C; this pass needs " +
        name(pc.mode));
    if (d.gate_state == "unread" && pc.mode != battery_mode::any) {
        d.power.clear();
        say("fcp_clockdiag2: the battery could not be read; nothing created");
        return finish(7);
    }
    if (!gate_ok(pc.mode, d.gate)) {
        d.power.clear();
        say("fcp_clockdiag2: the battery is not " + std::string(name(pc.mode)) +
            "; nothing created");
        return finish(4);
    }
    if (!h.create_files(why)) {
        say("fcp_clockdiag2: " + why + "; nothing timed");
        return finish(8);
    }

    // config.tsv: what this is first, then fcp_aa's values in force, then the tool's own keys.
    aa::run_settings run;
    run.seed = pc.seed;
    run.max_load15 = max_load15;
    run.lengths = pc.lengths.size();
    run.lengths_sha256 = std::string(builtin_lengths_sha256());
    const aa::key_values values = aa::values_in_force(pc.cfg, run);
    std::vector<std::pair<std::string, std::string>> kv{
        {"tool", "fcp_clockdiag2"},
        {"diagnostic", "clock-diag-2 (docs/clock-diag-2.md)"},
        {"scored", "no"},
        {"aa_attempt", "no"},
        {"battery_mode", name(pc.mode)},
        {"mode", pc.smoke ? "smoke" : "full"},
    };
    kv.insert(kv.end(), values.begin(), values.end());
    std::string order;
    for (std::uint64_t n : pc.lengths) {
        order += (order.empty() ? "" : ",") + u64s(n);
    }
    kv.emplace_back("length_order", order);
    kv.emplace_back("battery_gate",
                    "charging: external and InstantAmperage >= " + fmt(kGate.charging_gate_ma, 0) +
                        " mA; idle: external, " + fmt(kGate.idle_min_ma, 0) + " to " +
                        fmt(kGate.idle_max_ma, 0) +
                        " mA, and the battery full or holding (FullyCharged, or not IsCharging)");
    kv.emplace_back("battery_during",
                    "charging: >= " + fmt(kGate.charging_during_ma, 0) + " mA; idle: " +
                        fmt(kGate.idle_during_lo_ma, 0) + " to " + fmt(kGate.idle_during_hi_ma, 0) +
                        " mA; valid share of updates " + fmt(kGate.valid_share, 2));
    kv.emplace_back("battery_gate_state", d.gate_state);
    for (const auto &c : checks) {
        kv.emplace_back("preflight." + c.name,
                        clockdiag::redact_home((c.ok ? "ok " : "FAIL ") + c.detail, home));
    }
    say(aa::values_line(values));
    h.config(kv);

    // fcp_aa's steps (bench/aa_main.cpp): the rng, the spin, the sentinel's preflight and the
    // reference guard.
    ref::SplitMix64 rng(pc.seed);
    h.env.spin(aa::kRefWarmS);
    candidate sentinel{"sentinel", h.make_factory(h.blob_for(aa::kSentinelN)), 0};
    d.sp = run_sentinel_preflight(sentinel, rng, pc.cfg, h.env, aa::kRefBatches);
    if (!d.sp.ok) {
        say("fcp_clockdiag2: a sentinel batch stayed flagged in the preflight");
        h.flush(d);
        return finish(1);
    }
    char line[160];
    std::snprintf(line, sizeof line, "sentinel m %" PRIu64 "  %.1f ns/call  %.3f GHz",
                  d.sp.ref.sentinel_m, d.sp.ref.sentinel_ns, d.sp.ref.frequency_hz / 1e9);
    say(line);
    d.ref_ok = aa::ref_frequency_ok(d.sp.ref.frequency_hz);
    if (!d.ref_ok) {
        const std::string what = "the preflight's reference frequency, " +
                                 fmt(d.sp.ref.frequency_hz / 1e9, 4) +
                                 " GHz, is more than 1% from 4.415 GHz (deviation 4's guard)";
        if (!pc.smoke) {
            say("fcp_clockdiag2: " + what + "; no length timed");
            h.flush(d);
            return finish(5);
        }
        // A smoke pass is never valid; it runs on so that it exercises every length's path.
        say("fcp_clockdiag2: smoke: " + what + "; a full pass stops here, smoke runs on");
    }
    h.flush(d);

    recorder rec(h.env.now, h.cpu_sample);
    bench_env rec_env = h.env;
    rec_env.cpu = [&rec] { return rec.sample(); };
    int pos = 0;
    for (std::uint64_t n : pc.lengths) {
        ++pos;
        during.push_back(read_battery("length_start", pos, n));
        const blob_ptr blob = h.blob_for(n);
        candidate plan{"plan", h.make_factory(blob), 0};
        plan.m = probe_after_pause(plan, rng, pc.cfg, h.env);
        // The twin uses the plan's m (docs/prereg.md section 3, Unit).
        std::vector<candidate> cands{plan, candidate{"twin", h.make_factory(blob), plan.m}};
        std::vector<ledger_row> rows;
        const length_result r = run_length(
            n, cands, sentinel, d.sp.ref, pc.cfg, rng,
            [&](const ledger_row &row) {
                rows.push_back(row);
                d.ledger.push_back({row, us(h.env.now())});
            },
            rec_env);
        const std::vector<rec_sample> samples = rec.take();
        const rounds_result rr =
            build_rounds(pos, n, samples, rows, pc.cfg, h.cluster_map, t_origin, h.to_ns);
        if (!rr.ok) {
            d.problems.push_back(rr.why);
            say("fcp_clockdiag2: " + rr.why);
        }
        d.rounds.insert(d.rounds.end(), rr.rows.begin(), rr.rows.end());
        length_row l = attribute(pos, n, plan.m, r, rows, d.sp.ref);
        l.consistent = l.consistent && rr.ok;
        if (!samples.empty()) {
            l.t_start_us = us(samples.front().t);
            l.t_end_us = us(samples.back().t);
        }
        d.lengths.push_back(l);
        const bool miss = l.plan_missing || l.twin_missing;
        const char *what = !miss          ? "present"
                           : l.lost_flag2 ? "LOST (flag 2)"
                           : l.lost_round ? "LOST (round flags)"
                                          : "LOST (other batch flags)";
        char buf[256];
        std::snprintf(buf, sizeof buf,
                      "%2d n %8" PRIu64 "  m %6" PRIu64 "  %-24s first tries with flag 2 %3d of "
                      "%3d  median f/f_ref %.4f  reruns %d/%d",
                      pos, n, plan.m, what, l.first_flag2, l.first_tries, l.f_ratio_median,
                      l.batch_reruns, l.round_reruns);
        say(buf);
        h.flush(d);
    }
    during.push_back(read_battery("final", 0, 0));
    h.flush(d);
    return finish(0);
}

} // namespace fcp::bench::clockdiag2
