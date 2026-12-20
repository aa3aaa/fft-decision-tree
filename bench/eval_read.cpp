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

// An attempt of the set on record, and what reading it gave.
struct on_record {
    const le::attempt *of = nullptr;
    bool session = false;
    attempt read;
    std::string no; // why it could not be read
};

std::string in_one_line(std::string s)
{
    std::replace_if(s.begin(), s.end(), [](char c) { return c == '\t' || c == '\n'; }, ' ');
    return s;
}

// attempts.tsv: every attempt of the set (§3 has each reported), with its counts for (b) and (c)
// and where its statistics are.
constexpr const char *kAttemptsHeader =
    "slot\tattempt\toutcome\tlengths\tcompleted\tmissing\tlogical_batches\tstill_flagged\t"
    "batches_not_run\tstatistics\twhy";

std::string attempts_line(const on_record &x, const std::string &statistics)
{
    std::string s = slot::name_of(x.of->result.slot) + "\t" + std::to_string(x.of->result.attempt) +
                    "\t" + launch::name_of(x.of->result.what);
    if (x.no.empty()) {
        const slot::void_check &v = x.read.verdict;
        for (const std::size_t k :
             {static_cast<std::size_t>(v.lengths), completed(x.read).size(),
              static_cast<std::size_t>(v.missing), static_cast<std::size_t>(v.logical_batches),
              static_cast<std::size_t>(v.still_flagged), static_cast<std::size_t>(v.not_run)}) {
            s += "\t" + std::to_string(k);
        }
    } else {
        s += "\tNA\tNA\tNA\tNA\tNA\tNA";
    }
    const std::string &why = x.of->result.why;
    return s + "\t" + in_one_line(statistics) + "\t" + (why.empty() ? "-" : in_one_line(why)) +
           "\n";
}

// Every attempt of the set's slots, in the order of the slots and then of their numbers, each held
// to its ledger and to the tags' files. A session that does not read back stops the command; a void
// or stopped attempt that does not is reported so.
std::vector<on_record> read_attempts(const le::sources &from, const le::view &v,
                                     const std::vector<slot_id> &slots,
                                     const std::vector<slot::list_row> &rows,
                                     const std::string &list_sha, const std::string &accuracy_sha,
                                     const std::string &theta_sha, std::string &where)
{
    std::vector<on_record> out;
    for (const slot_id s : slots) {
        for (const le::attempt &a : v.w.attempts) {
            if (a.result.slot != s) {
                continue;
            }
            on_record x;
            x.of = &a;
            x.session = a.result.what == launch::outcome::valid;
            where = who(a) + ": ";
            try {
                const file_source f = files_at(from.git, a);
                same_sha(f, "accuracy_sha256", accuracy_sha);
                if (!theta_sha.empty()) {
                    same_sha(f, "b2_1_sha256", theta_sha);
                }
                check_binary(v, s, f);
                x.read = read_attempt(f, rows, list_sha, reading::eval);
            } catch (const std::invalid_argument &e) {
                if (x.session) {
                    throw;
                }
                x.no = e.what();
            }
            where.clear();
            out.push_back(std::move(x));
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const on_record &a, const on_record &b) {
        return std::pair(a.of->result.slot, a.of->result.attempt) <
               std::pair(b.of->result.slot, b.of->result.attempt);
    });
    return out;
}

void read_sessions(const le::sources &from, const le::view &v, const std::vector<slot_id> &slots,
                   const std::vector<le::slot_arg> &args, eval_reading &out, std::string &where)
{
    const bool gate = slot::is_gate(slots[0]);
    const std::string accuracy = input(from.git, v.w, slots[0], args, "--accuracy");
    const std::string theta = gate ? "" : input(from.git, v.w, slots[0], args, "--b2_1");
    const std::string list = input(from.git, v.w, slots[0], args, "--list");
    for (const slot_id s : slots) {
        if (input(from.git, v.w, s, args, "--list") != list) {
            refuse(slot::name_of(s) + "'s plan list is not " + slot::name_of(slots[0]) + "'s");
        }
    }
    std::istringstream in(list);
    const std::vector<slot::list_row> rows = slot::read_list(in);
    if (const std::string no = le::choices_refusal(from.git, v.w, args, slots[0], rows);
        !no.empty()) {
        refuse(no);
    }
    const std::vector<on_record> all = read_attempts(
        from, v, slots, rows, sha_of(list), sha_of(accuracy), gate ? "" : sha_of(theta), where);

    std::array<const attempt *, 3> sessions{};
    for (const on_record &x : all) {
        if (x.session) {
            const auto k = std::find(slots.begin(), slots.end(), x.of->result.slot);
            sessions.at(static_cast<std::size_t>(k - slots.begin())) = &x.read;
        }
        if (!x.no.empty()) {
            out.said.push_back(who(*x.of) + ": " + launch::name_of(x.of->result.what) +
                               ", and it could not be read: " + x.no);
            continue;
        }
        const slot::void_check &c = x.read.verdict;
        const std::string no = written_refusal(x.read);
        out.said.push_back(who(*x.of) + ": " + launch::name_of(x.of->result.what) +
                           ", its files are what its " + std::to_string(x.read.ledger_lines) +
                           " ledger lines give; lengths completed " +
                           std::to_string(completed(x.read).size()) + " of " +
                           std::to_string(c.lengths) + ", missing " + std::to_string(c.missing) +
                           "; as written, " + (no.empty() ? "(b) and (c) do not hold" : no));
    }
    bool whole_set = true;
    for (std::size_t k = 0; k < slots.size(); ++k) {
        if (sessions.at(k) == nullptr) {
            whole_set = false;
            out.said.push_back(slot::name_of(slots[k]) +
                               " ended without a session: " + le::state_of(slots[k], v.w).why +
                               (gate
                                    ? ". The gate does not pass"
                                    : ". Every outcome that needs it is reported as not computed") +
                               " (docs/prereg.md section 3, Attempts)");
        }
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
        std::istringstream t(theta);
        th = planner::model::parse_theta(t);
    }
    if (whole_set) {
        out.tables =
            tables_of({*sessions[0], *sessions[1], *sessions[2]}, rows, th ? &*th : nullptr, &file);
    }

    // The attempts that are no session, and the sessions of a set that has no tables of its own.
    std::string table = std::string(kAttemptsHeader) + "\n", plans;
    if (!gate) {
        plans =
            whole_set ? out.tables.at("plans.tsv") : plans_table(rows, *th, 4096, file.no_choices);
    }
    for (const on_record &x : all) {
        if (!x.no.empty()) {
            table += attempts_line(x, "not read: " + x.no);
        } else if (x.session && whole_set) {
            table += attempts_line(x, "the set's");
        } else if (completed(x.read).empty()) {
            table += attempts_line(x, "none: it completed no length");
        } else {
            std::string with;
            for (std::size_t k = 0; k < slots.size(); ++k) {
                const bool own = slots[k] == x.read.slot || sessions.at(k) == nullptr;
                const attempt &a = own ? x.read : *sessions.at(k);
                with += (with.empty() ? "" : " ") + slot::name_of(a.slot) + "-" +
                        std::to_string(a.number);
            }
            table += attempts_line(x, with);
            for (auto &[name, text] : beside_tables(x.read, sessions, rows, plans, file)) {
                out.tables[who(*x.of) + "." + name] = std::move(text);
            }
        }
    }
    out.tables["attempts.tsv"] = table;
}

void read_parts(const le::sources &from, const le::view &v, slot_id s,
                const std::vector<le::slot_arg> &args, eval_reading &out, std::string &where)
{
    const std::string accuracy = sha_of(input(from.git, v.w, s, args, "--accuracy"));
    std::vector<part> parts;
    std::string table = "n\tattempt\twhy\n", tries = "n\tattempt\toutcome\twhy\n";
    const std::vector<std::uint64_t> &lengths = s == slot_id::e0 ? v.w.test_a : v.w.test_b;
    for (const std::uint64_t n : lengths) {
        const le::attempt *session = nullptr;
        std::string why = "no attempt";
        for (const le::attempt &a : v.w.attempts) {
            if (a.result.slot != s || a.result.n != n) {
                continue;
            }
            tries += std::to_string(n) + "\t" + std::to_string(a.result.attempt) + "\t" +
                     launch::name_of(a.result.what) + "\t" +
                     (a.result.why.empty() ? "-" : in_one_line(a.result.why)) + "\n";
            if (session != nullptr) {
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
    out.tables["attempts.tsv"] = tries;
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
