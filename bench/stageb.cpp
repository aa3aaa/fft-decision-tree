// fcp_stageb's logic (bench/stageb.hpp, docs/stage-b.md).
#include "stageb.hpp"

#include "clockdiag.hpp"
#include "random_plans.hpp"
#include "rng.hpp"

#include "fcp/planner/compose.hpp"
#include "fcp/planner/tree.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace fcp::bench::stageb {

namespace {

using clockdiag::fmt;
using micro::kNaN;

const std::string kNA = "NA";
constexpr const char *kNoVerdict = "# Stage B has no pass or fail";

std::string num(std::uint64_t v)
{
    return v == 0 ? kNA : std::to_string(v);
}

std::string real(double v, int decimals)
{
    return std::isnan(v) ? kNA : fmt(v, decimals);
}

std::vector<std::string> split_tabs(const std::string &line)
{
    std::vector<std::string> out;
    std::string f;
    std::istringstream ss(line);
    while (std::getline(ss, f, '\t')) {
        out.push_back(f);
    }
    if (!line.empty() && line.back() == '\t') {
        out.emplace_back();
    }
    return out;
}

bool id_ok(const std::string &id)
{
    if (id.empty() || id.size() > 40 || id == "sentinel" || id == micro::kRoundId) {
        return false;
    }
    return std::all_of(id.begin(), id.end(), [](char c) {
        return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
               c == '_' || c == '.' || c == '-';
    });
}

// The size band of docs/prereg.md §1, a length below 8 in the first and one above 2^20 in the last.
int band_of(std::uint64_t n)
{
    if (n < (std::uint64_t{1} << 8)) {
        return 0;
    }
    if (n < (std::uint64_t{1} << 12)) {
        return 1;
    }
    return n < (std::uint64_t{1} << 16) ? 2 : 3;
}

constexpr std::array<const char *, 4> kBandNames{"[8,2^8)", "[2^8,2^12)", "[2^12,2^16)",
                                                 "[2^16,2^20]"};

} // namespace

// ---- The plan list ------------------------------------------------------------------------------

std::vector<plan_spec> read_plans(std::istream &in)
{
    const std::vector<std::string> header{"n", "id", "tree"};
    std::vector<plan_spec> out;
    std::string line;
    std::size_t number = 0;
    bool seen_header = false;
    while (std::getline(in, line)) {
        ++number;
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const std::string at = "plan list line " + std::to_string(number) + ": ";
        const std::vector<std::string> f = split_tabs(line);
        if (!seen_header) {
            if (f != header) {
                throw std::invalid_argument(at + "not the header \"n id tree\"");
            }
            seen_header = true;
            continue;
        }
        if (f.size() != 3 || f[0].empty() || f[0].size() > 9 ||
            f[0].find_first_not_of("0123456789") != std::string::npos || f[2].empty()) {
            throw std::invalid_argument(at + "not \"n id tree\"");
        }
        if (!id_ok(f[1])) {
            throw std::invalid_argument(at + "the id \"" + f[1] +
                                        "\" is not 1 to 40 of [A-Za-z0-9_.-], or is reserved");
        }
        out.push_back({std::stoull(f[0]), f[1], f[2], -1});
    }
    if (!seen_header) {
        throw std::invalid_argument("plan list: no header");
    }
    std::set<std::uint64_t> lengths;
    for (const plan_spec &p : out) {
        lengths.insert(p.n);
    }
    for (plan_spec &p : out) {
        p.group = static_cast<int>(std::distance(lengths.begin(), lengths.find(p.n)));
    }
    return out;
}

bool is_vdsp(const plan_spec &p)
{
    return p.tree.rfind("vdsp:", 0) == 0;
}

vdsp::entry vdsp_entry_of(const plan_spec &p)
{
    if (p.tree == "vdsp:dft") {
        return vdsp::entry::dft;
    }
    if (p.tree == "vdsp:fft") {
        return vdsp::entry::fft;
    }
    throw std::invalid_argument("\"" + p.tree + "\" is not vdsp:dft or vdsp:fft");
}

bool is_bounds(const plan_spec &p)
{
    return p.tree.rfind("bounds:", 0) == 0;
}

bounds_line bounds_line_of(const plan_spec &p)
{
    const std::size_t space = p.tree.find(' ');
    if (is_bounds(p) && space != std::string::npos) {
        if (const auto w = bounds::work_named(std::string_view(p.tree).substr(7, space - 7))) {
            return {*w, {p.n, p.id, p.tree.substr(space + 1), p.group}};
        }
    }
    throw std::invalid_argument("\"" + p.tree.substr(0, space) +
                                "\" is not bounds:run, bounds:run-checked, bounds:load or "
                                "bounds:load-checked before a tree");
}

format::plan plan_of(const plan_spec &p)
{
    if (is_vdsp(p)) {
        throw std::invalid_argument(p.id + " is vDSP's " + p.tree.substr(5) +
                                    " entry point, which has no plan");
    }
    if (is_bounds(p)) {
        throw std::invalid_argument(p.id + " is one side of the bounds checks' cost, not a plan");
    }
    const planner::tree t = planner::from_text(p.tree);
    if (t.n != p.n) {
        throw std::invalid_argument("the tree of " + p.id + " has length " + std::to_string(t.n) +
                                    ", not " + std::to_string(p.n));
    }
    return planner::lower(t, false, false);
}

std::vector<std::vector<std::size_t>> groups_of(const std::vector<plan_spec> &plans)
{
    std::vector<std::vector<std::size_t>> out;
    for (std::size_t i = 0; i < plans.size(); ++i) {
        const int g = plans[i].group;
        if (g < 0) {
            continue;
        }
        if (static_cast<std::size_t>(g) >= out.size()) {
            out.resize(static_cast<std::size_t>(g) + 1);
        }
        out[static_cast<std::size_t>(g)].push_back(i);
    }
    return out;
}

std::string check_plans(const length_table &t, const std::vector<plan_spec> &plans)
{
    if (!t.ok()) {
        return "the lengths table does not parse";
    }
    if (plans.empty()) {
        return "the plan list is empty";
    }
    const std::vector<std::vector<std::size_t>> groups = groups_of(plans);
    std::size_t grouped = 0;
    for (const std::vector<std::size_t> &g : groups) {
        if (g.empty()) {
            return "a group with no plan (the groups are not those read_plans sets)";
        }
        grouped += g.size();
        const std::uint64_t n = plans[g[0]].n;
        if (t.of(n) != split::train) {
            return "n = " + std::to_string(n) + " is not a train length";
        }
        if (g.size() > kGroupMax) {
            return "n = " + std::to_string(n) + " has " + std::to_string(g.size()) +
                   " plans, more than " + std::to_string(kGroupMax);
        }
        std::set<std::string> ids;
        // By a hash of their bytes, and in full when two hashes match, so that at most two plans'
        // bytes are held at once: a random plan's can be 450 MB (docs/planners/random-plans.md).
        planner::sample::plan_set blobs;
        std::map<std::string, std::string> entries;
        for (const std::size_t i : g) {
            const plan_spec &p = plans[i];
            if (p.n != n) {
                return "a group holds two lengths (the groups are not those read_plans sets)";
            }
            if (!ids.insert(p.id).second) {
                return "n = " + std::to_string(n) + " lists the id " + p.id + " twice";
            }
            if (is_vdsp(p)) {
                vdsp::entry e{};
                try {
                    e = vdsp_entry_of(p);
                } catch (const std::exception &ex) {
                    return "n = " + std::to_string(n) + ", " + p.id + ": " + ex.what();
                }
                if (!vdsp::accepts(n, e)) {
                    return "n = " + std::to_string(n) + ", " + p.id + ": vDSP's " +
                           std::string(vdsp::name(e)) + " entry point does not take this length";
                }
                const auto [it, fresh] = entries.emplace(p.tree, p.id);
                if (!fresh) {
                    return "n = " + std::to_string(n) + ": " + p.id +
                           " is the same entry point as " + it->second;
                }
                continue;
            }
            if (is_bounds(p)) {
                try {
                    plan_of(bounds_line_of(p).plan); // its tree is one of n, and lowers
                } catch (const std::exception &ex) {
                    return "n = " + std::to_string(n) + ", " + p.id + ": " + ex.what();
                }
                const auto [it, fresh] = entries.emplace(p.tree, p.id);
                if (!fresh) {
                    return "n = " + std::to_string(n) + ": " + p.id + " is the same line as " +
                           it->second;
                }
                continue;
            }
            planner::tree tree;
            std::uint64_t hash = 0;
            try {
                // plan_of checks the tree's length; the plan and its bytes go at the semicolon.
                hash = planner::sample::fnv1a(format::serialize(plan_of(p)));
                tree = planner::from_text(p.tree);
            } catch (const std::exception &e) {
                return "n = " + std::to_string(n) + ", " + p.id + ": " + e.what();
            }
            if (const std::string *earlier = blobs.find(tree, hash); earlier != nullptr) {
                return "n = " + std::to_string(n) + ": " + p.id + " has the same plan bytes as " +
                       *earlier;
            }
            blobs.add(tree, hash, p.id);
        }
    }
    if (grouped != plans.size()) {
        return "a plan without a group";
    }
    return "";
}

std::vector<plan_spec> smoke_plans(const std::vector<plan_spec> &plans)
{
    std::vector<plan_spec> out;
    std::set<std::uint64_t> seen;
    for (const plan_spec &p : plans) {
        if (seen.insert(p.n).second) {
            out.push_back(p);
        }
    }
    return out;
}

// ---- Rows ---------------------------------------------------------------------------------------

std::string cell_row::header()
{
    return "n\tid\tgroup\tm\tT_ns\tcycles\tinstructions\tstatus\ttree";
}

std::string cell_row::format() const
{
    const char *status = !timed ? "not_run" : missing ? "missing" : "timed";
    return std::to_string(spec.n) + "\t" + spec.id + "\t" + std::to_string(spec.group) + "\t" +
           num(m) + "\t" + real(T, 3) + "\t" + real(cycles, 3) + "\t" + real(instructions, 3) +
           "\t" + status + "\t" + spec.tree;
}

cell_row measured_row(const plan_spec &s, const cell &c, const std::vector<ledger_row> &rows)
{
    cell_row r;
    r.spec = s;
    r.timed = true;
    r.m = c.m;
    r.missing = c.missing;
    if (!c.missing) {
        r.T = c.T;
        const micro::per_unit pu = micro::unit_costs(rows, s.id, 1.0);
        r.cycles = pu.cycles;
        r.instructions = pu.instructions;
    }
    return r;
}

bool incomplete(const std::vector<cell_row> &rows, std::size_t plans)
{
    std::size_t present = 0;
    for (const cell_row &r : rows) {
        present += r.timed && !r.missing ? 1 : 0;
    }
    return static_cast<double>(plans - std::min(present, plans)) >
           kIncompleteShare * static_cast<double>(plans);
}

std::vector<cell_line> parse_cells(std::istream &in)
{
    const std::string header = cell_row::header();
    const std::size_t columns = split_tabs(header).size();
    std::string line;
    if (!std::getline(in, line) || line != header) {
        throw std::invalid_argument(
            "cells.tsv: the first line is not the header fcp_stageb writes");
    }
    std::vector<cell_line> out;
    while (std::getline(in, line) && !in.eof()) { // eof: a last line without its newline
        const std::vector<std::string> f = split_tabs(line);
        if (f.size() != columns) {
            throw std::invalid_argument("cells.tsv: a row has " + std::to_string(f.size()) +
                                        " columns, not " + std::to_string(columns));
        }
        if (f[0].empty() || f[0].size() > 9 ||
            f[0].find_first_not_of("0123456789") != std::string::npos) {
            throw std::invalid_argument("cells.tsv: a row's n is " + f[0]);
        }
        // n, id, group, m, T_ns, cycles, instructions, status, tree.
        out.push_back({std::stoull(f[0]), f[1], f[4], f[7], f[8]});
    }
    return out;
}

std::string summary_header()
{
    return "band\tlengths\tplans\tmissing";
}

std::vector<std::string> summary_lines(const std::vector<plan_spec> &plans,
                                       const std::vector<cell_row> &rows, int still_flagged,
                                       int logical_batches)
{
    std::array<std::set<std::uint64_t>, 4> lengths;
    std::array<std::size_t, 4> count{}, present{};
    for (const plan_spec &p : plans) {
        const auto b = static_cast<std::size_t>(band_of(p.n));
        lengths[b].insert(p.n);
        ++count[b];
    }
    for (const cell_row &r : rows) {
        if (r.timed && !r.missing) {
            ++present[static_cast<std::size_t>(band_of(r.spec.n))];
        }
    }
    std::vector<std::string> out;
    for (std::size_t b = 0; b < 4; ++b) {
        out.push_back(std::string(kBandNames[b]) + "\t" + std::to_string(lengths[b].size()) + "\t" +
                      std::to_string(count[b]) + "\t" +
                      std::to_string(count[b] - std::min(present[b], count[b])));
    }
    out.push_back("# logical batches still flagged after their re-runs\t" +
                  std::to_string(still_flagged) + "\tof\t" + std::to_string(logical_batches));
    out.push_back(std::string("# incomplete\t") + (incomplete(rows, plans.size()) ? "1" : "0"));
    out.emplace_back(kNoVerdict);
    return out;
}

// ---- A run in parts -----------------------------------------------------------------------------

namespace {

// config.tsv's lines that are a part's own: the rest are the run's.
bool of_the_part(const std::string &key)
{
    static const std::set<std::string> own{
        // the head
        "plan_list", "seed", "max_load15", "part", "continues", "lengths_before", "started_utc",
        // the tail
        "group_order", "sentinel_m", "sentinel_ns", "reference_frequency_hz", "lengths_retried",
        "quiet_waits", "quiet_wait_s", "ended_utc", "wall_s", "exit"};
    return own.count(key) != 0 || key.rfind("preflight.", 0) == 0;
}

std::string value_of(const aa::key_values &kv, const std::string &key)
{
    for (const auto &[k, v] : kv) {
        if (k == key) {
            return v;
        }
    }
    return "";
}

// Why b's lines are not those of the run that a's are of, or "".
std::string other_run(const aa::key_values &a, const aa::key_values &b)
{
    for (const auto &[key, v] : a) {
        if (!of_the_part(key) && value_of(b, key) != v) {
            return key + " is " + value_of(b, key) + ", not " + v;
        }
    }
    return "";
}

// The lines of a file after its header, split at tabs; a last line without its newline is dropped.
std::vector<std::vector<std::string>> rows_of(std::istream &in, const std::string &file,
                                              const std::string &header)
{
    std::string line;
    if (!std::getline(in, line) || line != header) {
        throw std::invalid_argument(file + ": the first line is not the header fcp_stageb writes");
    }
    const std::size_t columns = split_tabs(header).size();
    std::vector<std::vector<std::string>> out;
    while (std::getline(in, line) && !in.eof()) {
        out.push_back(split_tabs(line));
        if (out.back().size() != columns) {
            throw std::invalid_argument(file + ": a row has " + std::to_string(out.back().size()) +
                                        " columns, not " + std::to_string(columns));
        }
    }
    return out;
}

} // namespace

earlier_part parse_part(const std::string &dir, std::istream &config, std::istream &cells,
                        std::istream &tries)
{
    earlier_part p;
    p.dir = dir;
    for (const std::vector<std::string> &f : rows_of(config, "config.tsv", "key\tvalue")) {
        p.config.emplace_back(f[0], f[1]);
    }
    p.cells = parse_cells(cells);
    for (const std::vector<std::string> &f : rows_of(tries, "tries.tsv", try_row::header())) {
        if (f[2].empty() || f[2].size() > 9 ||
            f[2].find_first_not_of("0123456789") != std::string::npos) {
            throw std::invalid_argument("tries.tsv: a row's n is " + f[2]);
        }
        p.tried.insert(std::stoull(f[2])); // pos, group, n, ...
    }
    return p;
}

std::string same_run(const std::vector<earlier_part> &parts)
{
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const earlier_part &p = parts[i];
        if (value_of(p.config, "tool") != "fcp_stageb" || value_of(p.config, "mode") != "full") {
            return p.dir + " is not a full run of fcp_stageb";
        }
        const std::string part = value_of(p.config, "part");
        if ((part.empty() ? "1" : part) != std::to_string(i + 1)) {
            return p.dir + " is part " + (part.empty() ? "1" : part) + ", not part " +
                   std::to_string(i + 1) + ": every part is named, in order";
        }
        if (const std::string why = other_run(parts[0].config, p.config); !why.empty()) {
            return p.dir + " is not of the same run as " + parts[0].dir + ": its " + why;
        }
    }
    return "";
}

std::vector<cell_line> finished_cells(const std::vector<earlier_part> &parts)
{
    std::vector<cell_line> out;
    std::map<std::uint64_t, std::size_t> from; // the part that finished a length
    for (std::size_t i = 0; i < parts.size(); ++i) {
        for (const cell_line &c : parts[i].cells) {
            if (parts[i].tried.count(c.n) == 0) {
                continue;
            }
            if (const auto f = from.emplace(c.n, i).first; f->second != i) {
                throw std::invalid_argument("n = " + std::to_string(c.n) + " is finished in " +
                                            parts[f->second].dir + " and in " + parts[i].dir);
            }
            out.push_back(c);
        }
    }
    return out;
}

// ---- The driver ---------------------------------------------------------------------------------

namespace {

// What the parts before leave to time: their finished cells as rows of this list's plans, and the
// groups left. Returns "", or why this part cannot carry the run on.
std::string carry_on(const options &o, const std::vector<plan_spec> &plans,
                     const std::vector<earlier_part> &before, const micro::host_facts &host,
                     std::vector<cell_row> &done, std::vector<int> &left)
{
    if (o.smoke || before.size() != o.continues.size() || before.size() >= kMaxParts) {
        return "--continue takes the parts of a full run, at most " + std::to_string(kMaxParts - 1);
    }
    if (const std::string why = same_run(before); !why.empty()) {
        return why;
    }
    if (const std::string why = other_run(config_head(o, plans, {}, host, ""), before[0].config);
        !why.empty()) {
        return before[0].dir + " is not of this run: its " + why;
    }
    std::map<std::pair<std::uint64_t, std::string>, const plan_spec *> of;
    for (const plan_spec &p : plans) {
        of[{p.n, p.id}] = &p;
    }
    std::vector<cell_line> cells;
    try {
        cells = finished_cells(before);
    } catch (const std::invalid_argument &ex) {
        return ex.what();
    }
    std::map<int, std::size_t> have; // a group's cells
    std::set<std::pair<std::uint64_t, std::string>> seen;
    for (const cell_line &c : cells) {
        const std::string name = std::to_string(c.n) + " " + c.id;
        const auto it = of.find({c.n, c.id});
        if (it == of.end() || it->second->tree != c.tree) {
            return "the earlier parts timed " + name + ", which this plan list does not have";
        }
        if (!seen.insert({c.n, c.id}).second) {
            return "an earlier part has " + name + " twice";
        }
        cell_row r;
        r.spec = *it->second;
        r.timed = true;
        r.missing = c.status != "timed";
        done.push_back(r);
        ++have[r.spec.group];
    }
    const std::vector<std::vector<std::size_t>> groups = groups_of(plans);
    for (std::size_t g = 0; g < groups.size(); ++g) {
        const auto it = have.find(static_cast<int>(g));
        if (it == have.end()) {
            left.push_back(static_cast<int>(g));
        } else if (it->second != groups[g].size()) {
            return "an earlier part has " + std::to_string(it->second) + " of the " +
                   std::to_string(groups[g].size()) +
                   " plans of n = " + std::to_string(plans[groups[g][0]].n);
        }
    }
    return left.empty() ? "the earlier parts have finished every length" : "";
}

// A person asked the run to stop (hooks::stop_asked).
struct stop_request {};

} // namespace

command parse_args(const std::vector<std::string> &args, options &o)
{
    std::set<std::string> seen;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string &a = args[i];
        if (!seen.insert(a).second && a != "--continue") {
            return command::usage;
        }
        if (a == "--smoke") {
            o.smoke = true;
        } else if (i + 1 == args.size()) {
            return command::usage; // the options below take a value, and nothing else is known
        } else if (a == "--plans") {
            o.plans = args[++i];
        } else if (a == "--out") {
            o.out = args[++i];
        } else if (a == "--continue") {
            o.continues.push_back(args[++i]);
            if (o.continues.back().empty()) {
                return command::usage;
            }
        } else if (a == "--run") {
            const std::string &v = args[++i];
            if (v.size() != 1 || v[0] < '1' || v[0] > '0' + kMaxRunNumber) {
                return command::usage;
            }
            o.run = v[0] - '0';
        } else if (a == "--max-load15") {
            const std::string &v = args[++i];
            char *end = nullptr;
            o.max_load15 = std::strtod(v.c_str(), &end);
            if (v.empty() || *end != '\0' || !std::isfinite(o.max_load15) || o.max_load15 <= 0) {
                return command::usage;
            }
        } else {
            return command::usage;
        }
    }
    if (o.out.empty() || o.plans.empty() || (o.smoke && seen.size() != 3)) {
        return command::usage;
    }
    return command::run;
}

session_config session_of(const options &o)
{
    session_config cfg;
    cfg.rounds = o.smoke ? kSmokeRounds : kRounds;
    return cfg;
}

std::uint64_t seed_of(const options &o)
{
    return kDefaultSeed + static_cast<std::uint64_t>(o.run) - 1 + 256 * o.continues.size();
}

namespace {

// fcp_aa's values in force with this session's seed and rounds, less those only fcp_aa uses.
aa::key_values values_of(const options &o, std::size_t plans)
{
    aa::run_settings run;
    run.seed = seed_of(o);
    run.max_load15 = o.max_load15;
    run.lengths = plans;
    run.lengths_sha256 = std::string(builtin_lengths_sha256());
    aa::key_values out;
    for (auto &kv : aa::values_in_force(session_of(o), run)) {
        if (kv.first == "lengths") {
            out.emplace_back("plans", kv.second);
        } else if (kv.first != "bootstrap_seed" && kv.first != "bootstrap_reps" &&
                   kv.first != "bound" && kv.first.rfind("coverage_", 0) != 0) {
            out.push_back(std::move(kv));
        }
    }
    return out;
}

} // namespace

aa::key_values config_head(const options &o, const std::vector<plan_spec> &plans,
                           const std::vector<check> &checks, const micro::host_facts &host,
                           const std::string &home, std::size_t lengths_before)
{
    std::string continues;
    for (const std::string &dir : o.continues) {
        continues += (continues.empty() ? "" : ",") + clockdiag::redact_home(dir, home);
    }
    aa::key_values kv{{"tool", "fcp_stageb"},
                      {"stage", "Stage B, docs/plan.md section 3; docs/stage-b.md"},
                      {"pass_fail", "none"},
                      {"mode", o.smoke ? "smoke" : "full"},
                      {"run", std::to_string(o.run)},
                      {"part", std::to_string(o.continues.size() + 1)},
                      {"continues", continues.empty() ? "none" : continues},
                      {"lengths_before", std::to_string(lengths_before)},
                      {"plan_list", clockdiag::redact_home(o.plans, home)}};
    for (auto &v : values_of(o, plans.size())) {
        kv.push_back(std::move(v));
    }
    kv.emplace_back("lengths_timed", std::to_string(groups_of(plans).size()));
    kv.emplace_back("group_max", std::to_string(kGroupMax));
    kv.emplace_back("placement", "forward, out of place");
    kv.emplace_back("length_rule", "a train length of results/prereg/lengths.tsv");
    for (auto &v : retry_lines(o.smoke ? 1 : kLengthTries, session_of(o).th.max_host_load)) {
        kv.push_back(std::move(v));
    }
    for (const check &c : checks) {
        kv.emplace_back("preflight." + c.name,
                        clockdiag::redact_home((c.ok ? "ok " : "FAIL ") + c.detail, home));
    }
    kv.emplace_back("hw_model", host.hw_model);
    kv.emplace_back("cpu_brand", host.cpu_brand);
    kv.emplace_back("macos_version", host.macos_version);
    kv.emplace_back("macos_build", host.macos_build);
    kv.emplace_back("build_type", host.build_type);
    kv.emplace_back("native", host.native ? "1" : "0");
    kv.emplace_back("started_utc", host.started_utc);
    return kv;
}

aa::key_values config_tail(const run_data &d, const std::string &ended_utc, double wall_s, int exit)
{
    std::string order;
    for (int g : d.order) {
        order += (order.empty() ? "" : ",") + std::to_string(g);
    }
    return {{"group_order", order.empty() ? kNA : order},
            {"sentinel_m", std::to_string(d.sp.ref.sentinel_m)},
            {"sentinel_ns", fmt(d.sp.ref.sentinel_ns, 3)},
            {"reference_frequency_hz", fmt(d.sp.ref.frequency_hz, 0)},
            {"lengths_retried", std::to_string(d.retried)},
            {"quiet_waits", std::to_string(d.waits)},
            {"quiet_wait_s", fmt(d.wait_s, 3)},
            {"ended_utc", ended_utc},
            {"wall_s", fmt(wall_s, 3)},
            {"exit", std::to_string(exit)}};
}

int run_stageb(const length_table &t, const options &o, const std::vector<plan_spec> &plans,
               const std::string &home, std::uint64_t t_origin, const hooks &h, run_data &d,
               const std::vector<earlier_part> &before)
{
    auto say = [&](const std::string &s) {
        if (h.say) {
            h.say(clockdiag::redact_home(s, home));
        }
    };
    auto stop = [&](int exit, const std::string &why) {
        say("fcp_stageb: " + why);
        return exit;
    };
    auto us = [&](std::uint64_t x) {
        return x >= t_origin ? h.to_ns(x - t_origin) / 1e3 : -h.to_ns(t_origin - x) / 1e3;
    };
    auto read_battery = [&](const char *kind, int pos, std::uint64_t n) {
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
    };

    // The list, the run number, the build and the path, before anything else.
    if (const std::string why = check_plans(t, plans); !why.empty()) {
        return stop(2, "refusing to start: " + why);
    }
    const std::vector<std::vector<std::size_t>> groups = groups_of(plans);
    if (t.of(aa::kSentinelN) != split::train) {
        return stop(2, "refusing to start: the sentinel is not a train length");
    }
    if (o.run < 1 || o.run > kMaxRunNumber) {
        return stop(2, "refusing to start: the run number is not 1 to " +
                           std::to_string(kMaxRunNumber));
    }
    if (!o.smoke && !o.release_native) {
        return stop(2, "refusing to start: a full run needs a Release build with FCP_NATIVE on");
    }
    const clockdiag::run_mode mode =
        o.smoke ? clockdiag::run_mode::smoke : clockdiag::run_mode::full;
    std::string why;
    if (!clockdiag::out_dir_ok(mode, o.out, &why)) {
        return stop(2, "refusing --out " + o.out + ": " + why);
    }
    std::vector<int> left; // the groups this part times
    if (!before.empty() || !o.continues.empty()) {
        if (const std::string no = carry_on(o, plans, before, h.host(), d.before, left);
            !no.empty()) {
            return stop(2, "refusing to continue: " + no);
        }
    } else {
        for (std::size_t g = 0; g < groups.size(); ++g) {
            left.push_back(static_cast<int>(g));
        }
    }
    const std::string resolved = h.resolve ? h.resolve(o.out) : std::string();
    if (!resolved.empty() && !clockdiag::out_dir_ok(mode, resolved, &why)) {
        return stop(2, "refusing --out " + o.out + " (it resolves to " + resolved + "): " + why);
    }
    if (!h.files_absent(why)) {
        return stop(8, why + " (results are never overwritten); nothing created");
    }

    power_sample gate;
    const std::vector<check> checks = h.preflight(&gate);
    for (const check &c : checks) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "preflight %s %-22s ", c.ok ? "ok  " : "FAIL",
                      c.name.c_str());
        say(buf + c.detail);
    }
    if (!clockdiag::gate_ok(mode, checks)) {
        return stop(6, o.smoke ? "smoke needs the bench lock and no fuzz processes; nothing created"
                               : "preflight failed; nothing created");
    }
    if (!h.qos()) {
        return stop(6, "could not set QOS_CLASS_USER_INTERACTIVE; nothing created");
    }
    if (!h.create_files(why)) {
        return stop(8, why + "; nothing timed");
    }
    power_row gate_row; // read by the preflight, before the session has a clock: t_us is NA
    gate_row.kind = "gate";
    gate_row.p = gate;
    gate_row.threads = h.threads();
    d.power.push_back(gate_row);
    // A stop once the files exist: they say that no length was timed.
    auto stop_untimed = [&](int exit, const std::string &what) {
        d.summary.push_back({"# no length was timed: exit " + std::to_string(exit)});
        d.summary.push_back({kNoVerdict});
        h.flush(d);
        return stop(exit, what);
    };
    if (!h.config(config_head(o, plans, checks, h.host(), home, groups.size() - left.size()))) {
        return stop_untimed(3, "cannot write config.tsv; nothing timed");
    }
    say(aa::values_line(values_of(o, plans.size())));

    // fcp_aa's steps: the rng, the spin, the sentinel's preflight and the reference guard.
    const session_config cfg = session_of(o);
    ref::SplitMix64 rng(seed_of(o));
    h.env.spin(aa::kRefWarmS);
    candidate sentinel{"sentinel", h.sentinel(), 0};
    d.sp = run_sentinel_preflight(sentinel, rng, cfg, h.env, aa::kRefBatches);
    if (!d.sp.ok) {
        return stop_untimed(1, "a sentinel batch stayed flagged in the preflight");
    }
    const reference &base = d.sp.ref;
    say("sentinel m " + std::to_string(base.sentinel_m) + "  " + fmt(base.sentinel_ns, 1) +
        " ns/call  " + fmt(base.frequency_hz / 1e9, 3) + " GHz");
    if (!aa::ref_frequency_ok(base.frequency_hz)) {
        const std::string what = "the preflight's reference frequency, " +
                                 fmt(base.frequency_hz / 1e9, 4) +
                                 " GHz, is more than 1% from 4.415 GHz (deviation 4's guard)";
        if (!o.smoke) {
            return stop_untimed(5, what + "; no length timed");
        }
        say("fcp_stageb: smoke: " + what + "; a full run stops here, smoke runs on");
    }
    h.flush(d);

    if (!before.empty()) {
        say("part " + std::to_string(before.size() + 1) + " of run " + std::to_string(o.run) +
            ": " + std::to_string(left.size()) + " of " + std::to_string(groups.size()) +
            " lengths left");
    }
    d.order = left;
    shuffle(d.order, rng);
    auto stop_asked = [&] { return h.stop_asked && h.stop_asked(); };
    int pos = 0;
    int exit = 0;
    const int length_tries = o.smoke ? 1 : kLengthTries;
    double wait_left = kQuietWaitTotalS;
    for (int g : d.order) {
        const std::vector<std::size_t> &members = groups[static_cast<std::size_t>(g)];
        const std::uint64_t n = plans[members[0]].n;
        if (stop_asked()) {
            exit = kStoppedExit;
            break;
        }
        ++pos;
        quiet_wait w; // the wait before this try
        for (int attempt = 0;; ++attempt) {
            try_row tr;
            tr.pos = pos;
            tr.group = g;
            tr.n = n;
            tr.attempt = attempt;
            tr.wait_end = w.end;
            tr.wait_s = w.seconds;
            tr.windows = w.windows;
            tr.t_us = us(h.env.now());
            read_battery(attempt == 0 ? "length_start" : "length_retry", pos, n);
            if (attempt > 0) {
                h.env.spin(kRetryWarmS);
            }
            if (h.group_begin) {
                h.group_begin(g);
            }
            auto end_group = [&] {
                if (h.group_end) {
                    h.group_end(g);
                }
            };
            std::vector<ledger_row> rows;
            length_result r;
            try {
                std::vector<candidate> cands;
                for (std::size_t i : members) {
                    cands.push_back({plans[i].id, h.make_factory(plans[i]), 0});
                }
                r = run_length(
                    n, cands, sentinel, base, cfg, rng,
                    [&](const ledger_row &row) {
                        ledger_row out = row;
                        out.n = row.id == "sentinel"        ? aa::kSentinelN
                                : row.id == micro::kRoundId ? 0
                                                            : n;
                        rows.push_back(out);
                        d.ledger.push_back({g, out, us(h.env.now())});
                        if (stop_asked()) {
                            throw stop_request{};
                        }
                    },
                    h.env);
            } catch (const stop_request &) {
                end_group();
                tr.stopped = true;
                d.tries.push_back(tr);
                exit = kStoppedExit;
                h.flush(d);
                break;
            } catch (const std::exception &ex) {
                // A blob that could not be written or read back: the run stops here, with what the
                // ledger holds so far.
                end_group();
                say("fcp_stageb: n = " + std::to_string(n) + ": " + ex.what());
                tr.stopped = true;
                d.tries.push_back(tr);
                exit = 3;
                h.flush(d);
                break;
            }
            end_group();
            d.logical_batches += r.logical_batches;
            d.still_flagged += r.flagged_after_reruns + r.sentinel_flagged_after_reruns;
            tr.lost = r.all_missing;
            d.tries.push_back(tr);
            const std::string head = std::to_string(pos) + "/" + std::to_string(d.order.size()) +
                                     " n " + std::to_string(n) +
                                     (attempt > 0 ? " try " + std::to_string(attempt + 1) : "");
            if (r.all_missing && attempt + 1 < length_tries && wait_left >= kQuietWindowS) {
                // Lost whole: its cells are not kept, and it is timed again after a wait.
                say(head + "  lost whole (round flags)  batch re-runs " +
                    std::to_string(r.batch_reruns) + "  round re-runs " +
                    std::to_string(r.round_reruns) + "; waiting for a quiet Mac");
                h.flush(d);
                try {
                    w = wait_quiet(h.env, h.sleep, h.to_ns, std::min(kQuietWaitMaxS, wait_left),
                                   cfg.th.max_host_load, [&](const quiet_window &) {
                                       if (stop_asked()) {
                                           throw stop_request{};
                                       }
                                   });
                } catch (const stop_request &) {
                    exit = kStoppedExit;
                    break;
                }
                wait_left -= w.seconds;
                d.retried += attempt == 0 ? 1 : 0;
                ++d.waits;
                d.wait_s += w.seconds;
                say(head + "  waited " + fmt(w.seconds, 0) + " s, " + std::to_string(w.windows) +
                    " windows: " + w.end);
                continue;
            }
            int missing = 0;
            for (std::size_t k = 0; k < members.size(); ++k) {
                cell_row row = measured_row(plans[members[k]], r.cells[k], rows);
                missing += row.missing ? 1 : 0;
                d.cells.push_back(std::move(row));
            }
            say(head + "  plans " + std::to_string(members.size()) + "  missing " +
                std::to_string(missing) + "  batch re-runs " + std::to_string(r.batch_reruns) +
                "  round re-runs " + std::to_string(r.round_reruns));
            h.flush(d);
            break;
        }
        if (exit != 0) {
            break;
        }
    }

    read_battery("final", 0, 0);
    // The run so far: the earlier parts' lengths and this part's.
    std::vector<cell_row> all = d.before;
    all.insert(all.end(), d.cells.begin(), d.cells.end());
    if (exit != 0) {
        d.summary.push_back({"# stopped before every length ran: exit " + std::to_string(exit)});
    }
    if (!before.empty()) {
        d.summary.push_back({"# part " + std::to_string(before.size() + 1) +
                             ": the bands count every part so far; the batches are this part's"});
    }
    for (const std::string &line : summary_lines(plans, all, d.still_flagged, d.logical_batches)) {
        d.summary.push_back({line});
    }
    h.flush(d);
    const std::vector<power_row> reads(d.power.begin() + 1, d.power.end());
    for (const std::string &line : battery_report_lines(summarise_battery(gate, reads))) {
        say(line);
    }
    std::size_t present = 0;
    for (const cell_row &row : all) {
        present += row.timed && !row.missing ? 1 : 0;
    }
    if (exit == kStoppedExit) {
        std::set<int> finished;
        for (const cell_row &row : all) {
            finished.insert(row.spec.group);
        }
        say("fcp_stageb: stopped as asked; " + std::to_string(finished.size()) + " of " +
            std::to_string(groups.size()) + " lengths are finished; --continue times the rest");
    }
    say("Stage B, no pass or fail: " + std::to_string(present) + " of " +
        std::to_string(plans.size()) + " plans present; incomplete " +
        (incomplete(all, plans.size()) ? "1" : "0"));
    return exit;
}

} // namespace fcp::bench::stageb
