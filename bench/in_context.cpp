#include "in_context.hpp"

#include "piece_plans.hpp"
#include "random_plans.hpp"

#include "fcp/planner/compose.hpp"
#include "fcp/planner/counts.hpp"
#include "fcp/planner/errors.hpp"

#include <algorithm>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <utility>

namespace fcp::bench::in_context {

namespace pm = planner::model;

namespace {

// The most calls a rehearsed batch makes: the probe's doubling stops here whatever the estimate.
constexpr std::uint64_t kMaxRehearsedM = std::uint64_t{1} << 40;

session_config session_of(procedure p, const timer_config &cfg)
{
    session_config s;
    s.max_reruns = cfg.max_reruns;
    s.th = cfg.th;
    s.batch_pause_s = p == procedure::whole ? cfg.pause_s : 0.0;
    s.probe_pause_s = p == procedure::whole ? cfg.pause_s : 0.0;
    s.probe_min_ns = cfg.probe_min_ns;
    return s;
}

const char *kind_name(pm::piece_kind k)
{
    switch (k) {
    case pm::piece_kind::leaf:
        return "leaf";
    case pm::piece_kind::codelet_dit:
        return "codelet_dit";
    case pm::piece_kind::cmul_dit:
        return "cmul_dit";
    case pm::piece_kind::codelet_dif:
        return "codelet_dif";
    case pm::piece_kind::cmul_dif:
        return "cmul_dif";
    case pm::piece_kind::kernel_pass:
        return "kernel_pass";
    case pm::piece_kind::rader:
        return "rader";
    case pm::piece_kind::bluestein:
        return "bluestein";
    case pm::piece_kind::adapter_copy:
        return "adapter_copy";
    case pm::piece_kind::m1_pass:
        return "m1_pass";
    case pm::piece_kind::other:
        return "other";
    }
    return "?";
}

std::string u(std::uint64_t v)
{
    return std::to_string(v);
}

std::string context_text(const pm::context &c)
{
    return "n=" + u(c.n) + " B=" + u(c.B) + " m=" + u(c.m) + " src_mapped=" + u(c.src_mapped) +
           " dst_mapped=" + u(c.dst_mapped) + " in_place=" + u(c.in_place);
}

std::string path_text(const pm::map_path &path)
{
    std::string out;
    for (const pm::map_step &s : path) {
        if (!out.empty()) {
            out += '>';
        }
        out += s.k == pm::map_step::kind::gt_in    ? "gt_in("
               : s.k == pm::map_step::kind::gt_out ? "gt_out("
                                                   : "rader_in(";
        out += "n=" + u(s.n) + " v=" + u(s.v);
        if (!s.factors.empty()) {
            out += " f=";
            for (std::size_t i = 0; i < s.factors.size(); ++i) {
                out += (i == 0 ? "" : ",") + u(s.factors[i]);
            }
        }
        out += ')';
    }
    return out;
}

std::string fixed(double v, int decimals)
{
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", decimals, v);
    return buf;
}

std::string or_dash(const std::string &s)
{
    return s.empty() ? "-" : s;
}

// v in fixed point with at least 3 decimals and as many more as reading it back with strtod needs
// to give v itself: the reader then judges flag 4 on the value the timer judged.
std::string exact(double v)
{
    for (int decimals = 3;; ++decimals) {
        const std::string s = fixed(v, decimals);
        if (std::strtod(s.c_str(), nullptr) == v || decimals >= 40) {
            return s;
        }
    }
}

} // namespace

std::string ledger_header()
{
    return "n\twhat\tpiece\tcontext\tmaps\thash\theader\tops\tzeros\trehearsed\tm\tprobe\tns\tps"
           "\ttries\tnone\ttiming\tload\twait\tcounts";
}

std::string ledger_text(const ledger_line &l)
{
    char hash[17];
    std::snprintf(hash, sizeof hash, "%016" PRIx64, l.hash);
    std::string tries;
    for (const batch_try &t : l.t.tries) {
        if (!tries.empty()) {
            tries += ';';
        }
        tries += "b" + u(static_cast<std::uint64_t>(t.index)) + "." +
                 u(static_cast<std::uint64_t>(t.attempt)) + ":";
        if (t.rehearsed) {
            tries += "untimed";
        } else {
            tries += fixed(t.b.ns_per_call(), 3) + ":" + u(t.b.flags) + ":" +
                     fixed(t.b.frequency_hz / 1e9, 4);
        }
    }
    const bool timed = l.t.ns.has_value();
    return u(l.n) + "\t" + l.what + "\t" + or_dash(l.piece) + "\t" + or_dash(l.context) + "\t" +
           or_dash(l.maps) + "\t" + (l.hash == 0 ? std::string("NA") : std::string(hash)) + "\t" +
           (l.header == 0 ? "NA" : u(l.header)) + "\t" + u(l.ops) + "\t" + u(l.zeros) + "\t" +
           or_dash(l.rehearsed) + "\t" + (l.t.m == 0 ? "NA" : u(l.t.m)) + "\t" +
           u(static_cast<std::uint64_t>(l.t.probe_doublings)) + "\t" +
           (timed ? fixed(*l.t.ns, 3) : "NA") + "\t" +
           (timed ? u(static_cast<std::uint64_t>(std::llround(*l.t.ns * 1000.0))) : "NA") + "\t" +
           or_dash(tries) + "\t" + or_dash(l.none) + "\t" +
           u(static_cast<std::uint64_t>(l.timing)) + "\t" +
           (!l.load_read             ? std::string("-")
            : !std::isfinite(l.load) ? std::string("NA")
                                     : exact(l.load)) +
           "\t" +
           (l.wait.end == "none"
                ? std::string("-")
                : l.wait.end + ":" +
                      u(static_cast<std::uint64_t>(std::llround(l.wait.seconds * 1000.0))) + ":" +
                      u(static_cast<std::uint64_t>(l.wait.windows))) +
           "\t" + (l.counts ? "1" : "0");
}

unsigned flags_of(procedure)
{
    return kBatchFlags; // entry 15: pieces take flag 2 as well
}

std::optional<double> combine(std::vector<double> ns)
{
    if (ns.size() > 3) {
        throw std::invalid_argument("fcp::bench::in_context::combine: more than 3 batches");
    }
    std::sort(ns.begin(), ns.end());
    switch (ns.size()) {
    case 0:
        return std::nullopt;
    case 1:
        return ns[0];
    case 2:
        return (ns[0] + ns[1]) / 2;
    default:
        return ns[1];
    }
}

timing time_plan(const candidate &c, procedure p, ref::SplitMix64 &rng, const timer_config &cfg,
                 const reference &ref, const bench_env &e)
{
    const session_config s = session_of(p, cfg);
    timing t;
    candidate run = c;
    t.m = probe_after_pause(
        run, rng, s, e, [&t](int doubling, const batch &) { t.probe_doublings = doubling + 1; });
    if (t.m == 0) {
        return t;
    }
    run.m = t.m;
    std::vector<double> left;
    for (int i = 0; i < cfg.batches; ++i) {
        for (int a = 0; a <= cfg.max_reruns; ++a) {
            batch b = build_and_time(run, rng, s, e);
            b.flags = batch_flags(b, ref, cfg.th) & flags_of(p);
            t.tries.push_back({i, a, b, false});
            if (b.flags == 0) {
                left.push_back(b.ns_per_call());
                break;
            }
        }
    }
    t.ns = combine(std::move(left));
    return t;
}

double load_history::read(std::uint64_t from, const load_sample &end, double window_s)
{
    const double need_ns = window_s * 1e9;
    const auto opens = [&](const load_sample &s) {
        return s.t <= from && s.t <= end.t && ticks_to_ns(end.t - s.t) >= need_ns;
    };
    // The samples are in time order, so those that can open the window come first.
    while (s_.size() >= 2 && opens(s_[1])) {
        s_.pop_front();
    }
    const double load = !s_.empty() && opens(s_.front()) ? host_load(s_.front().c, end.c)
                                                         : std::numeric_limits<double>::infinity();
    s_.push_back(end);
    return load;
}

quiet_wait spin_until_quiet(const bench_env &e, const timer_config &cfg, load_sample last,
                            load_history &history,
                            const std::function<void(const quiet_window &)> &each)
{
    quiet_wait w;
    const std::uint64_t t0 = last.t;
    int quiet = 0;
    for (;;) {
        e.spin(cfg.wait_window_s);
        const load_sample next{e.now(), e.cpu()};
        history.add(next);
        ++w.windows;
        const double load = host_load(last.c, next.c);
        quiet = load <= cfg.th.max_host_load ? quiet + 1 : 0;
        w.seconds = ticks_to_ns(next.t - t0) / 1e9;
        last = next;
        if (each) {
            each({w.windows, load, quiet});
        }
        if (quiet >= cfg.quiet_windows) {
            w.end = "quiet";
            return w;
        }
        if (w.seconds >= cfg.wait_max_s) {
            w.end = "timeout";
            return w;
        }
    }
}

timing rehearse_plan(const candidate &c, ref::SplitMix64 &rng, const timer_config &cfg,
                     double estimate_ns, double stand_in_ns)
{
    if (!(estimate_ns > 0) || !std::isfinite(estimate_ns) || !(stand_in_ns >= 0)) {
        throw std::invalid_argument(
            "fcp::bench::in_context::rehearse_plan: an estimate that is not positive");
    }
    timing t;
    t.rehearsed = true;
    {
        instance inst = c.make(rng);
        inst.run(inst.ctx); // the probe's untimed call
        std::uint64_t m = 1;
        for (;; m <<= 1) {
            for (std::uint64_t k = 0; k < m; ++k) {
                inst.run(inst.ctx);
            }
            ++t.probe_doublings;
            if (static_cast<double>(m) * estimate_ns >= cfg.probe_min_ns || m >= kMaxRehearsedM) {
                break;
            }
        }
        if (inst.release) {
            inst.release();
        }
        t.m = m;
    }
    for (int i = 0; i < cfg.batches; ++i) {
        instance inst = c.make(rng);
        inst.run(inst.ctx); // the batch's untimed call
        for (std::uint64_t k = 0; k < t.m; ++k) {
            inst.run(inst.ctx);
        }
        batch b;
        b.m = t.m;
        b.layout = inst.layout;
        if (inst.release) {
            inst.release();
        }
        t.tries.push_back({i, 0, b, true});
    }
    t.ns = stand_in_ns;
    return t;
}

bool is_test(const length_table &t, std::uint64_t n)
{
    const split s = t.of(n);
    return s == split::test_a || s == split::test_b;
}

std::string test_length_in(const length_table &t, const std::vector<std::uint64_t> &nodes,
                           const format::plan &p, bool radices)
{
    for (std::uint64_t n : nodes) {
        if (is_test(t, n)) {
            return "node " + u(n);
        }
    }
    if (radices) {
        for (const format::op &o : p.ops) {
            if (o.opcode == format::kOpDft && is_test(t, o.radix)) {
                return "radix " + u(o.radix);
            }
        }
    }
    if (is_test(t, p.n)) {
        return "header " + u(p.n);
    }
    return "";
}

std::vector<std::uint64_t> node_lengths(const pm::piece_ref &p)
{
    std::vector<std::uint64_t> out{p.c.n};
    if (p.kind == pm::piece_kind::kernel_pass) {
        out.push_back(p.q);
    } else if (p.kind == pm::piece_kind::rader || p.kind == pm::piece_kind::bluestein) {
        out.push_back(p.M);
    }
    return out;
}

double stand_in_ns(const format::plan &p)
{
    return static_cast<double>(planner::objective(planner::op_counts(p))) * kRehearsalNsPerCount;
}

std::string piece_text(const pm::piece_ref &p)
{
    std::string s = kind_name(p.kind);
    switch (p.kind) {
    case pm::piece_kind::leaf:
        return s + " leaf=" + u(static_cast<unsigned>(p.leaf));
    case pm::piece_kind::adapter_copy:
        return s + " adapter=" + u(static_cast<unsigned>(p.adapter));
    case pm::piece_kind::codelet_dit:
    case pm::piece_kind::codelet_dif:
        return s + " r=" + u(p.r) + " l=" + u(p.l) + " after=" + u(p.after) + " edge=" + u(p.edge);
    case pm::piece_kind::cmul_dit:
    case pm::piece_kind::cmul_dif:
        return s + " r=" + u(p.r) + " l=" + u(p.l) + " after=" + u(p.after);
    case pm::piece_kind::kernel_pass:
        return s + " r=" + u(p.r) + " after=" + u(p.after) + " q=" + u(p.q);
    case pm::piece_kind::rader:
        return s + " q=" + u(p.q) + " M=" + u(p.M) + " padded=" + u(p.padded) +
               " fused=" + u(p.fused);
    case pm::piece_kind::bluestein:
        return s + " M=" + u(p.M);
    case pm::piece_kind::m1_pass:
        return s + " r=" + u(p.r) + " l=" + u(p.l) + " after=" + u(p.after) +
               " order=" + u(static_cast<unsigned>(p.order)) +
               " m1=" + u(static_cast<unsigned>(p.m1)) + " on_out=" + u(p.on_out);
    case pm::piece_kind::other:
        return s;
    }
    return s;
}

timer::timer(std::uint64_t n, const timer_options &o, timer_hooks h, ref::SplitMix64 &rng)
    : n_(n), o_(o), h_(std::move(h)), rng_(rng)
{
    if (o_.table == nullptr || !o_.table->ok()) {
        throw std::invalid_argument("fcp::bench::in_context::timer: no length table");
    }
    if (o_.rehearsal && o_.table->of(n) != split::train) {
        throw std::invalid_argument("fcp::bench::in_context::timer: " + u(n) +
                                    " is not a train length; a rehearsal plans train lengths only");
    }
    if (!o_.rehearsal && !is_test(*o_.table, n)) {
        throw std::invalid_argument("fcp::bench::in_context::timer: " + u(n) +
                                    " is not a test length; eval mode plans test lengths only");
    }
    if (!h_.make_factory || (o_.rehearsal && !h_.estimate_ns) || !h_.ledger) {
        throw std::invalid_argument("fcp::bench::in_context::timer: a hook is missing");
    }
    if (o_.cfg.timings < 1 || o_.cfg.quiet_windows < 1 || !(o_.cfg.wait_window_s > 0) ||
        !(o_.cfg.load_window_s > 0) || !(o_.cfg.wait_max_s >= 0)) {
        throw std::invalid_argument("fcp::bench::in_context::timer: entry 16's values");
    }
    // The history opens as a length's does in the harness: a sample, then a spin of the window, so
    // that the first timing has a sample old enough behind it.
    if (o_.since) {
        history_.add(*o_.since);
    } else {
        history_.add({h_.env.now(), h_.env.cpu()});
        h_.env.spin(o_.cfg.load_window_s);
    }
}

std::optional<pm::cost_t> timer::piece(const pm::piece_ref &p, const pm::shape_list &s)
{
    const std::string key = pm::shapes_key(s);
    if (const auto it = pieces_.find(key); it != pieces_.end()) {
        return it->second;
    }
    ledger_line line;
    line.n = n_;
    line.what = "piece";
    line.piece = piece_text(p);
    line.context = context_text(p.c);
    if (!p.src_map.empty() || !p.dst_map.empty()) {
        line.maps = "src " + path_text(p.src_map) + "; dst " + path_text(p.dst_map);
    }
    std::optional<pm::cost_t> out;
    std::optional<planner::piece_plan> pp;
    try {
        pp = pm::plan_of(p, o_.inverse);
    } catch (const planner::unlowerable &e) {
        line.none = std::string("no plan: ") + e.what();
        h_.ledger(line);
    }
    if (pp) {
        if (!pm::same_shapes(*pp, s)) {
            throw std::logic_error("fcp::bench::in_context::timer: the plan of " + line.piece +
                                   " (" + line.context + ") does not hold the DP's ops");
        }
        line.zeros = pp->zeros;
        out = run(line, pp->plan, node_lengths(p), procedure::piece, true);
    }
    pieces_.emplace(key, out);
    return out;
}

std::optional<pm::cost_t> timer::whole(const planner::tree &t, bool inverse, bool in_place)
{
    if (inverse != o_.inverse) {
        throw std::logic_error("fcp::bench::in_context::timer: a tree of the other direction");
    }
    const std::string text = planner::to_text(t);
    const std::string key =
        std::string(o_.wholes == procedure::whole ? "w" : "r") + (in_place ? "i " : "o ") + text;
    if (const auto it = wholes_.find(key); it != wholes_.end()) {
        return it->second;
    }
    ledger_line line;
    line.n = n_;
    line.what = o_.wholes == procedure::whole ? "whole" : "root";
    line.piece = text;
    line.context = in_place ? "in_place" : "out_of_place";
    std::optional<pm::cost_t> out;
    std::optional<format::plan> p;
    try {
        p = planner::lower(t, inverse, in_place);
    } catch (const planner::unlowerable &e) {
        line.none = std::string("no plan: ") + e.what();
        h_.ledger(line);
    }
    if (p) {
        // A tree of n timed whole is a plan of n (docs/prereg.md section 2: train plans are timed
        // whole), so its own length and header decide, not its nodes' or radices.
        out = run(line, *p, {t.n}, o_.wholes, false);
    }
    wholes_.emplace(key, out);
    return out;
}

std::optional<pm::cost_t> timer::run(ledger_line &line, const format::plan &p,
                                     const std::vector<std::uint64_t> &nodes, procedure how,
                                     bool radices)
{
    auto blob = std::make_shared<const std::vector<std::uint8_t>>(format::serialize(p));
    line.hash = planner::sample::fnv1a(*blob);
    line.header = p.n;
    line.ops = p.ops.size();
    if (o_.rehearsal) {
        line.rehearsed = test_length_in(*o_.table, nodes, p, radices);
    }
    const candidate c{line.what + "." + std::to_string(timed_ + rehearsed_), h_.make_factory(blob),
                      0};
    if (!line.rehearsed.empty()) {
        line.t = rehearse_plan(c, rng_, o_.cfg, h_.estimate_ns(p), stand_in_ns(p));
        history_.add({h_.env.now(), h_.env.cpu()}); // it ran: a sample for the windows after it
        ++rehearsed_;
        if (!line.t.ns) {
            line.none = "no m: the probe found none";
        }
        h_.ledger(line);
    } else {
        ++timed_;
        // Entry 16: timed again after a wait while its host load was over h or it has no batch
        // left, up to cfg.timings times; the last timing counts.
        for (line.timing = 1;; ++line.timing) {
            // A sample at the probe: a timing of the window or longer is read over itself.
            const std::uint64_t from = h_.env.now();
            history_.add({from, h_.env.cpu()});
            line.t = time_plan(c, how, rng_, o_.cfg, o_.ref, h_.env);
            const load_sample end{h_.env.now(), h_.env.cpu()};
            line.load_read = true;
            line.load = history_.read(from, end, o_.cfg.load_window_s);
            const bool flag4 = !(line.load <= o_.cfg.th.max_host_load);
            const bool lost = line.t.m != 0 && !line.t.ns;
            line.counts = !(flag4 || lost) || line.timing >= o_.cfg.timings;
            line.none = line.t.ns       ? ""
                        : line.t.m == 0 ? "no m: the probe found none"
                                        : "no batch left";
            h_.ledger(line);
            if (line.counts) {
                break;
            }
            ++again_;
            line.wait = spin_until_quiet(h_.env, o_.cfg, end, history_, h_.window);
        }
    }
    if (!line.t.ns) {
        return std::nullopt;
    }
    return static_cast<pm::cost_t>(std::llround(*line.t.ns * 1000.0));
}

} // namespace fcp::bench::in_context
