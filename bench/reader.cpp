// The ledger reader (bench/reader.hpp).
#include "reader.hpp"

#include "digest.hpp"
#include "in_context.hpp"
#include "launch.hpp"

#include "gate.hpp"
#include "outcomes.hpp"
#include "table.hpp"

#include "b2.hpp"
#include "node_ops.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/tree.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace fcp::bench::reader {

namespace {

using slot::candidate_spec;
using slot::cell_row;
using slot::list_row;

const std::string kNA = "NA";

// Deviation 9's report: more than 2% from the reference, whatever flag 2's tolerance is.
constexpr double kPieceFrequencyTol = 0.02;

[[noreturn]] void refuse(const std::string &what)
{
    throw std::invalid_argument(what);
}

std::vector<std::string> split(const std::string &s, char by)
{
    std::vector<std::string> out(1);
    for (const char c : s) {
        if (c == by) {
            out.emplace_back();
        } else {
            out.back() += c;
        }
    }
    return out;
}

// The lines of a file whose first line is `header`, without it. Every line ends in a newline: a
// file cut off inside a line is refused.
std::vector<std::string> lines_of(const std::string &name, const std::string &text,
                                  const std::string &header)
{
    if (text.empty() || text.back() != '\n') {
        refuse(name + " is empty, or is cut off inside a line");
    }
    std::vector<std::string> v = split(text, '\n');
    v.pop_back();
    if (v.front() != header) {
        refuse(name + " does not open with its header");
    }
    v.erase(v.begin());
    return v;
}

std::string need(const file_source &f, const std::string &name)
{
    const std::optional<std::string> t = f(name);
    if (!t) {
        refuse("no " + name);
    }
    return *t;
}

std::uint64_t whole(const std::string &s, const std::string &what)
{
    if (s.empty() || s.size() > 19 || s.find_first_not_of("0123456789") != std::string::npos) {
        refuse(what + ": \"" + s + "\" is not a whole number");
    }
    return std::strtoull(s.c_str(), nullptr, 10);
}

int small(const std::string &s, const std::string &what)
{
    const std::uint64_t v = whole(s, what);
    if (v > 1000000000) {
        refuse(what + ": " + s + " is too large");
    }
    return static_cast<int>(v);
}

// A finite number; `s` may go on after a blank ("0.1 (spin)") only when `head` is set.
double real(const std::string &s, const std::string &what, bool head = false)
{
    char *end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (s.empty() || end == s.c_str() || !std::isfinite(v) ||
        (*end != '\0' && !(head && *end == ' '))) {
        refuse(what + ": \"" + s + "\" is not a number");
    }
    return v;
}

std::string fixed(double v, int decimals)
{
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.*f", decimals, v);
    return buf;
}

std::string value(const aa::key_values &kv, const std::string &key, const std::string &file)
{
    const std::string v = launch::value_of(kv, key);
    if (v.empty()) {
        refuse(file + " has no " + key);
    }
    return v;
}

std::string kv_text(const aa::key_values &kv)
{
    std::string s = "key\tvalue\n";
    for (const auto &[k, v] : kv) {
        s += k + "\t" + v + "\n";
    }
    return s;
}

std::string at(const micro::ledger_rec &r)
{
    return "round " + std::to_string(r.r.round) + " try " + std::to_string(r.r.round_try) + ", " +
           r.r.id + " batch try " + std::to_string(r.r.batch_try);
}

// The flags 1, 2, 3 and 5 that a line's counters give, against the line's. A batch whose counters
// could not be read carries flag 1, which no column shows, so flag 1 may be there without its
// cause; it may not be absent with it. Of the round's flags, only a kept sentinel has one.
void check_batch_flags(const micro::ledger_rec &l, const rules &r)
{
    const unsigned round = l.r.b.flags & ~static_cast<unsigned>(kBatchFlags);
    if (round != 0 &&
        !(round == kFlagSentinel && l.r.id == "sentinel" && l.r.b.flags == kFlagSentinel)) {
        refuse(at(l) + ": flags " + std::to_string(l.r.b.flags) + " on a batch");
    }
    const unsigned want = batch_flags(l.r.b, r.ref, r.th);
    const unsigned got = l.r.b.flags & kBatchFlags;
    if (((want ^ got) & ~static_cast<unsigned>(kFlagOffPCore)) != 0 ||
        ((want & ~got) & kFlagOffPCore) != 0) {
        refuse(at(l) + ": flags " + std::to_string(got) + ", but its counters give " +
               std::to_string(want));
    }
}

} // namespace

micro::ledger_rec parse_ledger_line(const std::string &line)
{
    const std::vector<std::string> f = split(line, '\t');
    if (f.size() != 20) {
        refuse("a ledger line of " + std::to_string(f.size()) + " fields, not 20");
    }
    micro::ledger_rec r;
    r.group = small(f[0], "group");
    r.r.n = whole(f[1], "n");
    r.r.round = f[2] == "probe" ? kProbeRound : small(f[2], "round");
    r.r.round_try = small(f[3], "round_try");
    r.r.id = f[4];
    r.r.batch_try = small(f[5], "batch_try");
    batch &b = r.r.b;
    b.m = whole(f[6], "m");
    b.ticks = whole(f[7], "ticks");
    b.cycles = whole(f[9], "cycles");
    b.pcycles = whole(f[10], "pcycles");
    b.instructions = whole(f[11], "instructions");
    b.csw = whole(f[12], "csw");
    b.pageouts = whole(f[13], "pageouts");
    b.frequency_hz = real(f[14], "frequency_hz");
    b.flags = static_cast<unsigned>(small(f[15], "flags"));
    r.r.accepted = f[16] == "1";
    b.pause_us = real(f[17], "pause_us");
    b.layout = f[18] == kNA ? "" : f[18];
    r.t_us = real(f[19], "t_us");
    // Every field reads back, and ns_per_call is m's and ticks' own.
    if (r.format() != line) {
        refuse("it does not read back to itself");
    }
    return r;
}

replayed replay(const std::vector<micro::ledger_rec> &lines,
                const std::vector<candidate_spec> &specs, const rules &r)
{
    const std::size_t k = specs.size();
    replayed out;
    out.cells.resize(k);
    std::map<std::string, std::size_t> place;
    std::size_t b2 = k;
    for (std::size_t i = 0; i < k; ++i) {
        out.cells[i].id = specs[i].key;
        place[specs[i].key] = i;
        if (std::find(specs[i].roles.begin(), specs[i].roles.end(), "b2_1") !=
            specs[i].roles.end()) {
            b2 = i;
        }
    }
    const bool twin = k > 0 && specs.back().key == slot::kTwinKey;
    if (twin && b2 == k) {
        refuse("a twin with no b2_1");
    }
    const std::size_t probed = k - (twin ? 1 : 0);
    const std::uint64_t n = k > 0 ? specs[0].n : 0;

    std::size_t i = 0;
    const auto more = [&] { return i < lines.size(); };
    const auto place_of = [&](const micro::ledger_rec &l) {
        const auto it = place.find(l.r.id);
        if (it == place.end() || l.r.n != n) {
            refuse(at(l) + ": not a candidate of n = " + std::to_string(n));
        }
        return it->second;
    };

    // The probes: one per candidate but the twin, B2_1's first when there is a twin, the rest in
    // the candidates' order, each doubling m from 1 to the first batch of probe_min_ns or more.
    std::vector<std::size_t> probe_order;
    if (twin) {
        probe_order.push_back(b2);
    }
    for (std::size_t c = 0; c < probed; ++c) {
        if (!twin || c != b2) {
            probe_order.push_back(c);
        }
    }
    for (const std::size_t c : probe_order) {
        std::uint64_t m = 0;
        for (int d = 0; m == 0; ++d) {
            if (!more() || lines[i].r.round != kProbeRound || place_of(lines[i]) != c ||
                lines[i].r.batch_try != d || d > 63 ||
                lines[i].r.b.m != (std::uint64_t{1} << static_cast<unsigned>(d))) {
                refuse("the probe of " + specs[c].key + " breaks off, or is out of its order");
            }
            if (ticks_to_ns(lines[i].r.b.ticks) >= r.probe_min_ns) {
                m = lines[i].r.b.m;
            }
            ++i;
        }
        out.cells[c].m = m;
    }
    if (twin) {
        out.cells.back().m = out.cells[b2].m;
    }

    // One logical batch: its tries in a row, each re-run while the one before it is flagged, up to
    // max_reruns times. Returns its kept line, or none when every try is flagged.
    const auto batch_at = [&](int round, int round_try, const std::string &id) {
        const micro::ledger_rec *kept = nullptr;
        int tries = 0;
        while (kept == nullptr && tries <= r.max_reruns) {
            if (!more() || lines[i].r.round != round || lines[i].r.round_try != round_try ||
                lines[i].r.id != id || lines[i].r.batch_try != tries) {
                refuse("round " + std::to_string(round) + " try " + std::to_string(round_try) +
                       ": " + id + "'s batch try " + std::to_string(tries) + " is not there");
            }
            const micro::ledger_rec &l = lines[i];
            check_batch_flags(l, r);
            const bool clean = (l.r.b.flags & kBatchFlags) == 0;
            if (l.r.accepted != clean) {
                refuse(at(l) + ": accepted against its flags");
            }
            if (clean) {
                kept = &l;
            }
            ++tries;
            ++i;
        }
        ++out.logical_batches;
        out.still_flagged += kept == nullptr ? 1 : 0;
        return kept;
    };

    std::vector<bool> missing(k, false);
    for (int round = 0; round < r.rounds && !out.all_missing; ++round) {
        std::vector<std::size_t> live;
        for (std::size_t c = 0; c < k; ++c) {
            if (!r.stop_missing || !missing[c]) {
                live.push_back(c);
            }
        }
        if (live.empty()) {
            out.not_run += (r.rounds - round) * static_cast<int>(k);
            break;
        }
        bool kept_round = false;
        for (int rt = 0; rt <= r.max_reruns && !kept_round; ++rt) {
            unsigned round_flags = 0;
            const micro::ledger_rec *s = batch_at(round, rt, "sentinel");
            if (s == nullptr) {
                round_flags |= kFlagSentinel; // deviation 4: no clean sentinel to judge
            } else {
                if (s->r.n != aa::kSentinelN || s->r.b.m != r.ref.sentinel_m) {
                    refuse(at(*s) + ": not the preflight's sentinel");
                }
                const bool off =
                    sentinel_off(s->r.b.ns_per_call(), r.ref.sentinel_ns, r.th.sentinel_tol);
                if (off != ((s->r.b.flags & kFlagSentinel) != 0)) {
                    refuse(at(*s) + ": flag 6 is not what its time gives");
                }
                round_flags |= off ? static_cast<unsigned>(kFlagSentinel) : 0U;
            }
            std::vector<const micro::ledger_rec *> got(k, nullptr);
            std::set<std::size_t> left(live.begin(), live.end());
            while (!left.empty()) {
                if (!more()) {
                    refuse("round " + std::to_string(round) + " breaks off");
                }
                const std::size_t c = place_of(lines[i]);
                if (left.erase(c) == 0) {
                    refuse(at(lines[i]) + ": timed twice in the round, or after it stopped");
                }
                const std::size_t first = i;
                got[c] = batch_at(round, rt, specs[c].key);
                for (std::size_t j = first; j < i; ++j) {
                    if (lines[j].r.b.m != out.cells[c].m || place_of(lines[j]) != c) {
                        refuse(at(lines[j]) + ": not its probe's m");
                    }
                }
            }
            out.not_run += static_cast<int>(k - live.size());
            // The marker of a flagged round. Flag 4's load is not in the ledger: the marker is.
            const bool marked = more() && lines[i].r.id == micro::kRoundId &&
                                lines[i].r.round == round && lines[i].r.round_try == rt;
            if (marked) {
                const unsigned f = lines[i].r.b.flags;
                if ((f & ~static_cast<unsigned>(kRoundFlags)) != 0 || f == 0 ||
                    (f & kFlagSentinel) != round_flags) {
                    refuse(at(lines[i]) + ": flags " + std::to_string(f) + " are not the round's");
                }
                ++i;
                continue;
            }
            if (round_flags != 0) {
                refuse("round " + std::to_string(round) + " try " + std::to_string(rt) +
                       " has flag 6 and was kept");
            }
            kept_round = true;
            for (const std::size_t c : live) {
                if (got[c] == nullptr) {
                    missing[c] = true;
                } else {
                    out.cells[c].ns.push_back(got[c]->r.b.ns_per_call());
                }
            }
        }
        out.all_missing = !kept_round;
    }
    if (more()) {
        refuse(at(lines[i]) + ": a line after the try's end");
    }
    for (std::size_t c = 0; c < k; ++c) {
        cell &x = out.cells[c];
        x.missing = out.all_missing || missing[c];
        if (!x.missing) {
            x.T = median(x.ns);
        }
    }
    return out;
}

namespace {

rules rules_of(const aa::key_values &start)
{
    const std::string file = "start.tsv";
    rules r;
    r.rounds = small(value(start, "rounds", file), "rounds");
    r.max_reruns = small(value(start, "max_reruns", file), "max_reruns");
    const std::string stop = value(start, "stop_missing", file);
    if (stop.rfind("1", 0) != 0 && stop.rfind("0", 0) != 0) {
        refuse("start.tsv: stop_missing " + stop);
    }
    r.stop_missing = stop[0] == '1';
    r.probe_min_ns = real(value(start, "probe_min_ns", file), "probe_min_ns");
    r.th.frequency_tol = real(value(start, "frequency_tol", file), "frequency_tol");
    r.th.sentinel_tol = real(value(start, "sentinel_tol", file), "sentinel_tol");
    r.th.max_csw = whole(value(start, "max_csw", file), "max_csw");
    r.th.max_host_load = real(value(start, "max_host_load", file), "max_host_load");
    r.ref.sentinel_m = whole(value(start, "sentinel_m", file), "sentinel_m");
    r.ref.sentinel_ns = real(value(start, "sentinel_ns", file), "sentinel_ns");
    r.ref.frequency_hz =
        real(value(start, "reference_frequency_hz", file), "reference_frequency_hz");
    return r;
}

// The start record of fcp_slot's in the mode read, and its slot and attempt.
aa::key_values start_of(const file_source &f, reading as, slot::slot_id &slot, int &number,
                        bool &smoke)
{
    const aa::key_values start = launch::parse_kv(need(f, "start.tsv"));
    if (launch::value_of(start, "tool") != "fcp_slot") {
        refuse("start.tsv is not fcp_slot's");
    }
    const std::string mode = value(start, "mode", "start.tsv");
    if (as == reading::eval && mode != "eval") {
        refuse("mode \"" + mode + "\", not eval mode's");
    }
    if (as == reading::rehearsal && mode != "rehearsal" && mode != "rehearsal smoke") {
        refuse("mode \"" + mode +
               "\", not a rehearsal's. A slot's times are blind until its sessions have ended and "
               "are pushed (docs/prereg.md section 3): --eval checks that and reads them");
    }
    smoke = mode == "rehearsal smoke";
    if (!slot::parse_slot(value(start, "slot", "start.tsv"), slot)) {
        refuse("start.tsv: slot " + launch::value_of(start, "slot"));
    }
    number = small(value(start, "attempt", "start.tsv"), "attempt");
    return start;
}

constexpr const char *kCutOff =
    "no end record: the attempt was cut off. fcp_launch --push-record settles it under rule (d)";

// The end record, empty when the attempt was cut off before it wrote one.
aa::key_values end_of(const file_source &f)
{
    const aa::key_values end = launch::parse_kv(f("end.tsv").value_or(""));
    return launch::value_of(end, "exit").empty() ? aa::key_values{} : end;
}

// What the launcher makes of the attempt's files: valid, void or stopped.
launch::judged judged_of(const file_source &f, slot::slot_id slot, int number,
                         const aa::key_values &start, const aa::key_values &end)
{
    launch::record_dir r;
    r.slot = slot::name_of(slot);
    r.attempt = number;
    r.start = start;
    r.end = end;
    r.voids = launch::parse_kv(f("void.tsv").value_or(""));
    r.launch = launch::parse_kv(f(launch::kLaunchFile).value_or(""));
    r.settled = launch::parse_kv(f(launch::kSettledFile).value_or(""));
    launch::judged j;
    std::string why;
    if (!launch::judge(r, j, why)) {
        refuse(why);
    }
    return j;
}

std::vector<try_row> read_tries(const std::string &text)
{
    std::vector<try_row> out;
    for (const std::string &line : lines_of("tries.tsv", text, try_row::header())) {
        const std::vector<std::string> f = split(line, '\t');
        if (f.size() != 9) {
            refuse("tries.tsv: a line of " + std::to_string(f.size()) + " fields");
        }
        try_row t;
        t.pos = small(f[0], "tries.tsv: pos");
        t.group = small(f[1], "tries.tsv: group");
        t.n = whole(f[2], "tries.tsv: n");
        t.attempt = small(f[3], "tries.tsv: attempt");
        t.wait_end = f[4];
        t.wait_s = real(f[5], "tries.tsv: wait_s");
        t.windows = small(f[6], "tries.tsv: windows");
        t.t_us = real(f[7], "tries.tsv: t_us");
        t.lost = f[8] == "lost";
        t.stopped = f[8] == "stopped";
        if (t.format() != line) {
            refuse("tries.tsv: a line that does not read back to itself");
        }
        // Positions count up from 1, a length's tries from 0, and only a lost try is followed by
        // another of its length.
        const bool next = out.empty()      ? t.pos == 1 && t.attempt == 0
                          : t.attempt == 0 ? t.pos == out.back().pos + 1 && t.t_us > out.back().t_us
                                           : t.pos == out.back().pos && t.n == out.back().n &&
                                                 t.attempt == out.back().attempt + 1 &&
                                                 out.back().lost && t.t_us > out.back().t_us;
        if (!next || (!out.empty() && out.back().stopped)) {
            refuse("tries.tsv: out of order at n " + f[2] + ", attempt " + f[3]);
        }
        out.push_back(t);
    }
    return out;
}

// What is left of a file that was cut off, up to its last whole line.
std::string whole_lines(const std::string &text)
{
    return text.substr(0, text.rfind('\n') + 1);
}

// The tries of an attempt that was cut off, less those of the length it was in. fcp_slot writes a
// length's cells once its last try has ended, so a length is complete when cells.tsv has them all.
std::vector<try_row> completed_tries(std::vector<try_row> tries, const std::string &cells,
                                     const std::map<std::uint64_t, std::vector<list_row>> &lengths)
{
    std::map<std::uint64_t, std::size_t> rows;
    for (const std::string &line : lines_of("cells.tsv", cells, cell_row::header())) {
        ++rows[whole(line.substr(0, line.find('\t')), "cells.tsv: n")];
    }
    std::erase_if(tries, [&](const try_row &t) {
        const auto l = lengths.find(t.n);
        const auto r = rows.find(t.n);
        return l != lengths.end() &&
               (r == rows.end() || r->second != slot::candidates_of(l->second).size());
    });
    return tries;
}

// Every window of waits.tsv belongs to the wait before one try, which counts them. An attempt that
// was cut off has windows of tries that it lacks.
void check_waits(const std::string &text, const std::vector<try_row> &tries, bool cut_off)
{
    std::map<std::pair<std::uint64_t, int>, int> windows;
    for (const std::string &line : lines_of("waits.tsv", text, slot::wait_row::header())) {
        const std::vector<std::string> f = split(line, '\t');
        if (f.size() != split(slot::wait_row::header(), '\t').size()) {
            refuse("waits.tsv: a line of " + std::to_string(f.size()) + " fields");
        }
        ++windows[{whole(f[1], "waits.tsv: n"), small(f[2], "waits.tsv: attempt")}];
    }
    for (const try_row &t : tries) {
        const auto it = windows.find({t.n, t.attempt});
        const int got = it == windows.end() ? 0 : it->second;
        if (got != t.windows) {
            refuse("waits.tsv has " + std::to_string(got) + " windows before n " +
                   std::to_string(t.n) + "'s try " + std::to_string(t.attempt) + ", tries.tsv " +
                   std::to_string(t.windows));
        }
        windows.erase({t.n, t.attempt});
    }
    if (!windows.empty() && !cut_off) {
        refuse("waits.tsv has a wait before no try of tries.tsv");
    }
}

// A file against what the ledger gives; the first line that differs is named by number, since a
// line can hold a time. An attempt that was cut off may have more than its complete lengths give.
void same(const std::string &name, const std::string &has, const std::string &gives,
          bool cut_off = false)
{
    if (has == gives || (cut_off && has.rfind(gives, 0) == 0)) {
        return;
    }
    const std::vector<std::string> a = split(has, '\n'), b = split(gives, '\n');
    std::size_t i = 0;
    while (i < a.size() && i < b.size() && a[i] == b[i]) {
        ++i;
    }
    refuse(name + " is not what the ledger gives, from line " + std::to_string(i + 1));
}

} // namespace

attempt read_attempt(const file_source &f, const std::vector<list_row> &rows,
                     const std::string &list_sha256, reading as)
{
    attempt a;
    const aa::key_values start = start_of(f, as, a.slot, a.number, a.smoke);
    if (slot::is_part(a.slot)) {
        refuse("a part of " + slot::name_of(a.slot) + ": read it with --parts");
    }
    if (value(start, "plan_list_sha256", "start.tsv") != list_sha256) {
        refuse("start.tsv names another plan list (SHA-256 " +
               value(start, "plan_list_sha256", "start.tsv") + ")");
    }
    const rules r = rules_of(start);
    if (r.rounds != (a.smoke ? slot::kSmokeRounds : slot::kRounds)) {
        refuse("start.tsv: " + std::to_string(r.rounds) + " rounds");
    }
    const std::map<std::uint64_t, std::vector<list_row>> lengths = slot::by_length(rows);
    const aa::key_values end = end_of(f);
    const bool cut_off = end.empty();
    if (cut_off) {
        // The launcher's verdict first: without one, nothing of the attempt is settled.
        const launch::judged j = judged_of(f, a.slot, a.number, start, end);
        if (j.what == launch::outcome::unresolved) {
            refuse(f(launch::kLaunchFile)
                       ? "no end record, and the attempt is not settled: " + j.why
                       : std::string(kCutOff));
        }
        a.tries = completed_tries(read_tries(whole_lines(need(f, "tries.tsv"))),
                                  whole_lines(need(f, "cells.tsv")), lengths);
        check_waits(whole_lines(need(f, "waits.tsv")), a.tries, true);
    } else {
        a.tries = read_tries(need(f, "tries.tsv"));
        check_waits(need(f, "waits.tsv"), a.tries, false);
    }

    int logical = 0, still = 0, not_run = 0;
    slot::void_check::written_check first;
    std::string order, times = slot::times_header() + "\n",
                       gate_times = slot::gate_times_header() + "\n";
    std::size_t done = 0;
    for (std::size_t t = 0; t < a.tries.size();) {
        const std::uint64_t n = a.tries[t].n;
        const std::string name = "n " + std::to_string(n);
        const auto at_n = lengths.find(n);
        if (at_n == lengths.end() || a.tries[t].group != std::distance(lengths.begin(), at_n)) {
            refuse("tries.tsv: " + name + " is not the list's, or has another place in it");
        }
        order += (order.empty() ? "" : ",") + std::to_string(n);
        const std::vector<candidate_spec> specs = slot::candidates_of(at_n->second);
        // The length's lines, over its files' parts.
        std::vector<micro::ledger_rec> lines;
        for (int p = 1;; ++p) {
            const std::string file = slot::ledger_name(n, p);
            const std::optional<std::string> text = f(file);
            if (!text) {
                break;
            }
            int at_line = 1; // the header's
            for (const std::string &line : lines_of(file, *text, micro::ledger_rec::header())) {
                ++at_line;
                try {
                    lines.push_back(parse_ledger_line(line));
                } catch (const std::invalid_argument &e) {
                    refuse(file + " line " + std::to_string(at_line) + ": " + e.what());
                }
            }
        }
        a.ledger_lines += lines.size();
        std::size_t from = 0;
        replayed last;
        bool stopped = false;
        for (; t < a.tries.size() && a.tries[t].n == n; ++t) {
            // A try's lines are those from its start to the next try's.
            const bool more = t + 1 < a.tries.size() && a.tries[t + 1].n == n;
            std::size_t to = from;
            while (to < lines.size() && (!more || lines[to].t_us < a.tries[t + 1].t_us)) {
                ++to;
            }
            if (from < to && lines[from].t_us < a.tries[t].t_us) {
                refuse(name + ": ledger lines from before its try " +
                       std::to_string(a.tries[t].attempt));
            }
            stopped = a.tries[t].stopped;
            if (stopped) {
                break; // a blob failed inside the try: none of its batches count
            }
            try {
                last = replay({lines.begin() + static_cast<std::ptrdiff_t>(from),
                               lines.begin() + static_cast<std::ptrdiff_t>(to)},
                              specs, r);
            } catch (const std::invalid_argument &e) {
                refuse(name + ", try " + std::to_string(a.tries[t].attempt) + ": " + e.what());
            }
            if (last.all_missing != a.tries[t].lost) {
                refuse("tries.tsv: " + name + ", try " + std::to_string(a.tries[t].attempt) +
                       " is not what the ledger gives");
            }
            logical += last.logical_batches;
            still += last.still_flagged;
            not_run += last.not_run;
            if (a.tries[t].attempt == 0) {
                first.logical_batches += last.logical_batches;
                first.still_flagged += last.still_flagged;
                first.not_run += last.not_run;
            }
            from = to;
        }
        if (stopped) {
            break;
        }
        std::vector<cell_row> of_n;
        for (std::size_t c = 0; c < specs.size(); ++c) {
            of_n.push_back(slot::measured_row(specs[c], last.cells[c]));
            if (!a.smoke) {
                times += slot::times_line(a.slot, of_n.back()) + "\n";
            }
        }
        if (slot::is_gate(a.slot) && !a.smoke) {
            gate_times += slot::gate_times_line(a.slot, n, of_n) + "\n";
        }
        a.cells.insert(a.cells.end(), of_n.begin(), of_n.end());
        ++done;
    }
    const std::string exit = launch::value_of(end, "exit");
    a.complete = done == lengths.size() && exit == "0";
    if (!cut_off && (done == lengths.size()) != (exit == "0")) {
        refuse("end.tsv: exit " + exit + " with " + std::to_string(done) + " of " +
               std::to_string(lengths.size()) + " lengths in tries.tsv");
    }
    if (!cut_off && launch::value_of(end, "length_order") != (order.empty() ? kNA : order)) {
        refuse("end.tsv: length_order is not tries.tsv's");
    }

    a.verdict = slot::judge(a.slot, a.cells, lengths.size(), logical, still, a.complete, a.smoke);
    a.verdict.not_run = not_run;
    slot::judge_as_written(a.verdict, a.slot, a.cells, a.tries, first);

    std::string cells = cell_row::header() + "\n";
    for (const cell_row &c : a.cells) {
        cells += c.format() + "\n";
    }
    same("cells.tsv", need(f, "cells.tsv"), cells, cut_off);
    same("times.tsv", need(f, "times.tsv"), times, cut_off);
    same("gate-times.tsv", need(f, "gate-times.tsv"), gate_times, cut_off);
    if (!cut_off) { // void.tsv is written at the end
        same("void.tsv", need(f, "void.tsv"), kv_text(slot::void_lines(a.verdict)));
    }

    const launch::judged j = judged_of(f, a.slot, a.number, start, end);
    a.outcome = launch::name_of(j.what);
    a.why = j.why;
    return a;
}

std::string written_refusal(const attempt &a)
{
    using answer = slot::void_check::written_check::answer;
    const auto &w = a.verdict.written;
    if (!a.verdict.judged) {
        return "(b) and (c) were not judged";
    }
    std::string why;
    if (w.b != answer::no) {
        why =
            w.b == answer::yes
                ? "(b) as written would have voided it"
                : "whether (b) as written would have voided it depends on batches that did not run";
    }
    if (w.c) {
        why += (why.empty() ? "" : "; ") + std::string("(c) as written would have voided it");
    }
    return why;
}

// ---- The tables ---------------------------------------------------------------------------------

std::string theta_sha_in(const std::string &list_text)
{
    for (const std::string &line : split(list_text, '\n')) {
        if (line.rfind("# b2_1 theta ", 0) == 0) {
            const std::size_t k = line.rfind(" sha256 ");
            return k == std::string::npos ? "" : line.substr(k + 8);
        }
    }
    return "";
}

namespace {

struct lowered {
    std::vector<std::uint8_t> bytes;
    format::plan plan;
};

lowered lower_row(const list_row &r)
{
    lowered x;
    x.plan = planner::lower(planner::from_text(r.tree), false, false);
    x.bytes = format::serialize(x.plan);
    if (sha256_hex(x.bytes) != r.sha256) {
        refuse("the plan list: " + r.role + " at n " + std::to_string(r.n) +
               " does not have the listed bytes");
    }
    return x;
}

struct distinct {
    const list_row *row = nullptr;
    std::vector<std::uint8_t> head; // the first bytes, or all of them
    double predicted = 0;
};

// By the plans' bytes. Two heads that differ settle it, a whole plan that is the other's prefix
// among them; two that agree leave it to the whole bytes.
bool bytes_less(const distinct &a, const distinct &b)
{
    if (a.head != b.head) {
        return a.head < b.head;
    }
    return a.row->sha256 != b.row->sha256 && lower_row(*a.row).bytes < lower_row(*b.row).bytes;
}

} // namespace

std::string plans_table(const std::vector<list_row> &rows, const planner::model::theta &b2_1,
                        std::size_t head_bytes, bool no_choices)
{
    namespace pm = planner::model;
    namespace ao = analysis::outcomes;
    const pm::fixed_theta theta = pm::to_fixed(b2_1);
    std::string out = "n\tclass\trole\tkey\torder\tpredicted\n";
    for (const auto &[n, of_n] : slot::by_length(rows)) {
        std::map<std::string, distinct> plans; // by SHA-256
        std::map<std::string, const list_row *> by_role;
        for (const list_row &r : of_n) {
            if (r.role == slot::kVdspKey) {
                continue; // no plan bytes, and never a candidate for the best
            }
            by_role[r.role] = &r;
            if (plans.count(r.sha256) != 0) {
                continue;
            }
            lowered x = lower_row(r);
            distinct d;
            d.row = &r;
            d.predicted = pm::predicted(
                theta,
                pm::cost(theta, pm::features_of(pm::shapes_of(x.plan), pm::feature_params{})));
            x.bytes.resize(std::min(x.bytes.size(), head_bytes));
            d.head = std::move(x.bytes);
            plans.emplace(r.sha256, std::move(d));
        }
        std::vector<const distinct *> sorted;
        for (const auto &kv : plans) {
            sorted.push_back(&kv.second);
        }
        std::sort(sorted.begin(), sorted.end(),
                  [](const distinct *a, const distinct *b) { return bytes_less(*a, *b); });
        std::map<std::string, std::size_t> order;
        for (std::size_t i = 0; i < sorted.size(); ++i) {
            order[sorted[i]->row->sha256] = i;
        }
        const std::string head = std::to_string(n) + "\t" + slot::class_of(n) + "\t";
        const auto line = [&](const std::string &role, bool with_prediction) {
            const auto it = by_role.find(role);
            if (no_choices && (role == "b3m" || role == "b4")) {
                out += head + role + "\tNA\tNA\tNA\n";
                return;
            }
            if (it == by_role.end()) {
                out += head + role + "\t-\tNA\tNA\n";
                return;
            }
            const std::string &sha = it->second->sha256;
            out += head + role + "\t" + sha + "\t" + std::to_string(order.at(sha)) + "\t" +
                   (with_prediction ? analysis::g17(plans.at(sha).predicted) : kNA) + "\n";
        };
        for (const std::string_view p : ao::kPlannerNames) {
            line(std::string(p), p == "b2_1");
        }
        for (const auto &kv : by_role) {
            if (kv.first.rfind("audit_", 0) == 0) {
                line(kv.first, true);
            }
        }
    }
    return out;
}

namespace {

// The rows of a plans table at these lengths: a plan's place among its n's plans stays.
std::string plans_at(const std::string &plans, const std::set<std::uint64_t> &lengths)
{
    std::string out;
    for (const std::string &line : split(whole_lines(plans), '\n')) {
        const std::string n = line.substr(0, line.find('\t'));
        if (!line.empty() && (out.empty() || lengths.count(whole(n, "plans.tsv: n")) != 0)) {
            out += line + "\n";
        }
    }
    return out;
}

// An attempt that is reported beside its slot's result: the table of its set's plans, and the
// lengths it completed, which the set's tables keep.
struct beside {
    const std::string *plans = nullptr;
    const std::set<std::uint64_t> *lengths = nullptr;
};

std::map<std::string, std::string> set_tables(const std::array<attempt, 3> &a,
                                              const std::vector<list_row> &rows,
                                              const planner::model::theta *b2_1,
                                              const frozen_accuracy *accuracy,
                                              const beside *only = nullptr)
{
    const std::string set = slot::name_of(a[0].slot).substr(0, 1);
    const bool gate = slot::is_gate(a[0].slot);
    const bool with_gate = gate || set == "T"; // test-B confirms the gate (§6)
    std::string sessions = "session\tattempt\tlengths\tlengths_missing\tlogical_batches\t"
                           "still_flagged\tbatches_not_run\twritten_lengths_missing\t"
                           "written_still_flagged\twritten_batches_not_run\tas_written\n";
    bool written = true;
    for (std::size_t s = 0; s < a.size(); ++s) {
        const std::string want = set + std::to_string(s + 1);
        const std::string who = slot::name_of(a[s].slot) + "-" + std::to_string(a[s].number);
        if (slot::name_of(a[s].slot) != want) {
            refuse("the three attempts are not " + set + "1, " + set + "2 and " + set +
                   "3 in order: " + who);
        }
        if (a[s].smoke) {
            refuse(who + " is a smoke run, which has no session");
        }
        if (only == nullptr &&
            (a[s].outcome != launch::name_of(launch::outcome::valid) || !a[s].verdict.judged)) {
            refuse(who + " is no session: " + a[s].outcome +
                   (a[s].why.empty() ? "" : " (" + a[s].why + ")"));
        }
        const std::string no = written_refusal(a[s]);
        written = written && no.empty();
        const slot::void_check &v = a[s].verdict;
        sessions += want + "\t" + std::to_string(a[s].number) + "\t" + std::to_string(v.lengths) +
                    "\t" + std::to_string(v.missing) + "\t" + std::to_string(v.logical_batches) +
                    "\t" + std::to_string(v.still_flagged) + "\t" + std::to_string(v.not_run) +
                    "\t" + std::to_string(v.written.missing) + "\t" +
                    std::to_string(v.written.still_flagged) + "\t" +
                    std::to_string(v.written.not_run) + "\t" +
                    (no.empty() ? "computed" : "not computed: " + no) + "\n";
    }

    // The slot's lengths, where they are known apart from the list.
    const std::vector<std::uint64_t> of_slot =
        accuracy != nullptr ? accuracy->lengths : std::vector<std::uint64_t>{};

    // The three sessions' cells as one table, a length whose first try was lost missing in the
    // table as written.
    const auto table = [&](bool as_written, bool gate_table) {
        std::string out = (gate_table ? slot::gate_times_header() : slot::times_header()) + "\n";
        for (const attempt &x : a) {
            std::set<std::uint64_t> lost;
            for (const try_row &t : x.tries) {
                if (as_written && t.attempt == 0 && t.lost) {
                    lost.insert(t.n);
                }
            }
            std::map<std::uint64_t, std::vector<cell_row>> by_n;
            for (const cell_row &c : x.cells) {
                by_n[c.spec.n].push_back(c);
                by_n[c.spec.n].back().missing = c.missing || lost.count(c.spec.n) != 0;
            }
            // A length where no gate planner has a plan to time is not in the list, and the gate
            // drops it with its reason: its line is NA.
            if (gate_table) {
                for (const std::uint64_t n : of_slot) {
                    by_n[n];
                }
            }
            for (const auto &[n, cells] : by_n) {
                if (gate_table) {
                    out += slot::gate_times_line(x.slot, n, cells) + "\n";
                    continue;
                }
                for (const cell_row &c : cells) {
                    out += slot::times_line(x.slot, c) + "\n";
                }
            }
        }
        return out;
    };

    std::map<std::string, std::string> out;
    if (only == nullptr) {
        out["sessions.tsv"] = sessions;
    }
    // What the accuracy file leaves out at the slot's lengths, by (n, role).
    std::map<std::pair<std::uint64_t, std::string>, std::string> left_out;
    if (accuracy != nullptr) {
        const std::set<std::uint64_t> of(accuracy->lengths.begin(), accuracy->lengths.end());
        std::set<std::uint64_t> listed;
        for (const list_row &r : rows) {
            listed.insert(r.n);
        }
        // For the gate, a length that the list lacks is below, role by role.
        if (gate ? !std::includes(of.begin(), of.end(), listed.begin(), listed.end())
                 : listed != of) {
            refuse("the plan list does not have the slot's " + std::to_string(of.size()) +
                   " lengths");
        }
        std::string text = "n\trole\tverdict\n";
        for (const slot::accuracy_line &l : accuracy->lines) {
            if (of.count(l.n) != 0 && l.verdict != "pass") {
                left_out[{l.n, l.role}] = l.verdict;
                text += std::to_string(l.n) + "\t" + l.role + "\t" + l.verdict + "\n";
            }
        }
        out["accuracy.tsv"] = text;
    }
    for (const bool gate_table : {false, true}) {
        if (gate_table ? !with_gate : gate) {
            continue;
        }
        const std::string name = gate_table ? "gate-times" : "times";
        out[name + ".tsv"] = table(false, gate_table);
        if (written && only == nullptr) {
            out[name + "-written.tsv"] = table(true, gate_table);
        }
    }
    // Read back by the code that will use them, so that a table it refuses is never written.
    if (with_gate) {
        std::string excluded = "n\treason\n";
        std::map<std::uint64_t, std::vector<list_row>> by_n = slot::by_length(rows);
        for (const std::uint64_t n : of_slot) {
            by_n[n];
        }
        for (const auto &[n, of_n] : by_n) {
            std::string none, failed;
            for (const std::string_view c : analysis::kCandidateNames) {
                if (c == analysis::kCandidateNames[analysis::twin] ||
                    std::any_of(of_n.begin(), of_n.end(), [&](const list_row &r) {
                        return slot::played_role(r.role) == c;
                    })) {
                    continue;
                }
                const auto why = left_out.find({n, std::string(c)});
                if (accuracy != nullptr && why == left_out.end()) {
                    refuse("the plan list lacks " + std::string(c) + " at n " + std::to_string(n) +
                           ", and the accuracy file does not say why");
                }
                std::string &to =
                    accuracy != nullptr && why->second.rfind("no plan", 0) != 0 ? failed : none;
                to += (to.empty() ? "" : ", ") + std::string(c);
            }
            if (!none.empty() || !failed.empty()) {
                excluded += std::to_string(n) + "\t" +
                            (failed.empty() ? "" : "accuracy: " + failed) +
                            (failed.empty() || none.empty() ? "" : "; ") +
                            (none.empty() ? "" : "no plan: " + none) + "\n";
            }
        }
        out["excluded.tsv"] = excluded;
        std::istringstream ex(excluded);
        const std::map<std::uint64_t, std::string> left = analysis::parse_excluded(ex);
        for (const auto &[file, text] : out) {
            if (file.rfind("gate-times", 0) == 0) {
                std::istringstream in(text);
                analysis::gate_set_of(analysis::parse_times(in), left);
            }
        }
    }
    if (!gate) {
        if (only == nullptr && b2_1 == nullptr) {
            refuse("an E or T slot's plans table needs B2_1's θ");
        }
        namespace ao = analysis::outcomes;
        out["plans.tsv"] =
            only != nullptr
                ? plans_at(*only->plans, *only->lengths)
                : plans_table(rows, *b2_1, 4096, accuracy != nullptr && accuracy->no_choices);
        std::istringstream p(out["plans.tsv"]);
        const std::vector<ao::plan_row> plans = ao::parse_plans(p);
        for (const auto &[file, text] : out) {
            if (file.rfind("times", 0) == 0) {
                std::istringstream in(text);
                ao::dataset_of(plans, ao::parse_times(in));
            }
        }
    }
    return out;
}

} // namespace

std::map<std::string, std::string> tables_of(const std::array<attempt, 3> &a,
                                             const std::vector<list_row> &rows,
                                             const planner::model::theta *b2_1,
                                             const frozen_accuracy *accuracy)
{
    if (slot::is_null_control(rows)) {
        refuse("the plan list is the null control's, whose one session is no slot's: read it with "
               "--null-control");
    }
    return set_tables(a, rows, b2_1, accuracy);
}

std::set<std::uint64_t> completed(const attempt &a)
{
    std::set<std::uint64_t> n;
    for (const cell_row &c : a.cells) {
        n.insert(c.spec.n);
    }
    return n;
}

std::map<std::string, std::string> beside_tables(const attempt &a,
                                                 const std::array<const attempt *, 3> &sessions,
                                                 const std::vector<list_row> &rows,
                                                 const std::string &plans,
                                                 const frozen_accuracy &accuracy)
{
    const std::set<std::uint64_t> of = completed(a);
    if (of.empty()) {
        refuse(slot::name_of(a.slot) + "-" + std::to_string(a.number) + " completed no length");
    }
    std::array<attempt, 3> set;
    for (std::size_t k = 0; k < set.size(); ++k) {
        // slot_id has S1 to S3, E1 to E3 and T1 to T3 in this order, three each.
        const auto s = static_cast<slot::slot_id>(static_cast<std::size_t>(a.slot) / 3 * 3 + k);
        set[k] = s == a.slot || sessions[k] == nullptr ? a : *sessions[k];
        set[k].slot = s; // an attempt in a slot with no session too
        std::erase_if(set[k].cells, [&](const cell_row &c) { return of.count(c.spec.n) == 0; });
    }
    std::vector<list_row> rows_at;
    std::copy_if(rows.begin(), rows.end(), std::back_inserter(rows_at),
                 [&](const list_row &r) { return of.count(r.n) != 0; });
    frozen_accuracy at = accuracy;
    std::erase_if(at.lengths, [&](std::uint64_t n) { return of.count(n) == 0; });
    const beside only{&plans, &of};
    std::map<std::string, std::string> out = set_tables(set, rows_at, nullptr, &at, &only);
    out.erase("accuracy.tsv"); // the set's says it
    return out;
}

std::map<std::string, std::string> null_control_tables(const attempt &a,
                                                       const std::vector<list_row> &rows)
{
    if (!slot::is_null_control(rows)) {
        refuse("the plan list is not the null control's: it has no copy_1..3");
    }
    if (a.slot != slot::slot_id::s1) {
        refuse("the null control is a rehearsal of S1, not of " + slot::name_of(a.slot));
    }
    std::array<attempt, 3> thrice{a, a, a};
    thrice[1].slot = slot::slot_id::s2;
    thrice[2].slot = slot::slot_id::s3;
    return set_tables(thrice, rows, nullptr, nullptr);
}

// ---- E0's and T0's parts ------------------------------------------------------------------------

namespace {

constexpr const char *kPlanningHeader = "n\trole\tsha256\tmedian_ns\tns\tspins\twait_ms\tnote";
// Before entry 16: planning.tsv without waits, and the ledger without its four columns.
constexpr const char *kPlanningHeader15 = "n\trole\tsha256\tmedian_ns\tns\tspins\tnote";
constexpr const char *kLedgerHeader15 =
    "n\twhat\tpiece\tcontext\tmaps\thash\theader\tops\tzeros\trehearsed\tm\tprobe\tns\tps\ttries"
    "\tnone";
constexpr const char *kChecksHeader = "n\trole\trank\tsha256\tL\tbound\terror\tverdict";
constexpr const char *kPlansHeader = "n\trole\ttree\tsha256";

struct in_context_try {
    bool untimed = false, rerun = false;
    int batch = 0;
    unsigned flags = 0;
    double frequency_hz = 0;
};

// The tries column of the in-context timer's ledger: b<batch>.<attempt>:<ns>:<flags>:<GHz>, or
// b<batch>.0:untimed, ';'-separated; "-" for none.
std::vector<in_context_try> tries_in(const std::string &s)
{
    std::vector<in_context_try> out;
    if (s == "-") {
        return out;
    }
    for (const std::string &one : split(s, ';')) {
        const std::vector<std::string> f = split(one, ':');
        const std::size_t dot = f[0].find('.');
        if (f[0].empty() || f[0][0] != 'b' || dot == std::string::npos) {
            refuse("a batch try \"" + one + "\"");
        }
        in_context_try t;
        t.batch = small(f[0].substr(1, dot - 1), "a batch try's batch");
        t.rerun = small(f[0].substr(dot + 1), "a batch try's number") != 0;
        if (f.size() == 2 && f[1] == "untimed") {
            t.untimed = true;
        } else if (f.size() == 4) {
            t.flags = static_cast<unsigned>(small(f[2], "a batch try's flags"));
            t.frequency_hz = real(f[3], "a batch try's frequency") * 1e9;
        } else {
            refuse("a batch try \"" + one + "\"");
        }
        out.push_back(t);
    }
    return out;
}

// A piece's try carries flag 2 exactly when its part's rule gives it and its frequency is more than
// tol from the reference. The ledger rounds the frequency to 0.1 MHz, so a try within that of the
// edge is not judged.
void check_piece_flag2(const std::string &file, const in_context_try &t, double ref, double tol,
                       bool flag2)
{
    const bool f2 = (t.flags & kFlagFrequency) != 0;
    if (!flag2) {
        if (f2) {
            refuse(file + ": a piece's try with flag 2, which the part's pieces did not take");
        }
        return;
    }
    const double beyond = std::fabs(t.frequency_hz - ref) - tol * ref;
    if (std::fabs(beyond) > 1e5 && f2 != (beyond > 0)) {
        refuse(file + ": a piece's try at " + fixed(t.frequency_hz / 1e9, 4) + " GHz " +
               (f2 ? "with" : "without") + " flag 2");
    }
}

// Entry 16's values, from a part's start record.
struct load_rule {
    double h = 0, wait_max_s = 0, wait_window_s = 0;
    int quiet_windows = 0, timings = 0;
};

// One wait in the ledger's wait column: <end>:<ms>:<windows>.
struct ledger_wait {
    std::string end;
    std::int64_t ms = 0;
    int windows = 0;
};

ledger_wait wait_in(const std::string &file, const std::string &s)
{
    const std::vector<std::string> f = split(s, ':');
    if (f.size() != 3 || (f[0] != "quiet" && f[0] != "timeout")) {
        refuse(file + ": a wait \"" + s + "\"");
    }
    return {f[0], static_cast<std::int64_t>(whole(f[1], file + ": a wait's ms")),
            small(f[2], file + ": a wait's windows")};
}

// The plan a line timed, which its next timing, if any, must time again.
struct timed_plan {
    std::string what, piece, context, hash;
    int timing = 0;
};

// Checks a line in entry 16's columns against its rule and counts it; `open` is the plan whose next
// timing this line must be, if any, and becomes this line's plan when it is timed again.
void check_load_line(const std::string &file, const std::vector<std::string> &c, const load_rule &r,
                     std::optional<timed_plan> &open, load_count &count)
{
    const timed_plan here{c[1], c[2], c[3], c[5], small(c[16], file + ": timing")};
    const bool rehearsed = c[9] != "-";
    const bool has_plan = c[5] != kNA;
    const std::string &load = c[17];
    const bool counts = c[19] == "1";
    if (c[19] != "0" && c[19] != "1") {
        refuse(file + ": counts \"" + c[19] + "\"");
    }
    if (here.timing < 1 || here.timing > r.timings) {
        refuse(file + ": a timing " + c[16] + " of " + std::to_string(r.timings));
    }
    if (open) {
        if (here.what != open->what || here.piece != open->piece || here.context != open->context ||
            here.hash != open->hash || here.timing != open->timing + 1) {
            refuse(file + ": a plan timed again whose next timing does not follow it");
        }
    } else if (here.timing != 1) {
        refuse(file + ": a timing " + c[16] + " that follows no timing of its plan");
    }
    open.reset();
    if ((here.timing == 1) != (c[18] == "-")) {
        refuse(file + ": " +
               (here.timing == 1 ? "a first timing after a wait"
                                 : "a timing again with no wait before it"));
    }
    if (here.timing > 1) {
        const ledger_wait w = wait_in(file, c[18]);
        if (w.windows < 1 || (w.end == "quiet" && w.windows < r.quiet_windows) ||
            (w.end == "timeout" && w.ms < std::llround(r.wait_max_s * 1000.0))) {
            refuse(file + ": a wait \"" + c[18] + "\" that its rule does not end");
        }
        // Each window spins at least its length; the ms are rounded.
        if (static_cast<double>(w.ms) + 1 < w.windows * r.wait_window_s * 1000.0) {
            refuse(file + ": a wait \"" + c[18] + "\" shorter than its windows");
        }
        ++count.waits;
        count.timeouts += w.end == "timeout" ? 1 : 0;
        count.wait_ms += w.ms;
    }
    if (rehearsed || !has_plan) {
        if (load != "-" || !counts || here.timing != 1) {
            refuse(file + ": a line with no timing that has a host load, or is timed again");
        }
        return;
    }
    if (load == "-") {
        refuse(file + ": a timed line with no host load");
    }
    // What a timed plan lacks, as the timer writes it.
    const std::string none = c[12] != kNA   ? "-"
                             : c[10] == kNA ? "no m: the probe found none"
                                            : "no batch left";
    if (c[15] != none) {
        refuse(file + ": a timed line whose none is \"" + c[15] + "\", not \"" + none + "\"");
    }
    const bool flag4 = load == kNA || real(load, file + ": a host load") > r.h;
    const bool lost = c[10] != kNA && c[12] == kNA;
    const bool again = (flag4 || lost) && here.timing < r.timings;
    if (counts == again) {
        const std::string reason = flag4  ? "host load " + load
                                   : lost ? std::string("no batch")
                                          : "host load " + load + " and a batch";
        refuse(file + ": a timing with " + reason + (again ? " that is not" : " that is") +
               " timed again (timing " + c[16] + " of " + std::to_string(r.timings) + ")");
    }
    ++count.timings;
    count.flag4 += flag4 ? 1 : 0;
    if (again) {
        (flag4 ? count.again_load : count.again_no_batch) += 1;
        open = here;
    } else {
        count.counted_flag4 += flag4 ? 1 : 0;
    }
}

} // namespace

part read_part(const file_source &f, reading as)
{
    part p;
    slot::slot_id slot{};
    bool smoke = false;
    const aa::key_values start = start_of(f, as, slot, p.number, smoke);
    if (!slot::is_part(slot)) {
        refuse(slot::name_of(slot) + " has no parts: read it with --check or --tables");
    }
    p.n = whole(value(start, "n", "start.tsv"), "start.tsv: n");
    const std::string who = slot::name_of(slot) + "-" + std::to_string(p.number);
    const aa::key_values end = end_of(f);
    const launch::judged j = judged_of(f, slot, p.number, start, end);
    if (j.what != launch::outcome::valid) {
        refuse(who + " (n " + std::to_string(p.n) + ") has no session: " + launch::name_of(j.what) +
               (j.why.empty() ? "" : " (" + j.why + ")"));
    }
    p.left_out = std::to_string(p.n);
    for (const char *k :
         {"b3m_pieces", "b3m_no_time", "b4_timed_plans", "b4_no_time", "b4_no_plan"}) {
        p.left_out +=
            "\t" + std::to_string(whole(value(end, k, "end.tsv"), std::string("end.tsv: ") + k));
    }
    const double pause_ns =
        real(value(start, "batch_pause_s", "start.tsv"), "batch_pause_s", true) * 1e9;
    const double ref =
        real(value(start, "reference_frequency_hz", "start.tsv"), "reference_frequency_hz");
    // Entry 15: pieces take flag 2 from the start record that says so. A part without the key ran
    // before it, under entry 9's flags 1, 3 and 5.
    const auto flags_key = std::find_if(
        start.begin(), start.end(), [](const auto &kv) { return kv.first == "timer_piece_flags"; });
    p.piece_flags = flags_key == start.end() ? "1,3,5" : flags_key->second;
    if (p.piece_flags != "1,3,5" && p.piece_flags != "1,2,3,5") {
        refuse("start.tsv: timer_piece_flags " + p.piece_flags);
    }
    const bool flag2 = p.piece_flags == "1,2,3,5";
    const double tol =
        flag2 ? real(value(start, "frequency_tol", "start.tsv"), "frequency_tol") : 0.0;
    // Entry 16: its columns and waits from the start record that gives its values.
    const bool entry16 = !launch::value_of(start, "timer_timings").empty();
    p.load_rule = entry16 ? "entry 16" : "none";
    load_rule rule;
    if (entry16) {
        rule.h = real(value(start, "max_host_load", "start.tsv"), "max_host_load", true);
        rule.wait_max_s = real(value(start, "timer_wait_max_s", "start.tsv"), "timer_wait_max_s");
        rule.wait_window_s =
            real(value(start, "timer_wait_window_s", "start.tsv"), "timer_wait_window_s");
        rule.quiet_windows =
            small(value(start, "timer_quiet_windows", "start.tsv"), "timer_quiet_windows");
        rule.timings = small(value(start, "timer_timings", "start.tsv"), "timer_timings");
        if (rule.timings < 1 || rule.quiet_windows < 1 || !(rule.wait_window_s > 0)) {
            refuse("start.tsv: entry 16's values");
        }
    }
    const std::size_t columns = entry16 ? 20 : 16;
    std::optional<timed_plan> open; // a plan timed again, whose next timing comes next

    int spins = 0;
    for (int k = 1;; ++k) {
        const std::string file = slot::ledger_name(p.n, k);
        const std::optional<std::string> text = f(file);
        if (!text) {
            if (k == 1) {
                refuse("no " + file);
            }
            break;
        }
        for (const std::string &line :
             lines_of(file, *text, entry16 ? in_context::ledger_header() : kLedgerHeader15)) {
            const std::vector<std::string> c = split(line, '\t');
            if (c.size() != columns || whole(c[0], file + ": n") != p.n) {
                refuse(file + ": a line that is not the part's");
            }
            const std::string &what = c[1];
            if (what != "piece" && what != "root" && what != "whole") {
                refuse(file + ": a line of kind " + what);
            }
            const bool counted = !entry16 || c[19] == "1";
            if (entry16) {
                check_load_line(file, c, rule, open,
                                what == "piece"  ? p.piece_load
                                : what == "root" ? p.root_load
                                                 : p.whole_load);
            }
            const bool rehearsed = c[9] != "-";
            if (rehearsed && as == reading::eval) {
                refuse(file + ": a rehearsed line, and eval mode rehearses none");
            }
            const std::vector<in_context_try> tries = tries_in(c[14]);
            for (const in_context_try &t : tries) {
                if (t.untimed != rehearsed) {
                    refuse(file + ": a line both timed and rehearsed");
                }
            }
            if (what == "whole") {
                // Deviation 4: one spin in the plan's probe and one before each batch try.
                spins += rehearsed || c[11] == "0" ? 0 : 1 + static_cast<int>(tries.size());
                continue;
            }
            frequency_count &count = what == "piece" ? p.pieces : p.roots;
            std::map<int, unsigned> last; // each batch's last try's flags
            for (const in_context_try &t : tries) {
                if (t.untimed) {
                    continue;
                }
                const bool off = std::fabs(t.frequency_hz - ref) > kPieceFrequencyTol * ref;
                const bool f2 = (t.flags & kFlagFrequency) != 0;
                check_piece_flag2(file, t, ref, tol, flag2);
                (t.rerun ? count.rerun : count.first) += 1;
                (t.rerun ? count.rerun_off : count.first_off) += off ? 1 : 0;
                (t.rerun ? count.rerun_flag2 : count.first_flag2) += f2 ? 1 : 0;
                last[t.batch] = t.flags;
            }
            int stood = 0;
            for (const auto &[batch, flags] : last) {
                count.still_flag2 += (flags & kFlagFrequency) != 0 ? 1 : 0;
                stood += flags == 0 ? 1 : 0;
            }
            count.no_batch += counted && !last.empty() && stood == 0 ? 1 : 0;
        }
    }
    if (open) {
        refuse("the ledger ends before a plan timed again is timed: " + open->what + " " +
               open->piece);
    }

    std::map<std::string, int> spins_of_role;
    std::map<std::string, std::int64_t> waits_of_role;
    for (const std::string &line : lines_of("planning.tsv", need(f, "planning.tsv"),
                                            entry16 ? kPlanningHeader : kPlanningHeader15)) {
        const std::vector<std::string> c = split(line, '\t');
        if (c.size() != (entry16 ? 8U : 7U) || whole(c[0], "planning.tsv: n") != p.n) {
            refuse("planning.tsv: a line that is not the part's");
        }
        const int s = small(c[5], "planning.tsv: spins");
        spins_of_role[c[1]] = s;
        const std::int64_t w =
            entry16 ? static_cast<std::int64_t>(whole(c[6], "planning.tsv: wait_ms")) : 0;
        waits_of_role[c[1]] = w;
        const bool measured = c[3] != kNA;
        const double ns = measured ? real(c[3], "planning.tsv: median_ns") : 0;
        if (static_cast<double>(w) * 1e6 > ns + 0.5e6) { // each wait was rounded to ms
            refuse("planning.tsv: " + c[1] + "'s waits are longer than its time");
        }
        const std::string less = measured ? fixed(ns - s * pause_ns, 3) : kNA;
        const std::string less_waits = measured ? fixed(ns - static_cast<double>(w) * 1e6, 3) : kNA;
        p.planning.push_back(c[0] + "\t" + slot::class_of(p.n) + "\t" + c[1] + "\t" + c[2] + "\t" +
                             c[3] + "\t" + c[5] + "\t" + less + "\t" + std::to_string(w) + "\t" +
                             less_waits + "\t" + c.back());
    }
    if (spins_of_role.count("b4") == 0 || spins_of_role["b4"] != spins ||
        spins_of_role["b4_own"] != spins) {
        refuse("planning.tsv: B4's spins are not the ledger's " + std::to_string(spins));
    }
    // Entry 16: the waits fall in B3m's planning and in B4's own, and B4's as written is both.
    const std::int64_t ledger_waits =
        p.piece_load.wait_ms + p.root_load.wait_ms + p.whole_load.wait_ms;
    std::int64_t other_waits = 0;
    for (const auto &[role, w] : waits_of_role) {
        other_waits += role == "b3m" || role == "b4_own" || role == "b4" ? 0 : w;
    }
    if (other_waits != 0 || waits_of_role["b3m"] + waits_of_role["b4_own"] != ledger_waits ||
        waits_of_role["b4"] != ledger_waits) {
        refuse("planning.tsv: the waits are not the ledger's " + std::to_string(ledger_waits) +
               " ms");
    }

    // B3m's choice (rank 0) and B4's plans in time order up to the first that passes, and the two
    // choices that did.
    std::map<std::string, std::string> passed; // by role, the SHA-256
    for (const std::string &line : lines_of("checks.tsv", need(f, "checks.tsv"), kChecksHeader)) {
        const std::vector<std::string> c = split(line, '\t');
        if (c.size() != 8 || whole(c[0], "checks.tsv: n") != p.n ||
            (c[1] != "b3m" && c[1] != "b4") || passed.count(c[1]) != 0) {
            refuse("checks.tsv: a line that is not the part's");
        }
        if (c[7] == "pass") {
            passed[c[1]] = c[3];
        } else {
            p.failed.push_back(line);
        }
    }
    std::vector<std::string> plans = split(need(f, "plans.tsv"), '\n');
    std::erase_if(plans, [](const std::string &l) { return l.empty() || l[0] == '#'; });
    if (plans.empty() || plans.front() != kPlansHeader) {
        refuse("plans.tsv does not open with its header");
    }
    plans.erase(plans.begin());
    for (const std::string &line : plans) {
        const std::vector<std::string> c = split(line, '\t');
        const auto it = c.size() == 4 ? passed.find(c[1]) : passed.end();
        if (it == passed.end() || whole(c[0], "plans.tsv: n") != p.n || it->second != c[3]) {
            refuse("plans.tsv: a plan that checks.tsv does not pass");
        }
        passed.erase(it);
        p.choices.push_back(line);
    }
    if (!passed.empty()) {
        refuse("plans.tsv lacks " + passed.begin()->first +
               "'s choice, which passes in checks.tsv");
    }
    return p;
}

std::map<std::string, std::string> part_tables(std::vector<part> parts)
{
    std::sort(parts.begin(), parts.end(), [](const part &a, const part &b) { return a.n < b.n; });
    std::string planning = "n\tclass\trole\tsha256\tmeasured_ns\tspins\tless_spins_ns\twait_ms\t"
                           "less_waits_ns\tnote\n";
    std::string waits = "n\twhat\ttimings\tflag4\tagain_load\tagain_no_batch\twaits\twait_ms\t"
                        "timeouts\tcounted_flag4\tload_rule\n";
    const auto wait_line = [&](const std::string &n, const char *what, const load_count &c,
                               const std::string &rule) {
        waits += n + "\t" + what + "\t" + std::to_string(c.timings) + "\t" +
                 std::to_string(c.flag4) + "\t" + std::to_string(c.again_load) + "\t" +
                 std::to_string(c.again_no_batch) + "\t" + std::to_string(c.waits) + "\t" +
                 std::to_string(c.wait_ms) + "\t" + std::to_string(c.timeouts) + "\t" +
                 std::to_string(c.counted_flag4) + "\t" + rule + "\n";
    };
    const auto add_load = [](load_count &to, const load_count &c) {
        to.timings += c.timings;
        to.flag4 += c.flag4;
        to.again_load += c.again_load;
        to.again_no_batch += c.again_no_batch;
        to.waits += c.waits;
        to.timeouts += c.timeouts;
        to.counted_flag4 += c.counted_flag4;
        to.wait_ms += c.wait_ms;
    };
    load_count piece_load, root_load, whole_load;
    std::string all_rules; // the parts' one load rule, or mixed
    std::string freq = "n\twhat\tfirst_tries\tfirst_off\tfirst_share\treruns\treruns_off\t"
                       "reruns_share\tfirst_flag2\treruns_flag2\tstill_flag2\tno_batch\t"
                       "piece_flags\n";
    const auto share = [](int off, int of) {
        return of == 0 ? kNA : fixed(static_cast<double>(off) / of, 6);
    };
    const auto line = [&](const std::string &n, const char *what, const frequency_count &c,
                          const std::string &flags) {
        freq += n + "\t" + what + "\t" + std::to_string(c.first) + "\t" +
                std::to_string(c.first_off) + "\t" + share(c.first_off, c.first) + "\t" +
                std::to_string(c.rerun) + "\t" + std::to_string(c.rerun_off) + "\t" +
                share(c.rerun_off, c.rerun) + "\t" + std::to_string(c.first_flag2) + "\t" +
                std::to_string(c.rerun_flag2) + "\t" + std::to_string(c.still_flag2) + "\t" +
                std::to_string(c.no_batch) + "\t" + flags + "\n";
    };
    std::string choices = std::string(kPlansHeader) + "\n",
                failed = std::string(kChecksHeader) + "\n",
                left_out = "n\tb3m_pieces\tb3m_no_time\tb4_timed_plans\tb4_no_time\tb4_no_plan\n";
    frequency_count pieces, roots;
    const auto add = [](frequency_count &to, const frequency_count &c) {
        to.first += c.first;
        to.first_off += c.first_off;
        to.rerun += c.rerun;
        to.rerun_off += c.rerun_off;
        to.first_flag2 += c.first_flag2;
        to.rerun_flag2 += c.rerun_flag2;
        to.still_flag2 += c.still_flag2;
        to.no_batch += c.no_batch;
    };
    std::string all_flags; // the parts' one rule, or mixed
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const part &p = parts[i];
        if (i > 0 && parts[i - 1].n == p.n) {
            refuse("two parts of n " + std::to_string(p.n));
        }
        for (const std::string &l : p.planning) {
            planning += l + "\n";
        }
        left_out += p.left_out + "\n";
        for (const std::string &l : p.choices) {
            choices += l + "\n";
        }
        for (const std::string &l : p.failed) {
            failed += l + "\n";
        }
        line(std::to_string(p.n), "piece", p.pieces, p.piece_flags);
        line(std::to_string(p.n), "root", p.roots, p.piece_flags);
        add(pieces, p.pieces);
        add(roots, p.roots);
        all_flags = i == 0 || all_flags == p.piece_flags ? p.piece_flags : "mixed";
        wait_line(std::to_string(p.n), "piece", p.piece_load, p.load_rule);
        wait_line(std::to_string(p.n), "root", p.root_load, p.load_rule);
        wait_line(std::to_string(p.n), "whole", p.whole_load, p.load_rule);
        add_load(piece_load, p.piece_load);
        add_load(root_load, p.root_load);
        add_load(whole_load, p.whole_load);
        all_rules = i == 0 || all_rules == p.load_rule ? p.load_rule : "mixed";
    }
    line("all", "piece", pieces, all_flags.empty() ? kNA : all_flags);
    line("all", "root", roots, all_flags.empty() ? kNA : all_flags);
    const std::string rules = all_rules.empty() ? kNA : all_rules;
    wait_line("all", "piece", piece_load, rules);
    wait_line("all", "root", root_load, rules);
    wait_line("all", "whole", whole_load, rules);
    // Read back by fcp_outcomes's own parser, as tables_of does with its tables.
    std::istringstream back(planning);
    analysis::outcomes::parse_planning(back);
    return {{"planning.tsv", planning}, {"piece-frequency.tsv", freq}, {"plan-waits.tsv", waits},
            {"choices.tsv", choices},   {"failed-checks.tsv", failed}, {"left-out.tsv", left_out}};
}

} // namespace fcp::bench::reader
