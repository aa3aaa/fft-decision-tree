// fcp_read in eval mode (bench/eval_read.hpp).
#include "eval_read.hpp"

#include "accuracy_file.hpp"
#include "digest.hpp"
#include "eval_start.hpp"
#include "reader.hpp"

#include "explain.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace fcp::bench::reader {

namespace {

namespace le = launch::eval;
using slot::slot_id;

[[noreturn]] void refuse(const std::string &what)
{
    throw std::invalid_argument(what);
}

std::string sha_of(const std::string &bytes)
{
    return sha256_hex(
        std::span(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()));
}

std::vector<slot_id> slots_of(const std::string &set)
{
    static const std::map<std::string, std::vector<slot_id>> of{
        {"S", {slot_id::s1, slot_id::s2, slot_id::s3}},
        {"E", {slot_id::e1, slot_id::e2, slot_id::e3}},
        {"T", {slot_id::t1, slot_id::t2, slot_id::t3}},
        {"E0", {slot_id::e0}},
        {"T0", {slot_id::t0}}};
    const auto it = of.find(set);
    if (it == of.end()) {
        refuse("\"" + set + "\" is not S, E, T, E0 or T0");
    }
    return it->second;
}

std::string who(const le::attempt &a)
{
    return slot::name_of(a.result.slot) + "-" + std::to_string(a.result.attempt);
}

// An attempt's files as its last commit on its slot's branch has them.
file_source files_at(const launch::git_store &g, const le::attempt &a)
{
    const std::string dir = a.commit + ":" + launch::kRawRoot + "/" + who(a);
    const launch::proc_result ls = g.git({"ls-tree", "--full-tree", "--name-only", dir});
    if (ls.exit != 0) {
        refuse("git ls-tree of " + who(a) + " failed");
    }
    std::set<std::string> names;
    std::istringstream in(ls.out);
    for (std::string name; std::getline(in, name);) {
        names.insert(name);
    }
    return [&g, dir, names](const std::string &name) -> std::optional<std::string> {
        if (names.count(name) == 0) {
            return std::nullopt;
        }
        launch::proc_result r = g.git({"show", dir + "/" + name});
        if (r.exit != 0) {
            refuse("git show of " + name + " failed");
        }
        return std::move(r.out);
    };
}

// The text of slot s's input file given by `option` in eval-args.tsv, from the commit it is read
// from.
std::string input(const launch::git_store &g, const le::world &w, slot_id s,
                  const std::vector<le::slot_arg> &args, const std::string &option)
{
    for (const le::slot_arg &a : args) {
        if (a.slot == s && a.option == option) {
            std::string commit, text, why;
            if (!le::input_of(g, w, a, commit, text, why)) {
                refuse(why);
            }
            return text;
        }
    }
    refuse(slot::name_of(s) + " has no " + option);
}

// The start record's SHA-256 of a file or of the binary against the one it must be.
void same_sha(const file_source &f, const std::string &key, const std::string &want)
{
    const aa::key_values start = launch::parse_kv(f("start.tsv").value_or(""));
    if (launch::value_of(start, key) != want) {
        refuse("start.tsv: " + key + " is not the tags'");
    }
}

void check_binary(const le::view &v, slot_id s, const file_source &f)
{
    const aa::key_values start = launch::parse_kv(f("start.tsv").value_or(""));
    const std::string no = le::build_refusal(v.builds, s, launch::value_of(start, "binary_sha256"));
    if (!no.empty()) {
        refuse("start.tsv: " + no);
    }
}

void read_sessions(const le::sources &from, const le::view &v, const std::vector<slot_id> &slots,
                   const std::vector<le::slot_arg> &args, eval_reading &out, std::string &where)
{
    std::array<attempt, 3> sessions;
    std::string list, theta;
    const std::string accuracy = input(from.git, v.w, slots[0], args, "--accuracy");
    const bool gate = slot::is_gate(slots[0]);
    if (!gate) {
        theta = input(from.git, v.w, slots[0], args, "--b2_1");
    }
    std::vector<slot::list_row> rows;
    for (std::size_t k = 0; k < slots.size(); ++k) {
        const slot_id s = slots[k];
        const auto a = std::find_if(v.w.attempts.begin(), v.w.attempts.end(), [&](const auto &x) {
            return x.result.slot == s && x.result.what == launch::outcome::valid;
        });
        if (a == v.w.attempts.end()) {
            refuse(slot::name_of(s) + " ended without a session: " + le::state_of(s, v.w).why +
                   (gate ? ". The gate does not pass"
                         : ". Every outcome that needs it is reported as not computed") +
                   " (docs/prereg.md section 3, Attempts)");
        }
        const std::string text = input(from.git, v.w, s, args, "--list");
        if (k == 0) {
            list = text;
            std::istringstream in(list);
            rows = slot::read_list(in);
            if (const std::string no = le::choices_refusal(from.git, v.w, args, s, rows);
                !no.empty()) {
                refuse(no);
            }
        } else if (text != list) {
            refuse(slot::name_of(s) + "'s plan list is not " + slot::name_of(slots[0]) + "'s");
        }
        where = who(*a) + ": ";
        const file_source f = files_at(from.git, *a);
        same_sha(f, "accuracy_sha256", sha_of(accuracy));
        if (!gate) {
            same_sha(f, "b2_1_sha256", sha_of(theta));
        }
        check_binary(v, s, f);
        sessions[k] = read_attempt(f, rows, sha_of(list), reading::eval);
        const slot::void_check &c = sessions[k].verdict;
        const std::string no = written_refusal(sessions[k]);
        out.said.push_back(who(*a) + ": its files are what its " +
                           std::to_string(sessions[k].ledger_lines) +
                           " ledger lines give; lengths missing " + std::to_string(c.missing) +
                           " of " + std::to_string(c.lengths) + "; as written, " +
                           (no.empty() ? "(b) and (c) do not hold" : no));
        where.clear();
    }
    std::istringstream acc(accuracy);
    frozen_accuracy file{slot::eval_lengths(*from.table, slots[0]), slot::read_accuracy(acc),
                         false};
    if (!gate) {
        const slot_id p = slots[0] == slot_id::e1 ? slot_id::e0 : slot_id::t0;
        file.no_choices = le::ended_early(p, v.w);
        if (file.no_choices) {
            out.said.push_back(slot::name_of(p) + " ended early: " + le::state_of(p, v.w).why +
                               ". Every outcome that uses best_N, B3m, B4 or planning time is "
                               "reported as not computed");
        }
    }
    std::optional<planner::model::theta> th;
    if (!gate) {
        std::istringstream in(theta);
        th = planner::model::parse_theta(in);
    }
    out.tables = tables_of(sessions, rows, th ? &*th : nullptr, &file);
}

void read_parts(const le::sources &from, const le::view &v, slot_id s,
                const std::vector<le::slot_arg> &args, eval_reading &out, std::string &where)
{
    const std::string accuracy = sha_of(input(from.git, v.w, s, args, "--accuracy"));
    std::vector<part> parts;
    std::string table = "n\tattempt\twhy\n";
    const std::vector<std::uint64_t> &lengths = s == slot_id::e0 ? v.w.test_a : v.w.test_b;
    for (const std::uint64_t n : lengths) {
        const le::attempt *session = nullptr;
        std::string why = "no attempt";
        for (const le::attempt &a : v.w.attempts) {
            if (a.result.slot != s || a.result.n != n || session != nullptr) {
                continue;
            }
            if (a.result.what == launch::outcome::valid) {
                session = &a;
            } else {
                why = launch::name_of(a.result.what) +
                      (a.result.why.empty() ? "" : ": " + a.result.why);
            }
        }
        if (session == nullptr) {
            table += std::to_string(n) + "\tnone\t" + why + "\n";
            continue;
        }
        where = who(*session) + " (n " + std::to_string(n) + "): ";
        const file_source f = files_at(from.git, *session);
        same_sha(f, "accuracy_sha256", accuracy);
        check_binary(v, s, f);
        parts.push_back(read_part(f, reading::eval));
        table += std::to_string(n) + "\t" + std::to_string(session->result.attempt) + "\t-\n";
        where.clear();
    }
    const std::size_t of = parts.size();
    out.tables = part_tables(std::move(parts));
    out.tables["parts.tsv"] = table;
    out.said.push_back(slot::name_of(s) + ": " + std::to_string(of) + " of " +
                       std::to_string(lengths.size()) + " lengths have a valid part");
    // §3, Slots: a slot of parts that ended early gives no plan and no planning time. What the
    // deviations ask of its batches and its left-out pieces stands.
    if (le::ended_early(s, v.w)) {
        out.tables.erase("planning.tsv");
        out.tables.erase("choices.tsv");
        out.said.push_back(slot::name_of(s) + " ended early: " + le::state_of(s, v.w).why +
                           ". Its choices and planning times are not written, and every outcome "
                           "that uses best_N, B3m, B4 or planning time is reported as not computed "
                           "(docs/prereg.md section 3, Slots)");
    }
}

} // namespace

bool read_set(const le::sources &from, const std::string &set, eval_reading &out, std::string &why)
{
    out = {};
    std::string where; // the attempt being read
    try {
        const std::vector<slot_id> slots = slots_of(set);
        le::view v;
        if (!le::read_world(from, v, why)) {
            return false;
        }
        why = le::blind_refusal(slots.back(), v.w);
        if (!why.empty()) {
            return false;
        }
        std::vector<le::slot_arg> args;
        if (!le::read_args(from.git, v.w, args, why)) {
            return false;
        }
        if (slot::is_part(slots[0])) {
            read_parts(from, v, slots[0], args, out, where);
        } else {
            read_sessions(from, v, slots, args, out, where);
        }
    } catch (const std::exception &e) {
        out = {};
        why = where + e.what();
        return false;
    }
    return true;
}

} // namespace fcp::bench::reader
