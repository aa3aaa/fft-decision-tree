// fcp_read (bench/reader.hpp): an attempt worked out again from its ledger. The attempts are
// run_slot's own on the fake machine (tests/slot_fake.hpp), under deviations 12 and 13 and without
// either showing, so the reader's replay and run_length's must agree on them; then files changed by
// hand, which it must refuse. The tables go through the analysis that reads them. Nothing here
// times anything, and every length is a train length.
#include "reader.hpp"

#include "digest.hpp"
#include "eval_read.hpp"
#include "eval_stand_in.hpp"
#include "gate.hpp"
#include "in_context.hpp"
#include "launch.hpp"
#include "outcomes.hpp"
#include "slot_fake.hpp"

#include "b2.hpp"
#include "explain.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::bench;
using namespace fcp::bench::slot;
using namespace fcp::test::slot_fake;
using reader::attempt;

using file_map = std::map<std::string, std::string>;

const std::string kListSha(64, 'c'); // what the fake machine's list hashes to

std::string kv_text(const aa::key_values &kv)
{
    std::string s = "key\tvalue\n";
    for (const auto &[k, v] : kv) {
        s += k + "\t" + v + "\n";
    }
    return s;
}

template <class Row> std::string rows_text(const std::vector<Row> &rows)
{
    std::string s = Row::header() + "\n";
    for (const Row &r : rows) {
        s += r.format() + "\n";
    }
    return s;
}

std::string lines_text(const std::string &header, const std::vector<micro::text_row> &rows)
{
    std::string s = header + "\n";
    for (const micro::text_row &r : rows) {
        s += r.format() + "\n";
    }
    return s;
}

// An attempt's files as fcp_slot writes them, each length's ledger in two parts.
file_map files_of(const machine &m, const run_data &d, int exit)
{
    file_map f;
    f["start.tsv"] = kv_text(m.start);
    f["end.tsv"] = kv_text(end_record(d, "2026-12-18T10:00:00Z", 1.0, exit));
    f["cells.tsv"] = rows_text(d.cells);
    f["times.tsv"] = lines_text(times_header(), d.times);
    f["gate-times.tsv"] = lines_text(gate_times_header(), d.gate_times);
    f["void.tsv"] = kv_text(void_lines(d.verdict));
    f["tries.tsv"] = rows_text(d.tries);
    f["waits.tsv"] = rows_text(d.waits);
    std::map<int, std::vector<micro::ledger_rec>> by_group;
    for (const micro::ledger_rec &r : m.ledger) {
        by_group[r.group].push_back(r);
    }
    std::vector<std::uint64_t> ns(d.order);
    std::sort(ns.begin(), ns.end());
    for (const try_row &t : d.tries) {
        const std::vector<micro::ledger_rec> &v = by_group[t.group];
        const auto half = v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2);
        f[ledger_name(t.n, 1)] = rows_text(std::vector<micro::ledger_rec>(v.begin(), half));
        f[ledger_name(t.n, 2)] = rows_text(std::vector<micro::ledger_rec>(half, v.end()));
    }
    return f;
}

attempt read(const file_map &f, const std::vector<list_row> &rows,
             const std::string &sha = kListSha)
{
    return reader::read_attempt(
        [&f](const std::string &name) -> std::optional<std::string> {
            const auto it = f.find(name);
            return it == f.end() ? std::nullopt : std::optional<std::string>(it->second);
        },
        rows, sha);
}

// The reader's message for files it refuses; "" when it takes them.
std::string refusal(const file_map &f, const std::vector<list_row> &rows,
                    const std::string &sha = kListSha)
{
    try {
        read(f, rows, sha);
    } catch (const std::invalid_argument &e) {
        return e.what();
    }
    return "";
}

// Runs an attempt on m, reads its files back, and holds the reader's result to run_slot's.
attempt round_trip(machine &m, const options &o, run_data &d, const std::vector<list_row> &rows,
                   int exit = 0)
{
    EXPECT_EQ(drive(m, o, d, rows), exit);
    const file_map f = files_of(m, d, exit);
    const attempt a = read(f, rows);
    EXPECT_EQ(a.slot, o.slot);
    EXPECT_EQ(a.number, o.attempt);
    EXPECT_EQ(a.smoke, o.smoke);
    EXPECT_EQ(a.complete, exit == 0);
    EXPECT_EQ(a.ledger_lines, m.ledger.size());
    EXPECT_EQ(rows_text(a.cells), rows_text(d.cells));
    EXPECT_EQ(void_lines(a.verdict), void_lines(d.verdict));
    return a;
}

// Replaces the one `from` in f[name] by `to`.
void change(file_map &f, const std::string &name, const std::string &from, const std::string &to)
{
    const std::size_t at = f.at(name).find(from);
    ASSERT_NE(at, std::string::npos) << name << ": " << from;
    f[name].replace(at, from.size(), to);
}

// The ledger's lines of n's first part, the header first, and back.
std::vector<std::string> lines_in(const std::string &text)
{
    std::vector<std::string> v;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        v.push_back(line);
    }
    return v;
}
std::string joined(const std::vector<std::string> &v)
{
    std::string s;
    for (const std::string &l : v) {
        s += l + "\n";
    }
    return s;
}

// ---- Attempts as run_slot writes them -----------------------------------------------------------

TEST(Reader, AQuietAttemptReadsBack)
{
    const std::vector<list_row> rows = two_lengths(false);
    machine m;
    run_data d;
    const attempt a = round_trip(m, rehearsal(slot_id::e1), d, rows);
    EXPECT_EQ(a.outcome, launch::name_of(launch::outcome::valid));
    EXPECT_EQ(reader::written_refusal(a), "");
    EXPECT_EQ(a.tries.size(), 2u);

    machine g;
    run_data dg;
    round_trip(g, rehearsal(slot_id::s1), dg, two_lengths(true));

    machine s;
    run_data ds;
    options smoke = rehearsal(slot_id::e1);
    smoke.smoke = true;
    smoke.out = "somewhere";
    const attempt as = round_trip(s, smoke, ds, rows);
    EXPECT_FALSE(as.verdict.judged);
    EXPECT_EQ(reader::written_refusal(as), "(b) and (c) were not judged");
}

TEST(Reader, AStoppedCandidateALostLengthAndItsRetryReadBack)
{
    // As SlotDeviations.ARetryGivesAStoppedCandidateAFreshStart: a candidate stops in round 0, the
    // length is lost whole, and its second try times everything again.
    const std::vector<list_row> rows = two_lengths(false);
    machine probe;
    run_data plain;
    ASSERT_EQ(drive(probe, rehearsal(slot_id::e1), plain, rows), 0);
    std::string key;
    for (const cell_row &c : plain.cells) {
        if (c.spec.n == plain.order[0] && c.spec.key != kTwinKey) {
            key = c.spec.key;
        }
    }
    double round5_us = 0;
    for (const micro::ledger_rec &r : probe.ledger) {
        if (r.r.round == 5 && round5_us == 0) {
            round5_us = r.t_us;
        }
    }
    machine m;
    m.busy = {{m.t0 + ticks_for(round5_us / 1e6), m.t0 + ticks_for(600.0)}};
    m.csw_for = key;
    m.csw_until = m.t0 + ticks_for(600.0);
    run_data d;
    const attempt a = round_trip(m, rehearsal(slot_id::e1), d, rows);
    EXPECT_EQ(a.tries.size(), 3u);
    EXPECT_GT(a.verdict.not_run, 0);
    EXPECT_EQ(a.verdict.written.missing, 1);
    EXPECT_NE(reader::written_refusal(a).find("(c) as written"), std::string::npos);

    // Every candidate stopped: the length ends early, and its rounds left count as not run.
    machine all;
    all.f_plans = 3.0e9;
    run_data dall;
    const attempt b = round_trip(all, rehearsal(slot_id::e1), dall, rows);
    EXPECT_TRUE(b.verdict.b && b.verdict.c);
    EXPECT_EQ(b.outcome, launch::name_of(launch::outcome::void_bc));
    EXPECT_GT(b.verdict.not_run, 0);

    // A sentinel with no clean time, and a Mac that is never quiet.
    machine csw;
    csw.sentinel_csw = true;
    run_data dcsw;
    EXPECT_EQ(drive(csw, rehearsal(slot_id::e1), dcsw, rows), 1); // the preflight stops it
    machine never;
    never.busy = {{never.t0, never.t0 + ticks_for(1e6)}};
    run_data dn;
    const attempt c = round_trip(never, rehearsal(slot_id::e1), dn, rows);
    EXPECT_EQ(c.verdict.missing, 2);
}

TEST(Reader, AnAttemptThatStoppedOnItsOwnErrorReadsBackUpToTheStop)
{
    // The first length is lost, and a blob cannot be read on its second try.
    machine m;
    m.busy = {{m.t0, m.t0 + ticks_for(600.0)}};
    m.make_throws = m.t0 + ticks_for(600.0);
    run_data d;
    const std::vector<list_row> rows = two_lengths(true);
    const attempt a = round_trip(m, rehearsal(slot_id::s1), d, rows, 3);
    EXPECT_TRUE(a.cells.empty());
    EXPECT_EQ(a.outcome, launch::name_of(launch::outcome::void_d));
}

// ---- Files it refuses ---------------------------------------------------------------------------

// The files as they are when the attempt is cut off inside its second length: no end record, an
// empty void.tsv, the second length's ledger begun, and half a line where a write was under way.
file_map cut_off(file_map f, const run_data &d, const std::string &launch_tsv)
{
    f.erase("end.tsv");
    f["void.tsv"] = "key\tvalue\n";
    const std::string second = std::to_string(d.order.at(1));
    for (const char *name : {"cells.tsv", "times.tsv", "gate-times.tsv", "tries.tsv"}) {
        std::vector<std::string> kept;
        for (const std::string &l : lines_in(f.at(name))) {
            std::istringstream fields(l);
            std::string n;
            for (int k = std::string(name) == "tries.tsv" ? 2 : 0; k >= 0; --k) {
                std::getline(fields, n, '\t');
            }
            if (n != second) {
                kept.push_back(l);
            }
        }
        f[name] = joined(kept);
    }
    f["cells.tsv"] += second + "\tb0";
    f.erase(ledger_name(d.order[1], 2));
    if (!launch_tsv.empty()) {
        f["launch.tsv"] = "key\tvalue\n" + launch_tsv;
    }
    return f;
}

TEST(Reader, AnAttemptThatWasCutOffReadsBackUpToTheLengthItWasIn)
{
    for (const bool gate : {false, true}) {
        const std::vector<list_row> rows = two_lengths(gate);
        machine m;
        run_data d;
        ASSERT_EQ(drive(m, rehearsal(gate ? slot_id::s1 : slot_id::e1), d, rows), 0);
        const file_map whole = files_of(m, d, 0);
        const std::string ctrl_c = "fcp_slot_exit\tsignal 2\n";
        const file_map f = cut_off(whole, d, ctrl_c);
        const attempt a = read(f, rows);
        EXPECT_FALSE(a.complete);
        EXPECT_FALSE(a.verdict.judged);
        EXPECT_EQ(a.outcome, launch::name_of(launch::outcome::stopped));
        EXPECT_EQ(reader::completed(a), std::set<std::uint64_t>{d.order[0]});
        std::vector<cell_row> first;
        std::copy_if(d.cells.begin(), d.cells.end(), std::back_inserter(first),
                     [&](const cell_row &c) { return c.spec.n == d.order[0]; });
        EXPECT_EQ(rows_text(a.cells), rows_text(first));

        const auto refused = [&](const file_map &g, const std::string &why) {
            try {
                read(g, rows);
                ADD_FAILURE() << "read: " << why;
            } catch (const std::invalid_argument &e) {
                EXPECT_NE(std::string(e.what()).find(why), std::string::npos) << e.what();
            }
        };
        refused(cut_off(whole, d, ""), "no end record"); // nobody has settled it
        // Rule (d)'s check could not say, until the author did.
        const std::string lost = "rule_d\tunresolved\nrule_d_why\tthe Mac stopped\n";
        refused(cut_off(whole, d, lost), "the attempt is not settled");
        file_map told = cut_off(whole, d, lost);
        told["settled.tsv"] = std::string("key\tvalue\nslot\t") + (gate ? "S1" : "E1") +
                              "\nattempt\t3\ncause\tbattery\noutcome\tvoid under (d)\n"
                              "evidence\tpmset's log\n";
        const attempt s = read(told, rows);
        EXPECT_EQ(s.outcome, launch::name_of(launch::outcome::void_d));
        EXPECT_EQ(s.why, "settled by the author: a battery shutdown (pmset's log)");
        EXPECT_EQ(rows_text(s.cells), rows_text(first));
        file_map g = f;
        change(g, "cells.tsv", "\ttwin\t", "\ttwix\t");
        refused(g, "cells.tsv is not what the ledger gives, from line ");
        // The second length's line of tries.tsv went to disk with one only of its cells.
        g = f;
        g["tries.tsv"] = whole.at("tries.tsv");
        const std::string &cells = whole.at("cells.tsv");
        const std::size_t at = cells.find("\n" + std::to_string(d.order[1]) + "\t") + 1;
        g["cells.tsv"] = cells.substr(0, cells.find('\n', at) + 1);
        EXPECT_EQ(reader::completed(read(g, rows)), std::set<std::uint64_t>{d.order[0]});
        // Its cells went to disk and its line of tries.tsv did not: the length does not count.
        g = f;
        g["tries.tsv"] = try_row::header() + "\n";
        EXPECT_TRUE(reader::completed(read(g, rows)).empty());
    }
}

TEST(Reader, AnAttemptThatWasCutOffInAWaitHasNotCompletedThatLength)
{
    // The first length is lost whole, and the attempt ends in the wait before its second try.
    const std::vector<list_row> rows = two_lengths(false);
    machine m;
    m.busy = {{m.t0, m.t0 + ticks_for(600.0)}};
    run_data d;
    ASSERT_EQ(drive(m, rehearsal(slot_id::e1), d, rows), 0);
    ASSERT_TRUE(d.tries.at(0).lost);
    ASSERT_FALSE(d.waits.empty());
    file_map f = files_of(m, d, 0);
    f.erase("end.tsv");
    f["void.tsv"] = "key\tvalue\n";
    f["launch.tsv"] = "key\tvalue\nfcp_slot_exit\tsignal 2\n";
    for (const char *name : {"cells.tsv", "times.tsv", "gate-times.tsv"}) {
        f[name] = lines_in(f.at(name)).front() + "\n";
    }
    const std::vector<std::string> tries = lines_in(f.at("tries.tsv"));
    f["tries.tsv"] = joined({tries[0], tries[1]});
    const attempt a = read(f, rows);
    EXPECT_TRUE(a.tries.empty());
    EXPECT_TRUE(reader::completed(a).empty());
}

TEST(Reader, RefusesFilesThatAreNotTheLedgers)
{
    const std::vector<list_row> rows = two_lengths(false);
    machine m;
    run_data d;
    ASSERT_EQ(drive(m, rehearsal(slot_id::e1), d, rows), 0);
    const file_map good = files_of(m, d, 0);
    ASSERT_EQ(refusal(good, rows), "");
    const std::string ledger = ledger_name(d.order[0], 1);

    auto refused = [&](const file_map &f, const std::string &why) {
        const std::string got = refusal(f, rows);
        EXPECT_NE(got.find(why), std::string::npos) << "wanted: " << why << "\ngot: " << got;
        // A message may be shown while times are blind: it holds no time of the attempt.
        EXPECT_EQ(got.find("\t"), std::string::npos) << got;
    };
    EXPECT_NE(refusal(good, rows, std::string(64, 'd')).find("another plan list"),
              std::string::npos);

    file_map f = good;
    change(f, "start.tsv", "mode\trehearsal", "mode\teval");
    refused(f, "not a rehearsal's");
    f = good;
    f.erase("end.tsv");
    refused(f, "no end record");
    f = good;
    change(f, "end.tsv", "exit\t0", "exit\t3");
    refused(f, "exit 3 with 2 of 2 lengths");
    f = good;
    f.erase(ledger);
    f.erase(ledger_name(d.order[0], 2));
    refused(f, "the probe of");
    f = good;
    f[ledger].pop_back();
    refused(f, "cut off inside a line");
    for (const char *name : {"cells.tsv", "times.tsv"}) {
        f = good;
        std::vector<std::string> v = lines_in(f[name]);
        std::swap(v[2], v[3]);
        f[name] = joined(v);
        refused(f, std::string(name) + " is not what the ledger gives, from line 3");
    }
    f = good;
    change(f, "void.tsv", "still_flagged\t0", "still_flagged\t1");
    refused(f, "void.tsv is not what the ledger gives");
    f = good;
    change(f, "tries.tsv", "\ttimed", "\tlost");
    refused(f, "is not what the ledger gives");
    f = good;
    f["waits.tsv"] += "1\t" + std::to_string(d.order[0]) + "\t1\t1\t1.000\t0.100\t1\n";
    refused(f, "waits.tsv");
}

// One change of a ledger line at a time, each a ledger that run_length could not have written.
TEST(Reader, RefusesALedgerThatCannotBeReplayed)
{
    const std::vector<list_row> rows = two_lengths(false);
    machine m;
    run_data d;
    ASSERT_EQ(drive(m, rehearsal(slot_id::e1), d, rows), 0);
    const std::uint64_t n = d.order[0];
    const std::vector<candidate_spec> specs = candidates_of(by_length(rows).at(n));
    reader::rules r;
    r.rounds = kRounds;
    r.max_reruns = 3;
    r.stop_missing = true;
    r.probe_min_ns = session_config{}.probe_min_ns;
    r.th = session_config{}.th;
    r.ref = d.sp.ref;
    std::vector<micro::ledger_rec> good;
    for (const micro::ledger_rec &x : m.ledger) {
        if (x.group == m.ledger.front().group) {
            good.push_back(x);
        }
    }
    const reader::replayed ok = reader::replay(good, specs, r);
    EXPECT_FALSE(ok.all_missing);
    EXPECT_EQ(ok.logical_batches, kRounds * static_cast<int>(specs.size() + 1));

    // The first lines of a round's sentinel and of its first two candidates.
    std::size_t s = 0;
    while (good[s].r.round != 4) {
        ++s;
    }
    ASSERT_EQ(good[s].r.id, "sentinel");
    const std::size_t a = s + 1, b = s + 2;
    using lines = std::vector<micro::ledger_rec>;
    auto refused = [&](const std::string &why, const std::function<void(lines &)> &edit) {
        lines v = good;
        edit(v);
        try {
            reader::replay(v, specs, r);
            ADD_FAILURE() << "replayed, wanted: " << why;
        } catch (const std::invalid_argument &e) {
            EXPECT_NE(std::string(e.what()).find(why), std::string::npos)
                << "wanted: " << why << "\ngot: " << e.what();
        }
    };
    const auto at = [](lines &v, std::size_t i) {
        return v.begin() + static_cast<std::ptrdiff_t>(i);
    };
    refused("its counters give 4", [&](lines &v) { v[a].r.b.csw = 1; });
    refused("its counters give 0", [&](lines &v) { v[a].r.b.flags = kFlagContext; });
    refused("its counters give 1", [&](lines &v) { v[a].r.b.pcycles -= 1; });
    refused("its counters give 2", [&](lines &v) { v[a].r.b.frequency_hz *= 0.8; });
    refused("accepted against its flags", [&](lines &v) { v[a].r.accepted = false; });
    refused("flag 6 is not what its time gives", [&](lines &v) { v[s].r.b.ticks *= 2; });
    refused("not the preflight's sentinel", [&](lines &v) { v[s].r.b.m *= 2; });
    refused("not its probe's m", [&](lines &v) { v[a].r.b.m *= 2; });
    refused("timed twice in the round", [&](lines &v) { v[b].r.id = v[a].r.id; });
    refused("not a candidate", [&](lines &v) { v[a].r.id = std::string(64, '0'); });
    refused("not a candidate", [&](lines &v) { v[a].r.n += 1; });
    refused("is not there", [&](lines &v) { v.erase(at(v, s)); });
    refused("not a candidate", [&](lines &v) { v.erase(at(v, a)); });
    refused("batch try 0 is not there", [&](lines &v) { v[a].r.batch_try = 1; });
    refused("a line after the try's end", [&](lines &v) { v.push_back(v.back()); });
    refused("breaks off", [&](lines &v) { v.pop_back(); });
    refused("the probe of", [&](lines &v) { v.erase(v.begin()); });
    refused("the probe of", [&](lines &v) { v[0].r.b.m = 2; });
    // A marked round must be run again, and a marker's flags must be the round's.
    refused("is not there", [&](lines &v) {
        micro::ledger_rec mark = v[s];
        mark.r.id = micro::kRoundId;
        mark.r.b = batch{};
        mark.r.b.flags = kFlagHostLoad;
        v.insert(at(v, s + specs.size() + 1), mark);
    });
    refused("are not the round's", [&](lines &v) {
        micro::ledger_rec mark = v[s];
        mark.r.id = micro::kRoundId;
        mark.r.b = batch{};
        mark.r.b.flags = kFlagSentinel;
        v.insert(at(v, s + specs.size() + 1), mark);
    });
    refused("on a batch", [&](lines &v) { v[a].r.b.flags = kFlagSentinel; });
    refused("on a batch", [&](lines &v) { v[s].r.b.flags = kFlagHostLoad; });
    // Flag 1 with no cause shown is a batch whose counters could not be read: re-run, not refused
    // as a flag. Here it has no re-run.
    refused("batch try 1 is not there", [&](lines &v) {
        v[a].r.b.flags = kFlagOffPCore;
        v[a].r.accepted = false;
    });

    // A round whose sentinel has no clean try has flag 6, and is run again (deviation 4).
    lines v(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(s));
    const lines round(good.begin() + static_cast<std::ptrdiff_t>(s),
                      good.begin() + static_cast<std::ptrdiff_t>(s + 1 + specs.size()));
    for (int t = 0; t <= r.max_reruns; ++t) {
        micro::ledger_rec x = round[0];
        x.r.batch_try = t;
        x.r.b.csw = 1;
        x.r.b.flags = kFlagContext;
        x.r.accepted = false;
        v.push_back(x);
    }
    v.insert(v.end(), round.begin() + 1, round.end());
    lines unmarked = v;
    micro::ledger_rec mark = round[0];
    mark.r.id = micro::kRoundId;
    mark.r.b = batch{};
    mark.r.b.flags = kFlagSentinel;
    mark.r.accepted = false;
    v.push_back(mark);
    for (micro::ledger_rec x : round) {
        x.r.round_try = 1;
        v.push_back(x);
    }
    v.insert(v.end(), at(good, s + 1 + specs.size()), good.end());
    const reader::replayed again = reader::replay(v, specs, r);
    EXPECT_EQ(again.logical_batches, (kRounds + 1) * static_cast<int>(specs.size() + 1));
    EXPECT_EQ(again.still_flagged, 1);
    EXPECT_FALSE(again.all_missing);
    unmarked.insert(unmarked.end(), at(good, s + 1 + specs.size()), good.end());
    EXPECT_THROW(reader::replay(unmarked, specs, r), std::invalid_argument);

    // A line that does not read back to itself.
    EXPECT_NO_THROW(reader::parse_ledger_line(good[a].format()));
    std::string line = good[a].format();
    line.replace(line.find("\t0\t1\t"), 5, "\t0\t2\t"); // accepted is 0 or 1
    EXPECT_THROW(reader::parse_ledger_line(line), std::invalid_argument);
    EXPECT_THROW(reader::parse_ledger_line(good[a].format() + "\tx"), std::invalid_argument);
    micro::ledger_rec slow = good[a];
    slow.r.b.ticks *= 2; // ns_per_call no longer m's and ticks'
    std::string mixed = good[a].format();
    const std::string was = std::to_string(good[a].r.b.ticks);
    mixed.replace(mixed.find("\t" + was + "\t") + 1, was.size(), std::to_string(slow.r.b.ticks));
    EXPECT_THROW(reader::parse_ledger_line(mixed), std::invalid_argument);
}

// ---- The tables ---------------------------------------------------------------------------------

planner::model::theta some_theta()
{
    planner::model::theta t{};
    for (std::size_t i = 0; i < t.size(); ++i) {
        t[i] = 1.0 + 0.1 * static_cast<double>(i % 7);
    }
    return t;
}

TEST(ReaderTables, PlansInTheOrderOfTheirBytesWithB2sPredictions)
{
    namespace pm = planner::model;
    std::vector<list_row> rows;
    const std::uint64_t n = train_from(10, 1)[0];
    for (std::size_t k = 0; k < 8; ++k) {
        const std::string role = "audit_0" + std::to_string(k);
        rows.push_back(row_of(role, plan_k(n, k)));
    }
    rows.push_back(row_of("b2_1", plan_k(n, 5)));
    rows.push_back(row_of("b0", plan_k(n, 2)));
    rows.push_back({n, "vdsp", "vdsp:dft", "-"});
    const std::string table = reader::plans_table(rows, some_theta());
    // However little of each plan it keeps, the order is that of the whole bytes.
    for (const std::size_t head : {std::size_t{0}, std::size_t{1}, std::size_t{64}}) {
        EXPECT_EQ(reader::plans_table(rows, some_theta(), head), table) << head;
    }
    std::istringstream in(table);
    const std::vector<analysis::outcomes::plan_row> back = analysis::outcomes::parse_plans(in);
    ASSERT_EQ(back.size(), 12u + 8u);
    std::vector<std::pair<std::vector<std::uint8_t>, std::string>> by_bytes;
    for (std::size_t k = 0; k < 8; ++k) {
        by_bytes.emplace_back(blob_of(rows[k]), rows[k].sha256);
    }
    std::sort(by_bytes.begin(), by_bytes.end());
    const pm::fixed_theta theta = pm::to_fixed(some_theta());
    int with_prediction = 0;
    for (const analysis::outcomes::plan_row &p : back) {
        EXPECT_EQ(p.n, n);
        EXPECT_EQ(p.cls, class_of(n));
        const bool planned = p.role == "b2_1" || p.role == "b0" || p.role.rfind("audit_", 0) == 0;
        ASSERT_EQ(p.key != "-", planned) << p.role;
        if (!planned) {
            continue;
        }
        EXPECT_EQ(by_bytes.at(static_cast<std::size_t>(p.order)).second, p.key) << p.role;
        ASSERT_EQ(std::isnan(p.predicted), p.role == "b0") << p.role;
        if (p.role != "b0") {
            ++with_prediction;
            const auto it = std::find_if(rows.begin(), rows.end(),
                                         [&](const list_row &r) { return r.role == p.role; });
            const format::plan plan = planner::lower(planner::from_text(it->tree), false, false);
            EXPECT_EQ(
                p.predicted,
                pm::predicted(theta, pm::cost(theta, pm::features_of(pm::shapes_of(plan), {}))));
        }
    }
    EXPECT_EQ(with_prediction, 9);

    rows[0].sha256 = std::string(64, '0');
    EXPECT_THROW(reader::plans_table(rows, some_theta()), std::invalid_argument);
    EXPECT_EQ(reader::theta_sha_in("# x\n# b2_1 theta a b/c sha256 12ab\nn\trole\n"), "12ab");
    EXPECT_EQ(reader::theta_sha_in("n\trole\n"), "");
}

// Ten lengths of one band, so that one lost length is 10% of them and voids nothing.
std::vector<list_row> ten_lengths(bool gate)
{
    std::vector<list_row> v;
    for (const std::uint64_t n : train_from(10, 10)) {
        for (const list_row &r : gate ? gate_rows(n) : eval_rows(n)) {
            v.push_back(r);
        }
    }
    return v;
}

// The three sessions of a slot's set; the second loses its first length once when `lost`.
std::array<attempt, 3> sessions(const std::array<slot_id, 3> &slots,
                                const std::vector<list_row> &rows, bool lost, std::uint64_t *lost_n)
{
    std::array<attempt, 3> out;
    for (std::size_t s = 0; s < 3; ++s) {
        machine m;
        if (lost && s == 1) {
            m.busy = {{m.t0, m.t0 + ticks_for(60.0)}};
        }
        options o = rehearsal(slots[s]);
        o.attempt = static_cast<int>(s) + 4;
        run_data d;
        out[s] = round_trip(m, o, d, rows);
        if (lost && s == 1) {
            EXPECT_EQ(d.retried, 1);
            *lost_n = d.order[0];
        }
    }
    return out;
}

TEST(ReaderTables, EvalTablesInForceAndAsWritten)
{
    // Slot E2 needs build 2, which the fake rehearsal claims to be.
    const std::vector<list_row> rows = ten_lengths(false);
    std::uint64_t lost = 0;
    const std::array<attempt, 3> a =
        sessions({slot_id::e1, slot_id::e2, slot_id::e3}, rows, true, &lost);
    const planner::model::theta theta = some_theta();
    const file_map t = reader::tables_of(a, rows, &theta);
    ASSERT_EQ(t.size(), 4u);
    std::istringstream in(t.at("times.tsv")), in_w(t.at("times-written.tsv")),
        in_p(t.at("plans.tsv"));
    const auto plans = analysis::outcomes::parse_plans(in_p);
    const auto d = analysis::outcomes::dataset_of(plans, analysis::outcomes::parse_times(in));
    const auto w = analysis::outcomes::dataset_of(plans, analysis::outcomes::parse_times(in_w));
    ASSERT_EQ(d.lengths.size(), 10u);
    ASSERT_EQ(w.lengths.size(), 10u);
    for (std::size_t i = 0; i < 10; ++i) {
        for (std::size_t s = 0; s < 3; ++s) {
            for (const cell_row &c : a[s].cells) {
                if (c.spec.n != d.lengths[i].n) {
                    continue;
                }
                ASSERT_TRUE(d.lengths[i].present(s, c.spec.key));
                EXPECT_EQ(d.lengths[i].ln_T(s, c.spec.key), std::log(c.T));
                EXPECT_EQ(w.lengths[i].present(s, c.spec.key), !(s == 1 && c.spec.n == lost))
                    << c.spec.n << " session " << s;
            }
        }
    }
    const std::vector<std::string> lines = lines_in(t.at("sessions.tsv"));
    ASSERT_EQ(lines.size(), 4u);
    const std::string e2 = "E2\t5\t10\t0\t" + std::to_string(a[1].verdict.logical_batches) + "\t";
    EXPECT_EQ(lines[2].substr(0, e2.size()), e2);
    for (std::size_t i = 1; i < 4; ++i) {
        EXPECT_EQ(lines[i].substr(lines[i].rfind('\t') + 1), "computed");
    }

    // Two lengths only: one lost is half of them, so (c) as written would have voided E2.
    const std::vector<list_row> two = two_lengths(false);
    const file_map u = reader::tables_of(
        sessions({slot_id::e1, slot_id::e2, slot_id::e3}, two, true, &lost), two, &theta);
    // T1 to T3 have the gate's tables as well, for test-B's gate (§6), with the same times.
    const std::array<attempt, 3> b =
        sessions({slot_id::t1, slot_id::t2, slot_id::t3}, rows, true, &lost);
    const file_map on_t = reader::tables_of(b, rows, &theta);
    EXPECT_EQ(on_t.size(), 7u);
    EXPECT_EQ(on_t.at("excluded.tsv"), "n\treason\n");
    std::istringstream in_t(on_t.at("gate-times.tsv")), in_tw(on_t.at("gate-times-written.tsv"));
    const analysis::gate_set set = analysis::gate_set_of(analysis::parse_times(in_t));
    EXPECT_EQ(set.set, 'T');
    ASSERT_EQ(set.rows.size(), 10u);
    EXPECT_EQ(analysis::gate_set_of(analysis::parse_times(in_tw)).rows.size(), 9u);
    std::istringstream in_tt(on_t.at("times.tsv")), in_tp(on_t.at("plans.tsv"));
    const auto dt = analysis::outcomes::dataset_of(analysis::outcomes::parse_plans(in_tp),
                                                   analysis::outcomes::parse_times(in_tt));
    for (std::size_t i = 0; i < 10; ++i) {
        const auto &l = dt.lengths[i];
        EXPECT_NEAR(set.rows[i].r[0][0],
                    l.ln_T(0, l.key[analysis::outcomes::b1fit_1]) -
                        l.ln_T(0, l.key[analysis::outcomes::b2_1]),
                    1e-12);
    }

    EXPECT_EQ(u.count("times-written.tsv"), 0u);
    EXPECT_EQ(u.count("times.tsv"), 1u);
    EXPECT_NE(lines_in(u.at("sessions.tsv"))[2].find("not computed: (c) as written"),
              std::string::npos);

    EXPECT_THROW(reader::tables_of(a, rows, nullptr), std::invalid_argument);
    EXPECT_THROW(reader::tables_of({a[1], a[0], a[2]}, rows, &theta), std::invalid_argument);
    EXPECT_THROW(reader::tables_of({a[0], a[0], a[2]}, rows, &theta), std::invalid_argument);
}

TEST(ReaderTables, GateTablesWithTheLengthsThatHaveNoPlan)
{
    // b1fit_3 has no plan at the first length.
    std::vector<list_row> rows = ten_lengths(true);
    const std::uint64_t n = rows[0].n;
    ASSERT_EQ(rows[2].role, "b1fit_3");
    rows.erase(rows.begin() + 2);
    std::uint64_t lost = 0;
    const std::array<attempt, 3> a =
        sessions({slot_id::s1, slot_id::s2, slot_id::s3}, rows, true, &lost);
    const file_map t = reader::tables_of(a, rows, nullptr);
    ASSERT_EQ(t.size(), 4u);
    EXPECT_EQ(t.at("excluded.tsv"), "n\treason\n" + std::to_string(n) + "\tno plan: b1fit_3\n");
    std::istringstream ex(t.at("excluded.tsv")), in(t.at("gate-times.tsv")),
        in_w(t.at("gate-times-written.tsv"));
    const auto excluded = analysis::parse_excluded(ex);
    EXPECT_EQ(analysis::gate_set_of(analysis::parse_times(in), excluded).rows.size(), 9u);
    EXPECT_EQ(analysis::gate_set_of(analysis::parse_times(in_w), excluded).rows.size(),
              lost == n ? 9u : 8u);
}

// The null control (docs/prereg.md §5): one session of S1, read three times.
TEST(ReaderTables, TheNullControlsOneSessionGoesThroughTheGate)
{
    std::vector<list_row> rows;
    for (const std::uint64_t n : train_from(10, 10)) {
        for (const list_row &r : null_rows(n)) {
            rows.push_back(r);
        }
    }
    auto gate_of = [&](double copies) {
        machine m;
        m.copies = copies;
        run_data d;
        const attempt a = round_trip(m, rehearsal(slot_id::s1), d, rows);
        EXPECT_NE(value_of(m.start, "null_control"), "");
        const file_map t = reader::null_control_tables(a, rows);
        EXPECT_EQ(t.size(), 4u);
        EXPECT_EQ(t.at("excluded.tsv"), "n\treason\n");
        EXPECT_EQ(t.at("gate-times.tsv"), t.at("gate-times-written.tsv"));
        const std::vector<std::string> s = lines_in(t.at("sessions.tsv"));
        EXPECT_EQ(s.size(), 4u);
        for (std::size_t i = 1; i < s.size(); ++i) {
            EXPECT_EQ(s[i].substr(0, 5), "S" + std::to_string(i) + "\t3\t"); // the one attempt, 3
        }
        std::istringstream in(t.at("gate-times.tsv"));
        const analysis::gate_set set = analysis::gate_set_of(analysis::parse_times(in));
        EXPECT_EQ(set.rows.size(), 10u);
        return analysis::gate(set.rows, 200);
    };
    const analysis::gate_stats null = gate_of(1);
    EXPECT_EQ(null.lengths, 10u);
    EXPECT_EQ(null.conditions, 0);
    // r comes from the copies: were they 10% slower, all nine conditions would pass.
    const analysis::gate_stats slow = gate_of(1.1);
    EXPECT_EQ(slow.conditions, 9);
    EXPECT_NEAR(slow.D[0][0], std::log(1.1), 0.01);

    // Neither reader takes the other's list, and the null control is S1's alone.
    std::uint64_t none = 0;
    const std::vector<list_row> gate = ten_lengths(true);
    const std::array<attempt, 3> a =
        sessions({slot_id::s1, slot_id::s2, slot_id::s3}, gate, false, &none);
    EXPECT_THROW(reader::null_control_tables(a[0], gate), std::invalid_argument);
    EXPECT_THROW(reader::null_control_tables(a[1], rows), std::invalid_argument);
    EXPECT_THROW(reader::tables_of(a, rows, nullptr), std::invalid_argument);
    // A void session is none.
    machine m;
    m.f_plans = 3.0e9;
    run_data d;
    const attempt bad = round_trip(m, rehearsal(slot_id::s1), d, rows);
    EXPECT_THROW(reader::null_control_tables(bad, rows), std::invalid_argument);
}

TEST(ReaderTables, OnlyValidSessionsMakeTables)
{
    const std::vector<list_row> rows = two_lengths(false);
    const planner::model::theta theta = some_theta();
    std::uint64_t none = 0;
    std::array<attempt, 3> a =
        sessions({slot_id::e1, slot_id::e2, slot_id::e3}, rows, false, &none);
    EXPECT_NO_THROW(reader::tables_of(a, rows, &theta));
    const attempt good = a[0];
    auto refused = [&](const std::string &why) {
        try {
            reader::tables_of(a, rows, &theta);
            ADD_FAILURE() << "made tables, wanted: " << why;
        } catch (const std::invalid_argument &e) {
            EXPECT_NE(std::string(e.what()).find(why), std::string::npos) << e.what();
        }
    };
    machine m;
    m.f_plans = 3.0e9;
    run_data d;
    a[0] = round_trip(m, rehearsal(slot_id::e1), d, rows); // void under (b) and (c)
    refused("is no session");
    machine s;
    options smoke = rehearsal(slot_id::e1);
    smoke.smoke = true;
    smoke.out = "somewhere";
    run_data ds;
    a[0] = round_trip(s, smoke, ds, rows);
    refused("smoke");

    // Whether (b) as written holds can hang on the batches that did not run.
    attempt x = good;
    x.verdict.written.b = void_check::written_check::answer::unknown;
    EXPECT_NE(reader::written_refusal(x).find("depends on batches that did not run"),
              std::string::npos);
    x.verdict.written.b = void_check::written_check::answer::yes;
    EXPECT_EQ(reader::written_refusal(x), "(b) as written would have voided it");
}

// ---- E0's and T0's parts ------------------------------------------------------------------------

file_map a_part(std::uint64_t n)
{
    const std::string N = std::to_string(n);
    file_map f;
    f["start.tsv"] = "key\tvalue\ntool\tfcp_slot\nmode\trehearsal\nslot\tE0\nattempt\t2\nn\t" + N +
                     "\nbatch_pause_s\t0.1\nreference_frequency_hz\t4400000000\n";
    f["end.tsv"] = "key\tvalue\nn\t" + N +
                   "\nstarted\t1\ndone\t1\nb3m_pieces\t40\nb3m_no_time\t2\nb4_timed_plans\t9\n"
                   "b4_no_time\t3\nb4_no_plan\t1\nexit\t0\n";
    f["void.tsv"] = "key\tvalue\nvoid_d\tno\n";
    f["planning.tsv"] =
        "n\trole\tsha256\tmedian_ns\tns\tspins\tnote\n" + N + "\tb0\taa\t14250.000\t1;2;3\t0\t-\n" +
        N + "\tb3m\tbb\t1000.000\t1000.000\t0\t-\n" + N +
        "\tb4_own\tbb\t700002000.000\t700002000.000\t7\t-\n" + N +
        "\tb4\tbb\t700003000.000\t700003000.000\t7\t-\n" + N + "\tb1\t-\tNA\tNA\t0\tno plan\n";
    f["checks.tsv"] = "n\trole\trank\tsha256\tL\tbound\terror\tverdict\n" + N +
                      "\tb3m\t0\tbb\t9\t8e-15\t1e-16\tpass\n" + N +
                      "\tb4\t0\tcc\t9\t8e-15\t9e-15\tfail\n" + N +
                      "\tb4\t1\tbb\t9\t8e-15\t1e-16\tpass\n";
    f["plans.tsv"] =
        "# the part's plans\nn\trole\ttree\tsha256\n" + N + "\tb3m\tT\tbb\n" + N + "\tb4\tT\tbb\n";
    const std::string mid = "\tp\tc\t-\t0011223344556677\t" + N + "\t1\t0\t";
    const auto line = [&](const std::string &what, const std::string &rehearsed,
                          const std::string &probe, const std::string &tries) {
        return N + "\t" + what + mid + rehearsed + "\t64\t" + probe + "\t1.000\t1000\t" + tries +
               "\t-\n";
    };
    f["ledger-" + N + "-1.tsv"] =
        "n\twhat\tpiece\tcontext\tmaps\thash\theader\tops\tzeros\trehearsed\tm\tprobe\tns\tps"
        "\ttries\tnone\n" +
        line("piece", "-", "5", "b0.0:1.0:0:4.4000;b1.0:1.0:4:4.0000;b1.1:1.0:0:4.3500") +
        line("piece", "node 9", "5", "b0.0:untimed;b1.0:untimed") +
        line("root", "-", "5", "b0.0:1.0:0:4.4890;b1.0:1.0:0:4.4870");
    f["ledger-" + N + "-2.tsv"] =
        f["ledger-" + N + "-1.tsv"].substr(0, f["ledger-" + N + "-1.tsv"].find('\n') + 1) +
        line("whole", "-", "5", "b0.0:1.0:0:4.4;b1.0:1.0:4:4.4;b1.1:1.0:0:4.4") +
        line("whole", "-", "5", "b0.0:1.0:0:4.4;b1.0:1.0:0:4.4") +
        line("whole", "header 9", "5", "b0.0:untimed");
    return f;
}

reader::part part_of(const file_map &f)
{
    return reader::read_part([&f](const std::string &name) -> std::optional<std::string> {
        const auto it = f.find(name);
        return it == f.end() ? std::nullopt : std::optional<std::string>(it->second);
    });
}

TEST(ReaderParts, PlanningLessTheSpinsAndThePiecesFrequencies)
{
    const reader::part p = part_of(a_part(192));
    EXPECT_EQ(p.n, 192u);
    EXPECT_EQ(p.number, 2);
    // 4.0 is 9% off and 4.35 1.1%; of the root trees' 4.489 is 2.02% off and 4.487 1.98%.
    EXPECT_EQ(p.pieces.first, 2);
    EXPECT_EQ(p.pieces.first_off, 1);
    EXPECT_EQ(p.pieces.rerun, 1);
    EXPECT_EQ(p.pieces.rerun_off, 0);
    EXPECT_EQ(p.roots.first, 2);
    EXPECT_EQ(p.roots.first_off, 1);
    // 7 spins of 0.1 s: two probes and five batch tries.
    const file_map t = reader::part_tables({part_of(a_part(1024)), p});
    const std::string &planning = t.at("planning.tsv");
    // Parts from before entry 16 had no wait: less the waits is as measured.
    EXPECT_NE(planning.find("192\tsmooth\tb4\tbb\t700003000.000\t7\t3000.000\t0\t"
                            "700003000.000\t-\n"),
              std::string::npos)
        << planning;
    EXPECT_NE(planning.find("192\tsmooth\tb0\taa\t14250.000\t0\t14250.000\t0\t14250.000\t-\n"),
              std::string::npos);
    EXPECT_NE(planning.find("192\tsmooth\tb1\t-\tNA\t0\tNA\t0\tNA\tno plan\n"), std::string::npos);
    EXPECT_NE(t.at("plan-waits.tsv").find("all\twhole\t0\t0\t0\t0\t0\t0\t0\t0\tnone\n"),
              std::string::npos)
        << t.at("plan-waits.tsv");
    EXPECT_LT(planning.find("\n192\t"), planning.find("\n1024\t"));
    // Parts from before entry 15: their pieces took flags 1, 3 and 5, and none carries flag 2.
    EXPECT_NE(t.at("piece-frequency.tsv")
                  .find("all\tpiece\t4\t2\t0.500000\t2\t0\t0.000000\t0\t0\t0\t0\t1,3,5\n"),
              std::string::npos)
        << t.at("piece-frequency.tsv");
    EXPECT_EQ(t.at("choices.tsv"), "n\trole\ttree\tsha256\n192\tb3m\tT\tbb\n192\tb4\tT\tbb\n"
                                   "1024\tb3m\tT\tbb\n1024\tb4\tT\tbb\n");
    EXPECT_EQ(t.at("failed-checks.tsv"), "n\trole\trank\tsha256\tL\tbound\terror\tverdict\n"
                                         "192\tb4\t0\tcc\t9\t8e-15\t9e-15\tfail\n"
                                         "1024\tb4\t0\tcc\t9\t8e-15\t9e-15\tfail\n");
    EXPECT_EQ(t.at("left-out.tsv"),
              "n\tb3m_pieces\tb3m_no_time\tb4_timed_plans\tb4_no_time\tb4_no_plan\n"
              "192\t40\t2\t9\t3\t1\n1024\t40\t2\t9\t3\t1\n");
    EXPECT_THROW(reader::part_tables({p, p}), std::invalid_argument);
}

TEST(ReaderParts, RefusesAPartThatStoppedOrWhoseSpinsDoNotAddUp)
{
    auto refused = [](const file_map &f, const std::string &why) {
        try {
            part_of(f);
            ADD_FAILURE() << "read, wanted: " << why;
        } catch (const std::invalid_argument &e) {
            EXPECT_NE(std::string(e.what()).find(why), std::string::npos) << e.what();
        }
    };
    file_map f = a_part(192);
    change(f, "planning.tsv", "\t7\t-", "\t8\t-");
    refused(f, "spins are not the ledger's 7");
    f = a_part(192);
    change(f, "void.tsv", "void_d\tno", "void_d\tyes");
    refused(f, "has no session");
    f = a_part(192);
    f.erase("end.tsv");
    refused(f, "no end record");
    f = a_part(192);
    change(f, "start.tsv", "slot\tE0", "slot\tE1");
    refused(f, "has no parts");
    f = a_part(192);
    try { // and a rehearsal is not eval mode's
        reader::read_part([&f](const std::string &name) { return std::optional(f.at(name)); },
                          reader::reading::eval);
        ADD_FAILURE() << "a rehearsal read as eval mode's";
    } catch (const std::invalid_argument &e) {
        EXPECT_NE(std::string(e.what()).find("not eval mode's"), std::string::npos) << e.what();
    }
    change(f, "start.tsv", "mode\trehearsal", "mode\teval");
    refused(f, "not a rehearsal's");
    f = a_part(192);
    change(f, "ledger-192-1.tsv", "\troot\t", "\tstem\t");
    refused(f, "a line of kind stem");
    f = a_part(192);
    change(f, "ledger-192-1.tsv", "b1.0:untimed", "b1.0:1.0:0:4.4");
    refused(f, "both timed and rehearsed");
    f = a_part(192);
    f.erase("ledger-192-1.tsv");
    refused(f, "no ledger-192-1.tsv");
    f = a_part(192);
    change(f, "plans.tsv", "b4\tT\tbb", "b4\tT\tcc");
    refused(f, "a plan that checks.tsv does not pass");
    f = a_part(192); // none of B4's plans passed, and it has one all the same
    change(f, "checks.tsv", "\tb4\t1\tbb\t9\t8e-15\t1e-16\tpass",
           "\tb4\t1\tbb\t9\t8e-15\t9e-15\tfail");
    refused(f, "a plan that checks.tsv does not pass");
    f = a_part(192);
    change(f, "plans.tsv", "192\tb4\tT\tbb\n", "");
    refused(f, "lacks b4's choice");
    f = a_part(192);
    change(f, "checks.tsv", "\tb4\t0", "\tb2_1\t0");
    refused(f, "checks.tsv: a line that is not the part's");
    // Entry 15. A part from before it has no piece with flag 2.
    f = a_part(192);
    change(f, "ledger-192-1.tsv", "b1.0:1.0:4:4.0000", "b1.0:1.0:2:4.0000");
    refused(f, "flag 2, which the part's pieces did not take");
    f = a_part(192);
    change(f, "start.tsv", "\nn\t", "\ntimer_piece_flags\t1,2\nn\t");
    refused(f, "timer_piece_flags 1,2");
    // From it, a try's flag 2 is what its frequency gives: the edge is 3.96 GHz.
    const auto from_entry_15 = [] {
        file_map g = a_part(192);
        g["start.tsv"] += "timer_piece_flags\t1,2,3,5\nfrequency_tol\t0.1\n";
        return g;
    };
    f = from_entry_15();
    change(f, "ledger-192-1.tsv", "b1.0:1.0:4:4.0000", "b1.0:1.0:0:3.9000");
    refused(f, "a piece's try at 3.9000 GHz without flag 2");
    f = from_entry_15();
    change(f, "ledger-192-1.tsv", "b0.0:1.0:0:4.4000", "b0.0:1.0:2:4.0300");
    refused(f, "a piece's try at 4.0300 GHz with flag 2");
    for (const char *edge : {"b0.0:1.0:0:3.9600", "b0.0:1.0:2:3.9600"}) {
        f = from_entry_15(); // within the ledger's rounding of the edge: not judged
        change(f, "ledger-192-1.tsv", "b0.0:1.0:0:4.4000", edge);
        EXPECT_NO_THROW(part_of(f)) << edge;
    }
}

// A part under entry 16: each timing a ledger line with its host load, the wait before it and
// whether it counts. A piece timed again for its load; a root tree timed again for want of a batch,
// then for its load after a wait that reached the limit, its third timing counting with flag 4; a
// plan of B4's whose host load was unknown.
file_map a_part16(std::uint64_t n)
{
    const std::string N = std::to_string(n);
    file_map f = a_part(n);
    f["start.tsv"] += "timer_piece_flags\t1,2,3,5\nfrequency_tol\t0.1\nmax_host_load\t0.5\n"
                      "timer_load_window_s\t1.000\ntimer_wait_window_s\t1.000\n"
                      "timer_quiet_windows\t5\ntimer_wait_max_s\t1800.000\ntimer_timings\t3\n";
    f["planning.tsv"] = "n\trole\tsha256\tmedian_ns\tns\tspins\twait_ms\tnote\n" + N +
                        "\tb0\taa\t14250.000\t1;2;3\t0\t0\t-\n" + N +
                        "\tb3m\tbb\t1900000000000.000\t1900000000000.000\t0\t1811012\t-\n" + N +
                        "\tb4_own\tbb\t7000000000.000\t7000000000.000\t7\t5000\t-\n" + N +
                        "\tb4\tbb\t1907000000000.000\t1907000000000.000\t7\t1816012\t-\n" + N +
                        "\tb1\t-\tNA\tNA\t0\t0\tno plan\n";
    const std::string mid = "\tc\t-\t0011223344556677\t" + N + "\t1\t0\t";
    const auto line = [&](const std::string &what, const std::string &piece,
                          const std::string &rehearsed, const std::string &tries,
                          const std::string &ns, const std::string &tail) {
        return N + "\t" + what + "\t" + piece + mid + rehearsed + "\t64\t5\t" + ns + "\t" +
               (ns == "NA" ? "NA" : "1000") + "\t" + tries + "\t" +
               (ns == "NA" ? "no batch left" : "-") + "\t" + tail + "\n";
    };
    const std::string header = in_context::ledger_header() + "\n";
    const std::string clean = "b0.0:1.0:0:4.4000;b1.0:1.0:0:4.4000;b2.0:1.0:0:4.4000";
    f["ledger-" + N + "-1.tsv"] =
        header + line("piece", "p", "-", clean, "1.000", "1\t0.900\t-\t0") +
        line("piece", "p", "-", clean, "1.000", "2\t0.100\tquiet:5012:5\t1") +
        line("piece", "q", "node 9", "b0.0:untimed;b1.0:untimed", "1.000", "1\t-\t-\t1") +
        line("root", "r", "-", "b0.0:1.0:2:3.0000;b0.1:1.0:2:3.0000", "NA", "1\t0.200\t-\t0") +
        line("root", "r", "-", clean, "1.000", "2\t0.800\ttimeout:1800000:1800\t0") +
        line("root", "r", "-", clean, "1.000", "3\t0.900\tquiet:6000:6\t1");
    f["ledger-" + N + "-2.tsv"] =
        header + line("whole", "w", "header 9", "b0.0:untimed", "1.000", "1\t-\t-\t1") +
        line("whole", "v", "-", "b0.0:1.0:0:4.4;b1.0:1.0:0:4.4", "1.000", "1\tNA\t-\t0") +
        line("whole", "v", "-", "b0.0:1.0:0:4.4;b1.0:1.0:4:4.4;b1.1:1.0:0:4.4", "1.000",
             "2\t0.300\tquiet:5000:5\t1");
    return f;
}

TEST(ReaderParts, FromEntrySixteenEachTimingIsALineAndTheWaitsAreReported)
{
    const reader::part p = part_of(a_part16(192));
    EXPECT_EQ(p.load_rule, "entry 16");
    EXPECT_EQ(p.piece_load.timings, 2);
    EXPECT_EQ(p.piece_load.flag4, 1);
    EXPECT_EQ(p.piece_load.again_load, 1);
    EXPECT_EQ(p.root_load.again_no_batch, 1);
    EXPECT_EQ(p.root_load.timeouts, 1);
    EXPECT_EQ(p.root_load.counted_flag4, 1);
    EXPECT_EQ(p.whole_load.flag4, 1); // its host load unknown
    // The root tree's first timing had no batch, but it was timed again: it is not left out.
    EXPECT_EQ(p.roots.no_batch, 0);
    EXPECT_EQ(p.roots.first_flag2, 1);
    EXPECT_EQ(p.roots.rerun_flag2, 1);
    const file_map t = reader::part_tables({part_of(a_part(1024)), p});
    const std::string &w = t.at("plan-waits.tsv");
    EXPECT_EQ(w, "n\twhat\ttimings\tflag4\tagain_load\tagain_no_batch\twaits\twait_ms\ttimeouts\t"
                 "counted_flag4\tload_rule\n"
                 "192\tpiece\t2\t1\t1\t0\t1\t5012\t0\t0\tentry 16\n"
                 "192\troot\t3\t2\t1\t1\t2\t1806000\t1\t1\tentry 16\n"
                 "192\twhole\t2\t1\t1\t0\t1\t5000\t0\t0\tentry 16\n"
                 "1024\tpiece\t0\t0\t0\t0\t0\t0\t0\t0\tnone\n"
                 "1024\troot\t0\t0\t0\t0\t0\t0\t0\t0\tnone\n"
                 "1024\twhole\t0\t0\t0\t0\t0\t0\t0\t0\tnone\n"
                 "all\tpiece\t2\t1\t1\t0\t1\t5012\t0\t0\tmixed\n"
                 "all\troot\t3\t2\t1\t1\t2\t1806000\t1\t1\tmixed\n"
                 "all\twhole\t2\t1\t1\t0\t1\t5000\t0\t0\tmixed\n");
    // Planning time as measured, less the spins (entry 4) and less the waits (entry 16).
    const std::string &planning = t.at("planning.tsv");
    EXPECT_NE(
        planning.find("192\tsmooth\tb3m\tbb\t1900000000000.000\t0\t1900000000000.000\t1811012\t"
                      "88988000000.000\t-\n"),
        std::string::npos)
        << planning;
    EXPECT_NE(
        planning.find("192\tsmooth\tb4\tbb\t1907000000000.000\t7\t1906300000000.000\t1816012\t"
                      "90988000000.000\t-\n"),
        std::string::npos);
    EXPECT_NE(planning.find("1024\tpow2\tb4\tbb\t700003000.000\t7\t3000.000\t0\t700003000.000\t-"),
              std::string::npos);
}

TEST(ReaderParts, FromEntrySixteenALineThatBreaksItsRuleIsRefused)
{
    auto refused = [](const file_map &f, const std::string &why) {
        try {
            part_of(f);
            ADD_FAILURE() << "read, wanted: " << why;
        } catch (const std::invalid_argument &e) {
            EXPECT_NE(std::string(e.what()).find(why), std::string::npos) << e.what();
        }
    };
    const std::string one = "ledger-192-1.tsv", two = "ledger-192-2.tsv";
    file_map f = a_part16(192);
    change(f, one, "1\t0.900\t-\t0", "1\t0.400\t-\t0");
    refused(f, "a timing with host load 0.400 and a batch that is timed again (timing 1 of 3)");
    f = a_part16(192);
    change(f, one, "1\t0.200\t-\t0", "1\t0.200\t-\t1");
    refused(f, "a timing with no batch that is not timed again");
    f = a_part16(192);
    change(f, two, "1\tNA\t-\t0", "1\tNA\t-\t1");
    refused(f, "a timing with host load NA that is not timed again");
    f = a_part16(192);
    change(f, one, "quiet:5012:5", "quiet:5012:4");
    refused(f, "a wait \"quiet:5012:4\" that its rule does not end");
    f = a_part16(192);
    change(f, one, "timeout:1800000:1800", "timeout:1799999:1800");
    refused(f, "that its rule does not end");
    f = a_part16(192);
    change(f, one, "2\t0.100\tquiet:5012:5\t1", "3\t0.100\tquiet:5012:5\t1");
    refused(f, "a plan timed again whose next timing does not follow it");
    f = a_part16(192);
    change(f, one, "3\t0.900\tquiet:6000:6\t1", "4\t0.900\tquiet:6000:6\t1");
    refused(f, "a timing 4 of 3");
    f = a_part16(192);
    change(f, one, "1\t0.900\t-\t0", "1\t0.900\tquiet:5000:5\t0");
    refused(f, "a first timing after a wait");
    f = a_part16(192);
    change(f, one, "2\t0.100\tquiet:5012:5\t1", "2\t0.100\t-\t1");
    refused(f, "a timing again with no wait before it");
    f = a_part16(192);
    change(f, one, "2\t0.100\tquiet:5012:5\t1", "2\t-\tquiet:5012:5\t1");
    refused(f, "a timed line with no host load");
    f = a_part16(192);
    change(f, one, "1\t-\t-\t1", "1\t0.100\t-\t1");
    refused(f, "a line with no timing that has a host load");
    f = a_part16(192);
    change(f, two, "quiet:5000:5", "slept:5000:5");
    refused(f, "a wait \"slept:5000:5\"");
    f = a_part16(192); // the ledger ends with a plan still to be timed again
    f[two] = f[two].substr(0, f[two].rfind("192\twhole\tv"));
    change(f, "planning.tsv", "\t5000\t-", "\t0\t-");
    change(f, "planning.tsv", "\t1816012\t-", "\t1811012\t-");
    change(f, "planning.tsv", "\t7\t", "\t3\t");
    change(f, "planning.tsv", "\t7\t", "\t3\t");
    refused(f, "the ledger ends before a plan timed again is timed: whole v");
    f = a_part16(192);
    change(f, "planning.tsv", "\t1811012\t-", "\t1811013\t-");
    refused(f, "the waits are not the ledger's 1816012 ms");
    f = a_part16(192);
    change(f, "planning.tsv", "\t14250.000\t1;2;3\t0\t0\t-", "\t9000000.000\t1;2;3\t0\t5\t-");
    refused(f, "the waits are not the ledger's");
    f = a_part16(192); // each window spins at least a second
    change(f, one, "quiet:5012:5", "quiet:4998:5");
    refused(f, "a wait \"quiet:4998:5\" shorter than its windows");
    f = a_part16(192);
    change(f, one, "NA\tb0.0:1.0:2:3.0000;b0.1:1.0:2:3.0000\tno batch left",
           "NA\tb0.0:1.0:2:3.0000;b0.1:1.0:2:3.0000\t-");
    refused(f, "a timed line whose none is \"-\", not \"no batch left\"");
    f = a_part16(192); // the ledger writes a load exactly: just over h is over it
    change(f, one, "1\t0.900\t-\t0", "1\t0.5003\t-\t0");
    EXPECT_EQ(part_of(f).piece_load.flag4, 1);
    change(f, one, "1\t0.5003\t-\t0", "1\t0.5003\t-\t1");
    refused(f, "a timing with host load 0.5003 that is not timed again");
    f = a_part16(192); // waits inside a time are not longer than it
    change(f, "planning.tsv", "\t7000000000.000\t7000000000.000\t",
           "\t4000000000.000\t4000000000.000\t");
    refused(f, "planning.tsv: b4_own's waits are longer than its time");
    f = a_part16(192); // the old planning.tsv with entry 16's ledger
    change(f, "planning.tsv", "\tspins\twait_ms\tnote", "\tspins\tnote");
    refused(f, "planning.tsv");
    f = a_part16(192);
    change(f, "start.tsv", "timer_quiet_windows\t5", "timer_quiet_windows\t0");
    refused(f, "entry 16's values");
    f = a_part(192); // a part from before entry 16 with its columns
    f[one] = a_part16(192)[one];
    refused(f, one);
}

TEST(ReaderParts, FromEntryFifteenPiecesTakeFlagTwoAndTheReportCountsIt)
{
    file_map f = a_part(192);
    f["start.tsv"] += "timer_piece_flags\t1,2,3,5\nfrequency_tol\t0.1\n";
    std::string &l = f["ledger-192-1.tsv"];
    // A piece: batch 0 at the low clock (0.916 of 4.4 GHz) stands; batch 1 is under 3.96 GHz and
    // its re-run stands; batch 2 stays under it through its 3 re-runs.
    const std::string piece = "b0.0:1.0:0:4.4000;b1.0:1.0:4:4.0000;b1.1:1.0:0:4.3500";
    l.replace(l.find(piece), piece.size(),
              "b0.0:1.0:0:4.0300;b1.0:1.0:2:3.9000;b1.1:1.0:0:4.0300;b2.0:1.0:2:3.0000;"
              "b2.1:1.0:2:2.5000;b2.2:1.0:2:2.5000;b2.3:1.0:2:2.5000");
    // A root tree whose two batches both stay flagged: it has no time for want of a batch.
    const std::string root = "b0.0:1.0:0:4.4890;b1.0:1.0:0:4.4870";
    std::string slow;
    for (int b = 0; b < 2; ++b) {
        for (int a = 0; a < 4; ++a) {
            slow += (slow.empty() ? "b" : ";b") + std::to_string(b) + "." + std::to_string(a) +
                    ":1.0:2:2.0000";
        }
    }
    l.replace(l.find(root), root.size(), slow);
    const reader::part p = part_of(f);
    EXPECT_EQ(p.piece_flags, "1,2,3,5");
    EXPECT_EQ(p.pieces.first, 3);
    EXPECT_EQ(p.pieces.first_flag2, 2);
    EXPECT_EQ(p.pieces.rerun, 4);
    EXPECT_EQ(p.pieces.rerun_flag2, 3);
    EXPECT_EQ(p.pieces.still_flag2, 1);
    EXPECT_EQ(p.pieces.no_batch, 0);
    EXPECT_EQ(p.roots.first_flag2, 2);
    EXPECT_EQ(p.roots.rerun_flag2, 6);
    EXPECT_EQ(p.roots.still_flag2, 2);
    EXPECT_EQ(p.roots.no_batch, 1);
    const file_map t = reader::part_tables({p});
    const std::string &freq = t.at("piece-frequency.tsv");
    EXPECT_NE(freq.find("192\tpiece\t3\t3\t1.000000\t4\t4\t1.000000\t2\t3\t1\t0\t1,2,3,5\n"),
              std::string::npos)
        << freq;
    EXPECT_NE(freq.find("192\troot\t2\t2\t1.000000\t6\t6\t1.000000\t2\t6\t2\t1\t1,2,3,5\n"),
              std::string::npos)
        << freq;
    // Parts under both rules: the rows over all of them say so.
    const std::string both =
        reader::part_tables({part_of(a_part(1024)), p}).at("piece-frequency.tsv");
    EXPECT_NE(both.find("all\tpiece\t5\t"), std::string::npos) << both;
    EXPECT_NE(both.find("\tmixed\n"), std::string::npos) << both;
}

// ---- Eval mode, from the stand-in for GitHub ----------------------------------------------------

std::string sha_hex(const std::string &s)
{
    return sha256_hex(std::span(reinterpret_cast<const std::uint8_t *>(s.data()), s.size()));
}

// The stand-in with made-up inputs frozen: S's plan list, theta files and an accuracy file.
struct eval_rig {
    launch::stand_in g;
    std::map<std::string, std::string> inputs; // by name under results/prereg
    const std::string build1 = std::string(64, 'b'), build2 = std::string(64, '2');
    long long clock = launch::at("2027-01-01T10:00:00Z");
    int attempts = 0;
    run_data last; // the last run's

    explicit eval_rig(std::map<std::string, std::string> in,
                      const std::string &args = launch::args_text())
        : inputs(std::move(in))
    {
        g.from.table = &made_up();
        inputs["eval-args.tsv"] = args;
        inputs["builds.tsv"] = launch::eval::builds_header() + "\nfcp_slot\t1\t" + build1 +
                               "\tclang 21\t27.3\nfcp_slot\t2\t" + build2 + "\tclang 21\t27.3\n";
        commit("results/prereg", inputs, "model-v1");
    }
    void commit(const std::string &dir, const std::map<std::string, std::string> &files,
                const std::string &tag)
    {
        ASSERT_EQ(launch::sh("mkdir -p " + dir, g.work).exit, 0);
        for (const auto &[name, text] : files) {
            launch::write_file(g.work + "/" + dir + "/" + name, text);
        }
        ASSERT_EQ(launch::sh("git add -A && git commit -q -m freeze && git tag -a " + tag +
                                 " -m frozen && git push -q origin main " + tag,
                             g.work)
                      .exit,
                  0);
    }
    // An attempt run on the fake machine in eval mode, as the launcher would push it.
    file_map run(slot_id s, const std::vector<list_row> &rows, const std::string &list,
                 const drop_set &drops = {}, double f_plans = 4.415e9)
    {
        machine m;
        m.f_plans = f_plans;
        run_data d;
        options o = eval_slot(s);
        o.attempt = ++attempts;
        hooks h = fake_hooks(m);
        h.accuracy = [&](const std::vector<list_row> &, drop_set &out, std::string &) {
            out = drops;
            return true;
        };
        h.file_sha256 = [&](const std::string &path, std::string &hex, std::string &) {
            hex = sha_hex(path == o.list       ? list
                          : path == o.accuracy ? inputs.at("accuracy.txt")
                                               : inputs.at(path));
            return true;
        };
        EXPECT_EQ(run_slot(made_up(), o, rows, "/Users/someone", m.t0, h, d), 0);
        file_map f = files_of(m, d, 0);
        last = d;
        if (build_of(s) == 2) {
            change(f, "start.tsv", build1, build2);
        }
        return f;
    }
    void push(slot_id s, file_map f, long long after_s = 60)
    {
        clock += 7200;
        change(f, "end.tsv", "2026-12-18T10:00:00Z", rule_d::utc_of(clock - after_s));
        g.push_files(name_of(s), attempts, f, clock);
    }
    std::string read(const std::string &set, reader::eval_reading &out) const
    {
        std::string why;
        EXPECT_EQ(reader::read_set(g.from, set, out, why), why.empty());
        EXPECT_EQ(why.empty(), !out.tables.empty());
        return why;
    }
};

std::string accuracy_of(const std::vector<std::string> &lines)
{
    std::string s = std::string(kAccuracyHead) + "\nn\trole\tsha256\tL\tbound\terror\tverdict\n";
    for (const std::string &l : lines) {
        s += l + "\n";
    }
    return s;
}

std::map<std::string, std::string> made_up_inputs(const std::vector<list_row> &rows,
                                                  const std::string &accuracy)
{
    std::map<std::string, std::string> in{{"s.tsv", text_of(rows)}, {"accuracy.txt", accuracy}};
    for (const std::string fit : {"b2_1", "b2_2", "b2_3", "b1fit_1", "b1fit_2", "b1fit_3"}) {
        in[fit + ".txt"] = planner::model::theta_text(some_theta());
    }
    return in;
}

// A part of E0 at train length n as eval mode would write it, done or stopped at its time limit.
file_map eval_part(eval_rig &e, std::uint64_t n, bool done = true)
{
    file_map f = a_part(n);
    const std::string N = std::to_string(n);
    change(f, "start.tsv", "mode\trehearsal", "mode\teval");
    change(f, "start.tsv", "attempt\t2", "attempt\t" + std::to_string(++e.attempts));
    f["start.tsv"] += "accuracy_sha256\t" + sha_hex(e.inputs.at("accuracy.txt")) +
                      "\nbinary_sha256\t" + e.build1 + "\n";
    f["end.tsv"] += "ended_utc\t2026-12-18T10:00:00Z\n";
    for (const char *k : {"-1.tsv", "-2.tsv"}) { // eval mode rehearses no line
        std::vector<std::string> v = lines_in(f["ledger-" + N + k]);
        std::erase_if(v,
                      [](const std::string &l) { return l.find("untimed") != std::string::npos; });
        f["ledger-" + N + k] = joined(v);
    }
    if (!done) {
        change(f, "void.tsv", "void_d\tno", "void_d\tyes\nvoid_d_reason\tpast its time limit");
    }
    return f;
}

TEST(ReaderEval, TheGatesTablesOnceItsTimesMayBeRead)
{
    if (launch::no_git()) {
        GTEST_SKIP() << "no git";
    }
    // b1fit_3 failed the accuracy check at the first length, and an audit plan at the second.
    std::vector<list_row> rows = two_lengths(true);
    const std::uint64_t n0 = rows.front().n, n1 = rows.back().n;
    ASSERT_EQ(rows[2].role, "b1fit_3");
    rows.erase(rows.begin() + 2);
    const std::string sha(64, 'e'),
        line0 = std::to_string(n0) + "\tb1fit_3\t" + sha + "\t5\t1.0e-15\t2.0e-15\tfail",
        line1 = std::to_string(n1) + "\taudit_07\t-\t-\tNA\tNA\tno plan: too deep";
    // A pass at a length of the slot has no line in accuracy.tsv.
    const auto inputs =
        made_up_inputs(rows, accuracy_of({std::to_string(n0) + "\taudit_01\t" +
                                              std::string(64, 'd') + "\t5\t2.0e-15\t1.0e-15\tpass",
                                          line0, line1}));
    eval_rig e(inputs);
    const std::string list = text_of(rows);
    const drop_set drops{{n0, "b1fit_3"}};
    reader::eval_reading r;
    EXPECT_NE(e.read("S", r).find("blind until S3 has finished"), std::string::npos);

    e.push(slot_id::s1, e.run(slot_id::s1, rows, list, drops));
    // S2's first attempt is void under (b) and (c); its second is the session.
    e.push(slot_id::s2, e.run(slot_id::s2, rows, list, drops, 3.0e9));
    e.push(slot_id::s2, e.run(slot_id::s2, rows, list, drops));
    EXPECT_NE(e.read("S", r).find("blind until S3 has finished"), std::string::npos);
    EXPECT_TRUE(r.said.empty());
    e.push(slot_id::s3, e.run(slot_id::s3, rows, list, drops));
    ASSERT_EQ(e.read("S", r), "");
    EXPECT_EQ(r.tables.at("excluded.tsv"),
              "n\treason\n" + std::to_string(n0) + "\taccuracy: b1fit_3\n");
    EXPECT_EQ(r.tables.at("accuracy.tsv"), "n\trole\tverdict\n" + std::to_string(n0) +
                                               "\tb1fit_3\tfail\n" + std::to_string(n1) +
                                               "\taudit_07\tno plan: too deep\n");
    const std::vector<std::string> s = lines_in(r.tables.at("sessions.tsv"));
    ASSERT_EQ(s.size(), 4u);
    EXPECT_EQ(s[2].substr(0, 5), "S2\t3\t");
    std::istringstream in(r.tables.at("gate-times.tsv")), ex(r.tables.at("excluded.tsv"));
    EXPECT_EQ(
        analysis::gate_set_of(analysis::parse_times(in), analysis::parse_excluded(ex)).rows.size(),
        1u);
    ASSERT_EQ(r.said.size(), 4u);
    const std::string void_bc = launch::name_of(launch::outcome::void_bc);
    EXPECT_EQ(r.said[1].rfind("S2-2: " + void_bc + ", its files are what its", 0), 0u) << r.said[1];
    EXPECT_EQ(r.said[2].rfind("S2-3: valid, its files are what its", 0), 0u) << r.said[2];
    // The void attempt is reported beside its slot's session: it stands in S2's place.
    const std::vector<std::string> t = lines_in(r.tables.at("attempts.tsv"));
    ASSERT_EQ(t.size(), 5u);
    EXPECT_EQ(t[2].rfind("S2\t2\t" + void_bc + "\t2\t2\t2\t", 0), 0u) << t[2];
    EXPECT_NE(t[2].find("\tS1-1 S2-2 S3-4\tvoid.tsv: void_b_or_c 1"), std::string::npos) << t[2];
    EXPECT_NE(t[3].find("\tthe set's\t-"), std::string::npos) << t[3];
    EXPECT_EQ(r.tables.at("S2-2.excluded.tsv"), r.tables.at("excluded.tsv"));
    std::istringstream beside(r.tables.at("S2-2.gate-times.tsv")),
        same(r.tables.at("S2-2.excluded.tsv"));
    const analysis::gate_set b =
        analysis::gate_set_of(analysis::parse_times(beside), analysis::parse_excluded(same));
    EXPECT_TRUE(b.rows.empty());
    EXPECT_EQ(b.out.size(), 2u);
    EXPECT_NE(e.read("E", r).find("blind until E3"), std::string::npos);
    EXPECT_NE(e.read("S4", r).find("is not S, E, T, E0 or T0"), std::string::npos);
}

// The lines of a times table for one session and one n, and those of n alone for session "".
std::vector<std::string> lines_at(const std::string &text, const std::string &n,
                                  const std::string &session, bool gate)
{
    std::vector<std::string> v;
    for (const std::string &l : lines_in(text)) {
        std::istringstream in(l);
        std::string a, b, c;
        in >> a >> b >> c;
        if (a == n && (session.empty() || (gate ? c : b) == session)) {
            v.push_back(l);
        }
    }
    return v;
}

TEST(ReaderEval, ASlotThatEndedWithoutASession)
{
    if (launch::no_git()) {
        GTEST_SKIP() << "no git";
    }
    const std::vector<list_row> rows = two_lengths(true);
    const std::string list = text_of(rows);
    eval_rig e(made_up_inputs(rows, accuracy_of({})));
    const file_map s1 = e.run(slot_id::s1, rows, list);
    e.push(slot_id::s1, s1);
    // S2 ends by Ctrl-C in its second length: it gets no further attempt.
    file_map f = e.run(slot_id::s2, rows, list);
    const run_data d = e.last;
    e.clock += 7200;
    f = cut_off(f, d, "fcp_slot_exit\tsignal 2\nended_utc\t" + rule_d::utc_of(e.clock - 60) + "\n");
    e.g.push_files("S2", e.attempts, f, e.clock);
    const file_map s3 = e.run(slot_id::s3, rows, list);
    e.push(slot_id::s3, s3);

    reader::eval_reading r;
    ASSERT_EQ(e.read("S", r), "");
    EXPECT_EQ(std::count_if(r.said.begin(), r.said.end(),
                            [](const std::string &s) {
                                return s.rfind("S2 ended without a session: ", 0) == 0 &&
                                       s.find("The gate does not pass") != std::string::npos;
                            }),
              1);
    std::vector<std::string> names;
    for (const auto &[name, text] : r.tables) {
        names.push_back(name);
    }
    EXPECT_EQ(names, (std::vector<std::string>{"S1-1.excluded.tsv", "S1-1.gate-times.tsv",
                                               "S2-2.excluded.tsv", "S2-2.gate-times.tsv",
                                               "S3-3.excluded.tsv", "S3-3.gate-times.tsv",
                                               "attempts.tsv"}));
    const std::vector<std::string> t = lines_in(r.tables.at("attempts.tsv"));
    ASSERT_EQ(t.size(), 4u);
    EXPECT_NE(t[1].find("\tS1-1 S1-1 S3-3\t-"), std::string::npos) << t[1];
    EXPECT_EQ(t[2].rfind("S2\t2\t" + launch::name_of(launch::outcome::stopped) + "\t2\t1\t0\t", 0),
              0u)
        << t[2];
    EXPECT_NE(t[2].find("\tS1-1 S2-2 S3-3\tSIGINT ended fcp_slot"), std::string::npos) << t[2];
    EXPECT_NE(t[3].find("\tS1-1 S3-3 S3-3\t-"), std::string::npos) << t[3];

    // S2's one length, with S1's and S3's times of it and none of the other's.
    const std::string n0 = std::to_string(d.order[0]), n1 = std::to_string(d.order[1]);
    const std::string &b = r.tables.at("S2-2.gate-times.tsv");
    EXPECT_EQ(lines_at(b, n0, "S1", true), lines_at(s1.at("gate-times.tsv"), n0, "S1", true));
    EXPECT_EQ(lines_at(b, n0, "S2", true), lines_at(f.at("gate-times.tsv"), n0, "S2", true));
    EXPECT_EQ(lines_at(b, n0, "S3", true), lines_at(s3.at("gate-times.tsv"), n0, "S3", true));
    EXPECT_EQ(lines_at(b, n0, "", true).size(), 3u);
    EXPECT_TRUE(lines_at(b, n1, "", true).empty());
    // The gate takes the two tables as fcp_gate reads them.
    std::istringstream times(b), ex(r.tables.at("S2-2.excluded.tsv"));
    const analysis::gate_set set =
        analysis::gate_set_of(analysis::parse_times(times), analysis::parse_excluded(ex));
    EXPECT_EQ(analysis::gate(set.rows, 40).lengths, 1u);
    // S1's own report: its two lengths, its times in S2's place as well.
    const std::string &c = r.tables.at("S1-1.gate-times.tsv");
    EXPECT_EQ(lines_at(c, n1, "", true).size(), 3u);
    std::string as_s2 = lines_at(c, n1, "S1", true).at(0);
    as_s2.replace(as_s2.find("\tS1\t"), 4, "\tS2\t");
    EXPECT_EQ(lines_at(c, n1, "S2", true), std::vector<std::string>{as_s2});
}

TEST(ReaderEval, RefusesASessionThatDidNotRunOnTheTagsFiles)
{
    if (launch::no_git()) {
        GTEST_SKIP() << "no git";
    }
    const std::vector<list_row> rows = two_lengths(true);
    const std::string list = text_of(rows), ok = accuracy_of({});
    const auto refused = [&](const std::string &file, const std::string &from,
                             const std::string &to, const std::string &want) {
        eval_rig e(made_up_inputs(rows, ok));
        for (const slot_id s : {slot_id::s1, slot_id::s2, slot_id::s3}) {
            file_map f = e.run(s, rows, list);
            if (s == slot_id::s2 && !file.empty()) {
                change(f, file, from, to);
            }
            e.push(s, f);
        }
        reader::eval_reading r;
        const std::string why = e.read("S", r);
        EXPECT_NE(why.find(want), std::string::npos) << "wanted: " << want << "\ngot: " << why;
        EXPECT_EQ(why.empty(), want.empty()) << why;
        EXPECT_EQ(why.find('\t'), std::string::npos);
    };
    refused("", "", "", "");
    refused("start.tsv", sha_hex(ok), std::string(64, '0'), "S2-2: start.tsv: accuracy_sha256");
    refused("start.tsv", sha_hex(list), std::string(64, '0'), "S2-2: start.tsv names another plan");
    refused("start.tsv", std::string(64, '2'), std::string(64, 'b'), "S2-2: start.tsv: S2 runs");
    refused("times.tsv", "\tS2\t", "\tS3\t", "S2-2: times.tsv is not what the ledger gives");
    refused("start.tsv", "mode\teval", "mode\trehearsal", "not eval mode's");
}

TEST(ReaderEval, RefusesAListThatLacksAPlanOrALengthWithoutAReason)
{
    if (launch::no_git()) {
        GTEST_SKIP() << "no git";
    }
    const std::vector<list_row> all = two_lengths(true);
    const std::uint64_t n0 = all.front().n, n1 = all.back().n;
    const auto line = [](std::uint64_t n, const std::string &role) {
        return std::to_string(n) + "\t" + role + "\t" + std::string(64, 'e') +
               "\t5\t1.0e-15\t2.0e-15\tfail";
    };
    const auto read = [&](const std::vector<list_row> &rows, const std::vector<std::string> &lines,
                          reader::eval_reading &r) {
        drop_set drops;
        for (const list_row &x : all) {
            if (std::none_of(rows.begin(), rows.end(),
                             [&](const list_row &y) { return y.n == x.n && y.role == x.role; })) {
                drops.insert({x.n, x.role});
            }
        }
        eval_rig e(made_up_inputs(rows, accuracy_of(lines)));
        for (const slot_id s : {slot_id::s1, slot_id::s2, slot_id::s3}) {
            e.push(s, e.run(s, rows, text_of(rows), drops));
        }
        return e.read("S", r);
    };
    reader::eval_reading r;
    // One planner's line is gone, and the file does not say why.
    std::vector<list_row> rows = all;
    rows.erase(rows.begin() + 2);
    EXPECT_NE(read(rows, {}, r)
                  .find("the plan list lacks b1fit_3 at n " + std::to_string(n0) +
                        ", and the accuracy file does not say why"),
              std::string::npos);

    // All six fail at the second length: S's list has nothing there, the slots ran without it, and
    // the gate drops it with its reason.
    rows = all;
    std::erase_if(rows, [&](const list_row &x) { return x.n == n1; });
    std::vector<std::string> lines;
    for (const char *role : {"b1fit_1", "b1fit_2", "b1fit_3", "b2_1", "b2_2", "b2_3"}) {
        lines.push_back(line(n1, role));
    }
    ASSERT_EQ(read(rows, lines, r), "");
    EXPECT_EQ(r.tables.at("excluded.tsv"),
              "n\treason\n" + std::to_string(n1) +
                  "\taccuracy: b1fit_1, b1fit_2, b1fit_3, b2_1, b2_2, b2_3\n");
    std::istringstream in(r.tables.at("gate-times.tsv")), ex(r.tables.at("excluded.tsv"));
    const analysis::gate_set set =
        analysis::gate_set_of(analysis::parse_times(in), analysis::parse_excluded(ex));
    ASSERT_EQ(set.rows.size(), 1u);
    ASSERT_EQ(set.out.size(), 1u);
    EXPECT_EQ(set.out[0].n, n1);
    EXPECT_EQ(set.out[0].reason, "accuracy: b1fit_1, b1fit_2, b1fit_3, b2_1, b2_2, b2_3");
    // Five reasons are not six.
    lines.pop_back();
    EXPECT_NE(read(rows, lines, r).find("the plan list lacks b2_3 at n"), std::string::npos);
}

TEST(ReaderEval, TheThreeSlotsOfASetRunOnOneList)
{
    if (launch::no_git()) {
        GTEST_SKIP() << "no git";
    }
    const std::vector<list_row> rows = two_lengths(true);
    auto in = made_up_inputs(rows, accuracy_of({}));
    in["other.tsv"] = "# another\n" + in.at("s.tsv");
    eval_rig e(in, launch::args_text([](const std::string &line) {
                   return (line == "S3\t--list\tfile\tresults/prereg/s.tsv"
                               ? "S3\t--list\tfile\tresults/prereg/other.tsv"
                               : line) +
                          "\n";
               }));
    for (const slot_id s : {slot_id::s1, slot_id::s2, slot_id::s3}) {
        e.push(s, e.run(s, rows, text_of(rows)));
    }
    reader::eval_reading r;
    EXPECT_NE(e.read("S", r).find("S3's plan list is not S1's"), std::string::npos);
}

// A plan list as E's.
std::string list_of_e(const std::vector<list_row> &rows)
{
    return "# b2_1 theta results/prereg/b2_1.txt sha256 " +
           sha_hex(planner::model::theta_text(some_theta())) + "\n" + text_of(rows);
}

std::vector<list_row> rows_of_e()
{
    const std::vector<std::uint64_t> n = train_from(10, 2);
    std::vector<list_row> rows = full_rows(n[0]);
    for (const list_row &r : full_rows(n[1])) {
        rows.push_back(r);
    }
    return rows;
}

// E0's part at r.n whose one choice for each planner is r's plan.
file_map chosen_part(eval_rig &e, const list_row &r)
{
    file_map f = eval_part(e, r.n);
    for (const std::string role : {"b3m", "b4"}) {
        change(f, "plans.tsv", "\t" + role + "\tT\tbb\n",
               "\t" + role + "\t" + r.tree + "\t" + r.sha256 + "\n");
        change(f, "checks.tsv", "\t" + role + (role == "b4" ? "\t1\tbb\t" : "\t0\tbb\t"),
               "\t" + role + (role == "b4" ? "\t1\t" : "\t0\t") + r.sha256 + "\t");
    }
    std::string &p = f.at("planning.tsv");
    for (std::size_t at = p.find("\tbb\t"); at != std::string::npos; at = p.find("\tbb\t")) {
        p.replace(at, 4, "\t" + r.sha256 + "\t");
    }
    return f;
}

// E1 to E3 on the rows, after S1 to S3 and E0's two parts, the second pushed after_s late.
std::string read_e(const std::vector<list_row> &rows, const std::array<list_row, 2> &chose,
                   reader::eval_reading &r, long long after_s = 60)
{
    const std::vector<list_row> gate = two_lengths(true);
    eval_rig e(made_up_inputs(gate, accuracy_of({})));
    for (const slot_id s : {slot_id::s1, slot_id::s2, slot_id::s3}) {
        e.push(s, e.run(s, gate, text_of(gate)));
    }
    e.push(slot_id::e0, chosen_part(e, chose[0]));
    e.push(slot_id::e0, chosen_part(e, chose[1]), after_s);
    const std::string list = list_of_e(rows);
    e.commit("results/eval", {{"e.tsv", list}}, "eval-v1");
    for (const slot_id s : {slot_id::e1, slot_id::e2, slot_id::e3}) {
        e.push(s, e.run(s, rows, list));
    }
    return e.read("E", r);
}

TEST(ReaderEval, TheListOfEHasWhatE0Chose)
{
    if (launch::no_git()) {
        GTEST_SKIP() << "no git";
    }
    const std::vector<std::uint64_t> n = train_from(10, 2);
    const std::array<list_row, 2> chose{row_of("b3m", plan_k(n[0], 2)),
                                        row_of("b3m", plan_k(n[1], 2))};
    const auto with = [&](const std::vector<list_row> &more) {
        std::vector<list_row> rows = rows_of_e();
        rows.insert(rows.end(), more.begin(), more.end());
        return rows;
    };
    const auto as_b4 = [](list_row r) {
        r.role = "b4";
        return r;
    };
    reader::eval_reading r;
    const std::vector<list_row> whole =
        with({chose[0], as_b4(chose[0]), chose[1], as_b4(chose[1])});
    ASSERT_EQ(read_e(whole, chose, r), "");
    EXPECT_NE(r.tables.at("plans.tsv").find("\tb3m\t" + chose[0].sha256), std::string::npos);

    const std::string N1 = std::to_string(n[1]);
    EXPECT_NE(read_e(with({chose[0], as_b4(chose[0]), chose[1]}), chose, r)
                  .find("the plan list lacks b4 at n " + N1 + ", which E0 chose"),
              std::string::npos);

    // E0 ended early: its choices are not in the list, and nothing that needs them is computed.
    ASSERT_EQ(read_e(rows_of_e(), chose, r, 24 * 3600 + 1), "");
    ASSERT_FALSE(r.said.empty());
    EXPECT_EQ(
        std::count_if(r.said.begin(), r.said.end(),
                      [](const std::string &s) { return s.rfind("E0 ended early: ", 0) == 0; }),
        1);
    std::istringstream p(r.tables.at("plans.tsv")), t(r.tables.at("times.tsv"));
    const analysis::outcomes::dataset d = analysis::outcomes::dataset_of(
        analysis::outcomes::parse_plans(p), analysis::outcomes::parse_times(t));
    EXPECT_TRUE(d.no_choices);
    EXPECT_NE(
        analysis::outcomes::report(d, 40).find("G\tall\tfit 1\tnot computed: E0 ended early\n"),
        std::string::npos);
}

TEST(ReaderEval, TheEvalTablesFromEvalV1sPlanList)
{
    if (launch::no_git()) {
        GTEST_SKIP() << "no git";
    }
    const std::vector<list_row> rows = rows_of_e();
    const std::string list = list_of_e(rows);
    const std::vector<list_row> gate = two_lengths(true);
    reader::eval_reading r;
    for (const bool other_theta : {true, false}) {
        eval_rig e(made_up_inputs(gate, accuracy_of({})));
        for (const slot_id s : {slot_id::s1, slot_id::s2, slot_id::s3}) {
            e.push(s, e.run(s, gate, text_of(gate)));
        }
        e.commit("results/eval", {{"e.tsv", list}}, "eval-v1");
        for (const slot_id s : {slot_id::e1, slot_id::e2, slot_id::e3}) {
            file_map f = e.run(s, rows, list);
            if (other_theta && s == slot_id::e2) {
                change(f, "start.tsv", "b2_1_sha256\t" + sha_hex(e.inputs.at("b2_1.txt")),
                       "b2_1_sha256\t" + std::string(64, '0'));
            }
            e.push(s, f);
        }
        const std::string why = e.read("E", r);
        EXPECT_EQ(why.find("start.tsv: b2_1_sha256") != std::string::npos, other_theta) << why;
        EXPECT_EQ(why.empty(), !other_theta) << why;
    }
    ASSERT_FALSE(r.tables.empty());
    std::istringstream p(r.tables.at("plans.tsv")), t(r.tables.at("times.tsv"));
    EXPECT_EQ(analysis::outcomes::dataset_of(analysis::outcomes::parse_plans(p),
                                             analysis::outcomes::parse_times(t))
                  .lengths.size(),
              2u);
    EXPECT_EQ(r.tables.at("accuracy.tsv"), "n\trole\tverdict\n");
}

TEST(ReaderEval, AVoidAttemptOfEWithItsOwnPlansAndTimes)
{
    if (launch::no_git()) {
        GTEST_SKIP() << "no git";
    }
    const std::vector<list_row> rows = rows_of_e(), gate = two_lengths(true);
    const std::string list = list_of_e(rows);
    eval_rig e(made_up_inputs(gate, accuracy_of({})));
    for (const slot_id s : {slot_id::s1, slot_id::s2, slot_id::s3}) {
        e.push(s, e.run(s, gate, text_of(gate)));
    }
    e.commit("results/eval", {{"e.tsv", list}}, "eval-v1");
    // The watchdog ends E1-4 in its second length, and E1-5 is the session. E2-6's files are not
    // its ledger's; E2-7 is the session. E3-8 ends in its first length, and E3-9 is the session.
    const auto by_watchdog = [&](slot_id s, bool spoilt, bool in_first = false) {
        file_map f = e.run(s, rows, list);
        e.clock += 7200;
        f = cut_off(f, e.last,
                    "watchdog\tfired\nwatchdog_s\t600\nended_utc\t" + rule_d::utc_of(e.clock - 60) +
                        "\n");
        if (spoilt) {
            change(f, "times.tsv", "\ttwin\t", "\ttwin\t9");
        }
        for (const char *name : {"cells.tsv", "times.tsv", "tries.tsv"}) {
            f[name] = in_first ? lines_in(f.at(name)).front() + "\n" : f.at(name);
        }
        e.g.push_files(name_of(s), e.attempts, f, e.clock);
        return f;
    };
    const file_map lost = by_watchdog(slot_id::e1, false);
    const std::string n0 = std::to_string(e.last.order[0]);
    e.push(slot_id::e1, e.run(slot_id::e1, rows, list));
    by_watchdog(slot_id::e2, true);
    e.push(slot_id::e2, e.run(slot_id::e2, rows, list));
    by_watchdog(slot_id::e3, false, true);
    e.push(slot_id::e3, e.run(slot_id::e3, rows, list));
    reader::eval_reading r;
    ASSERT_EQ(e.read("E", r), "");

    const std::vector<std::string> t = lines_in(r.tables.at("attempts.tsv"));
    ASSERT_EQ(t.size(), 7u);
    EXPECT_NE(t[1].find("\tE1-4 E2-7 E3-9\tthe watchdog stopped fcp_slot"), std::string::npos)
        << t[1];
    EXPECT_NE(t[3].find("\tNA\tnot read: times.tsv is not what the ledger gives"),
              std::string::npos)
        << t[3];
    EXPECT_NE(t[5].find("\tnone: it completed no length\tthe watchdog"), std::string::npos) << t[5];
    EXPECT_EQ(r.tables.count("E2-6.times.tsv") + r.tables.count("E3-8.times.tsv"), 0u);
    EXPECT_EQ(r.tables.count("E1-4.accuracy.tsv") + r.tables.count("E1-4.sessions.tsv"), 0u);
    // Its tables are those of the one length it completed, and the plans keep their places.
    EXPECT_EQ(lines_at(r.tables.at("E1-4.plans.tsv"), n0, "", false),
              lines_at(r.tables.at("plans.tsv"), n0, "", false));
    EXPECT_EQ(lines_at(r.tables.at("E1-4.times.tsv"), n0, "E1", false),
              lines_at(lost.at("times.tsv"), n0, "E1", false));
    std::istringstream p(r.tables.at("E1-4.plans.tsv")), q(r.tables.at("E1-4.times.tsv"));
    const analysis::outcomes::dataset d = analysis::outcomes::dataset_of(
        analysis::outcomes::parse_plans(p), analysis::outcomes::parse_times(q));
    ASSERT_EQ(d.lengths.size(), 1u);
    EXPECT_EQ(std::to_string(d.lengths[0].n), n0);
    EXPECT_TRUE(d.lengths[0].present_all("twin"));
}

TEST(ReaderEval, E0sPartsAndTheLengthsWithNone)
{
    if (launch::no_git()) {
        GTEST_SKIP() << "no git";
    }
    const std::vector<std::uint64_t> n = train_from(10, 2);
    eval_rig e(made_up_inputs(two_lengths(true), accuracy_of({})));
    reader::eval_reading r;
    e.push(slot_id::e0, eval_part(e, n[0]));
    EXPECT_NE(e.read("E0", r).find("blind until E0"), std::string::npos);
    for (int k = 0; k < 3; ++k) {
        e.push(slot_id::e0, eval_part(e, n[1], false));
    }
    ASSERT_EQ(e.read("E0", r), "");
    const std::string N0 = std::to_string(n[0]), N1 = std::to_string(n[1]);
    EXPECT_EQ(r.tables.at("parts.tsv"), "n\tattempt\twhy\n" + N0 + "\t1\t-\n" + N1 +
                                            "\tnone\tvoid under (d): past its time limit\n");
    const std::string lost = "\tvoid under (d)\tpast its time limit\n";
    EXPECT_EQ(r.tables.at("attempts.tsv"), "n\tattempt\toutcome\twhy\n" + N0 + "\t1\tvalid\t-\n" +
                                               N1 + "\t2" + lost + N1 + "\t3" + lost + N1 + "\t4" +
                                               lost);
    EXPECT_EQ(r.tables.at("choices.tsv"),
              "n\trole\ttree\tsha256\n" + N0 + "\tb3m\tT\tbb\n" + N0 + "\tb4\tT\tbb\n");
    EXPECT_EQ(r.said, std::vector<std::string>{"E0: 1 of 2 lengths have a valid part"});
    // A rehearsed line is no eval part's.
    EXPECT_THROW(
        reader::read_part(
            [f = eval_part(e, n[0]), N0](const std::string &name) -> std::optional<std::string> {
                const auto it = f.find(name);
                if (it == f.end()) {
                    return std::nullopt;
                }
                return name == "ledger-" + N0 + "-2.tsv" ? a_part(std::stoull(N0)).at(name)
                                                         : it->second;
            },
            reader::reading::eval),
        std::invalid_argument);
}

TEST(ReaderEval, NoTablesFromAnE0ThatEndedEarlyOrRanOnOtherFiles)
{
    if (launch::no_git()) {
        GTEST_SKIP() << "no git";
    }
    const std::vector<std::uint64_t> n = train_from(10, 2);
    const auto refused = [&](const std::string &file, const std::string &from,
                             const std::string &to, long long after_s, const std::string &want) {
        eval_rig e(made_up_inputs(two_lengths(true), accuracy_of({})));
        e.push(slot_id::e0, eval_part(e, n[0]));
        file_map f = eval_part(e, n[1]);
        if (!file.empty()) {
            change(f, file, from, to);
        }
        e.push(slot_id::e0, f, after_s);
        reader::eval_reading r;
        const std::string why = e.read("E0", r);
        EXPECT_NE(why.find(want), std::string::npos) << "wanted: " << want << "\ngot: " << why;
        EXPECT_EQ(why.empty(), want.empty()) << why;
    };
    refused("", "", "", 60, "");
    refused("start.tsv", sha_hex(accuracy_of({})), std::string(64, '0'), 60,
            "E0-2 (n " + std::to_string(n[1]) + "): start.tsv: accuracy_sha256");
    refused("start.tsv", std::string(64, 'b'), std::string(64, '2'), 60, "start.tsv: E0 runs");

    // A part pushed more than 24 hours after its end ends E0 (§3, Slots), though its files are
    // good: no choice and no planning time, but what the deviations ask of its batches stands.
    eval_rig e(made_up_inputs(two_lengths(true), accuracy_of({})));
    e.push(slot_id::e0, eval_part(e, n[0]));
    e.push(slot_id::e0, eval_part(e, n[1]), 24 * 3600 + 1);
    reader::eval_reading r;
    ASSERT_EQ(e.read("E0", r), "");
    std::vector<std::string> files;
    for (const auto &kv : r.tables) {
        files.push_back(kv.first);
    }
    EXPECT_EQ(files,
              (std::vector<std::string>{"attempts.tsv", "failed-checks.tsv", "left-out.tsv",
                                        "parts.tsv", "piece-frequency.tsv", "plan-waits.tsv"}));
    ASSERT_EQ(r.said.size(), 2u);
    EXPECT_EQ(r.said[1].rfind("E0 ended early: E0-2 ", 0), 0u) << r.said[1];
}

} // namespace
