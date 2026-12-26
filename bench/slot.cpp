// fcp_slot's logic (bench/slot.hpp, docs/slot.md).
#include "slot.hpp"

#include "clockdiag.hpp"
#include "digest.hpp"
#include "vdsp.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/tree.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace fcp::bench::slot {

namespace {

using clockdiag::fmt;
using micro::kNaN;

const std::string kNA = "NA";

constexpr std::array<std::string_view, 12> kPlannerRoles{"b0",      "b1",      "b1prime", "b1fit_1",
                                                         "b1fit_2", "b1fit_3", "b2_1",    "b2_2",
                                                         "b2_3",    "b2minus", "b3m",     "b4"};
constexpr std::array<std::string_view, 6> kGateRoles{"b1fit_1", "b1fit_2", "b1fit_3",
                                                     "b2_1",    "b2_2",    "b2_3"};
// The null control's (docs/prereg.md §5): copy_f is b2_f's plan again, in b1fit_f's place.
constexpr std::array<std::string_view, 3> kCopyRoles{"copy_1", "copy_2", "copy_3"};
constexpr std::array<std::string_view, 11> kSlotNames{"S1", "S2", "S3", "E1", "E2", "E3",
                                                      "T1", "T2", "T3", "E0", "T0"};

std::vector<std::string> split_tabs(const std::string &line)
{
    std::vector<std::string> f;
    std::size_t pos = 0;
    while (true) {
        const std::size_t tab = line.find('\t', pos);
        f.push_back(line.substr(pos, tab == std::string::npos ? std::string::npos : tab - pos));
        if (tab == std::string::npos) {
            return f;
        }
        pos = tab + 1;
    }
}

bool decimal(const std::string &s, std::size_t max_digits)
{
    return !s.empty() && s.size() <= max_digits &&
           s.find_first_not_of("0123456789") == std::string::npos;
}

bool sha_ok(const std::string &s)
{
    return s == "-" ||
           (s.size() == 64 && s.find_first_not_of("0123456789abcdef") == std::string::npos);
}

bool is_vdsp_row(const list_row &r)
{
    return r.role == kVdspKey;
}

std::string at(const list_row &r)
{
    return "n = " + std::to_string(r.n) + ", " + r.role;
}

} // namespace

// ---- Slots --------------------------------------------------------------------------------------

bool parse_slot(const std::string &s, slot_id &out)
{
    for (std::size_t i = 0; i < kSlotNames.size(); ++i) {
        if (s == kSlotNames[i]) {
            out = static_cast<slot_id>(i);
            return true;
        }
    }
    return false;
}

std::string name_of(slot_id s)
{
    return std::string(kSlotNames[static_cast<std::size_t>(s)]);
}

int build_of(slot_id s)
{
    return s == slot_id::s2 || s == slot_id::e2 || s == slot_id::t2 ? 2 : 1;
}

bool is_gate(slot_id s)
{
    return s == slot_id::s1 || s == slot_id::s2 || s == slot_id::s3;
}

bool is_part(slot_id s)
{
    return s == slot_id::e0 || s == slot_id::t0;
}

// ---- The plan list ------------------------------------------------------------------------------

bool role_ok(const std::string &role)
{
    if (role == kVdspKey || copy_role(role) ||
        std::find(kPlannerRoles.begin(), kPlannerRoles.end(), role) != kPlannerRoles.end()) {
        return true;
    }
    if (role.size() != 8 || role.rfind("audit_", 0) != 0 || !decimal(role.substr(6), 2)) {
        return false;
    }
    return std::stoul(role.substr(6)) < kAuditPlans;
}

bool gate_role(const std::string &role)
{
    return std::find(kGateRoles.begin(), kGateRoles.end(), role) != kGateRoles.end();
}

bool copy_role(const std::string &role)
{
    return std::find(kCopyRoles.begin(), kCopyRoles.end(), role) != kCopyRoles.end();
}

std::string played_role(const std::string &role)
{
    return copy_role(role) ? std::string("b1fit_") + role.back() : role;
}

bool is_null_control(const std::vector<list_row> &rows)
{
    return std::any_of(rows.begin(), rows.end(),
                       [](const list_row &r) { return copy_role(r.role); });
}

std::vector<list_row> read_list(std::istream &in)
{
    const std::vector<std::string> header{"n", "role", "tree", "sha256"};
    std::vector<list_row> out;
    std::string line;
    std::size_t number = 0;
    bool seen_header = false;
    while (std::getline(in, line)) {
        ++number;
        if (line.empty() || line[0] == '#') {
            continue;
        }
        const std::string where = "plan list line " + std::to_string(number) + ": ";
        const std::vector<std::string> f = split_tabs(line);
        if (!seen_header) {
            if (f != header) {
                throw std::invalid_argument(where + "not the header \"n role tree sha256\"");
            }
            seen_header = true;
            continue;
        }
        if (f.size() != 4 || !decimal(f[0], 9) || f[2].empty()) {
            throw std::invalid_argument(where + "not \"n role tree sha256\"");
        }
        if (!role_ok(f[1])) {
            throw std::invalid_argument(where + "the role \"" + f[1] + "\" is not a planner's, " +
                                        "audit_00 to audit_63, vdsp or copy_1 to copy_3");
        }
        if (!sha_ok(f[3])) {
            throw std::invalid_argument(where + "the SHA-256 is not 64 lowercase hex digits or -");
        }
        out.push_back({std::stoull(f[0]), f[1], f[2], f[3]});
    }
    if (!seen_header) {
        throw std::invalid_argument("plan list: no header");
    }
    return out;
}

std::vector<std::uint8_t> blob_of(const list_row &r)
{
    if (is_vdsp_row(r)) {
        throw std::invalid_argument(at(r) + " is vDSP's, which has no plan");
    }
    const planner::tree t = planner::from_text(r.tree);
    if (t.n != r.n) {
        throw std::invalid_argument("the tree of " + at(r) + " has length " + std::to_string(t.n));
    }
    return format::serialize(planner::lower(t, false, false));
}

namespace {

// "" when the null control's list has every copy of every length beside its b2_f, and nothing else.
// Each (n, role) is already known to be there once, at a train length.
std::string null_control_refusal(const std::vector<list_row> &rows)
{
    for (const auto &[n, of_n] : by_length(rows)) {
        std::map<std::string, std::string> sha; // by role
        for (const list_row &r : of_n) {
            sha[r.role] = r.sha256;
        }
        for (const std::string f : {"1", "2", "3"}) {
            const auto b2 = sha.find("b2_" + f), copy = sha.find("copy_" + f);
            if (b2 == sha.end() || copy == sha.end()) {
                return "n = " + std::to_string(n) + " has no " +
                       (b2 == sha.end() ? "b2_" : "copy_") + f +
                       ": the null control times b2_1..3 and a second copy of each";
            }
            if (b2->second != copy->second) {
                return "n = " + std::to_string(n) + ": copy_" + f + "'s plan is not b2_" + f + "'s";
            }
        }
    }
    return "";
}

// The roles an eval slot must time at n (check_list).
std::vector<std::string> full_roles(slot_id s, std::uint64_t n)
{
    std::vector<std::string> out{"b1fit_1", "b1fit_2", "b1fit_3", "b2_1", "b2_2", "b2_3"};
    if (is_gate(s)) {
        return out;
    }
    out.insert(out.end(), {"b0", "b1", "b1prime", "b2minus"});
    for (std::size_t k = 0; k < kAuditPlans; ++k) {
        out.push_back(std::string("audit_") + (k < 10 ? "0" : "") + std::to_string(k));
    }
    if (vdsp::accepts(n, vdsp::entry::dft) || vdsp::accepts(n, vdsp::entry::fft)) {
        out.emplace_back("vdsp");
    }
    return out;
}

} // namespace

std::string check_list(const length_table &t, slot_id s, mode m, const std::vector<list_row> &rows,
                       const drop_set &drops)
{
    if (!t.ok()) {
        return "the lengths table does not parse";
    }
    if (is_part(s)) {
        return name_of(s) + " plans B3m and B4 in parts, one length each: it takes --n, not a list";
    }
    if (rows.empty()) {
        return "the plan list is empty";
    }
    const bool eval = m == mode::eval;
    const split want = !eval ? split::train : name_of(s)[0] == 'T' ? split::test_b : split::test_a;
    const bool null_control = is_null_control(rows);
    if (null_control && (eval || s != slot_id::s1)) {
        return "copy_1..3 are the null control's, which is a rehearsal of S1";
    }
    const char *what = !eval                   ? "a train length (rehearsal mode)"
                       : want == split::test_b ? "a test-B length (eval mode)"
                                               : "a test-A length (eval mode)";
    drop_set seen;
    for (const list_row &r : rows) {
        if (t.of(r.n) != want) {
            return "n = " + std::to_string(r.n) + " is not " + what;
        }
        if (eval && drops.count({r.n, r.role}) != 0) {
            return at(r) + " is listed, but accuracy-model-v1.tsv leaves it out";
        }
        if (!seen.emplace(r.n, r.role).second) {
            return at(r) + " is listed twice";
        }
        if (null_control ? !copy_role(r.role) && r.role.rfind("b2_", 0) != 0
                         : is_gate(s) && !gate_role(r.role)) {
            return at(r) + ": " +
                   (null_control ? "the null control times b2_1..3 and copy_1..3 only"
                                 : name_of(s) + " times b1fit_1..3 and b2_1..3 only");
        }
        if (is_vdsp_row(r)) {
            if (r.sha256 != "-") {
                return at(r) + ": vDSP has no plan bytes, so its SHA-256 is -";
            }
            vdsp::entry e{};
            if (r.tree == "vdsp:dft") {
                e = vdsp::entry::dft;
            } else if (r.tree == "vdsp:fft") {
                e = vdsp::entry::fft;
            } else {
                return at(r) + ": \"" + r.tree + "\" is not vdsp:dft or vdsp:fft";
            }
            if (!vdsp::accepts(r.n, e)) {
                return at(r) + ": vDSP's " + std::string(vdsp::name(e)) +
                       " entry point does not take this length";
            }
            continue;
        }
        if (r.sha256 == "-") {
            return at(r) + ": a plan's line needs its blob's SHA-256";
        }
        std::string sha;
        try {
            sha = sha256_hex(blob_of(r)); // the blob goes at the semicolon
        } catch (const std::exception &e) {
            return at(r) + ": " + e.what();
        }
        if (sha != r.sha256) {
            return at(r) + ": its blob's SHA-256 is " + sha + ", not the listed " + r.sha256;
        }
    }
    if (!eval) {
        return null_control ? null_control_refusal(rows) : "";
    }
    // §3, Attempts: every length of the set, with the slot's full candidate set.
    for (std::uint64_t n = 1; n <= kMaxListedN; ++n) {
        if (t.of(n) != want) {
            continue;
        }
        for (const std::string &role : full_roles(s, n)) {
            if (seen.count({n, role}) == 0 && drops.count({n, role}) == 0) {
                return "n = " + std::to_string(n) + " has no " + role +
                       ": an eval slot times every length of its set with every candidate";
            }
        }
    }
    return "";
}

std::map<std::uint64_t, std::vector<list_row>> by_length(const std::vector<list_row> &rows)
{
    std::map<std::uint64_t, std::vector<list_row>> out;
    for (const list_row &r : rows) {
        out[r.n].push_back(r);
    }
    return out;
}

// ---- Candidates ---------------------------------------------------------------------------------

std::vector<candidate_spec> candidates_of(const std::vector<list_row> &rows_of_n)
{
    std::map<std::string, candidate_spec> by_key;
    const list_row *b2_1 = nullptr;
    for (const list_row &r : rows_of_n) {
        const std::string key = is_vdsp_row(r)      ? std::string(kVdspKey)
                                : copy_role(r.role) ? r.role
                                                    : r.sha256;
        candidate_spec &c = by_key[key];
        if (c.roles.empty()) {
            c.n = r.n;
            c.key = key;
            c.tree = r.tree;
            c.sha256 = r.sha256;
        }
        c.roles.push_back(r.role);
        if (r.role == "b2_1") {
            b2_1 = &r;
        }
    }
    std::vector<candidate_spec> out;
    out.reserve(by_key.size() + 1);
    for (auto &kv : by_key) {
        out.push_back(std::move(kv.second));
    }
    if (b2_1 != nullptr) {
        out.push_back({b2_1->n, kTwinKey, {}, b2_1->tree, b2_1->sha256});
    }
    return out;
}

// ---- Rows ---------------------------------------------------------------------------------------

std::string cell_row::header()
{
    return "n\tkey\troles\tm\tT_ns\trounds\tmissing";
}

std::string cell_row::format() const
{
    std::string roles;
    for (const std::string &r : spec.roles) {
        roles += (roles.empty() ? "" : ",") + r;
    }
    return std::to_string(spec.n) + "\t" + spec.key + "\t" + (roles.empty() ? "-" : roles) + "\t" +
           (m == 0 ? kNA : std::to_string(m)) + "\t" + (std::isnan(T) ? kNA : fmt(T, 3)) + "\t" +
           std::to_string(ns.size()) + "\t" + (missing ? "1" : "0");
}

cell_row measured_row(const candidate_spec &s, const cell &c)
{
    cell_row r;
    r.spec = s;
    r.m = c.m;
    r.ns = c.ns;
    r.missing = c.missing;
    if (!c.missing) {
        r.T = c.T;
    }
    return r;
}

std::string class_of(std::uint64_t n)
{
    static const std::map<std::uint64_t, std::string> classes = [] {
        std::map<std::uint64_t, std::string> out;
        std::istringstream in{std::string(builtin_lengths_text())};
        std::string line;
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#') {
                continue;
            }
            const std::vector<std::string> f = split_tabs(line);
            if (f.size() >= 2 && decimal(f[0], 9)) {
                out.emplace(std::stoull(f[0]), f[1]);
            }
        }
        return out;
    }();
    const auto it = classes.find(n);
    return it == classes.end() ? std::string() : it->second;
}

std::string times_header()
{
    std::string h = "n\tsession\tkey";
    for (int r = 1; r <= kRounds; ++r) {
        h += std::string(r < 10 ? "\tt0" : "\tt") + std::to_string(r);
    }
    return h;
}

std::string times_line(slot_id s, const cell_row &c)
{
    std::string line = std::to_string(c.spec.n) + "\t" + name_of(s) + "\t" + c.spec.key;
    const bool whole = !c.missing && c.ns.size() == static_cast<std::size_t>(kRounds);
    for (int r = 0; r < kRounds; ++r) {
        // %.17g reads back to the same double (analysis/table.hpp's g17).
        char buf[40];
        std::snprintf(buf, sizeof buf, "%.17g", whole ? c.ns[static_cast<std::size_t>(r)] : 0.0);
        line += "\t" + (whole ? std::string(buf) : kNA);
    }
    return line;
}

std::string gate_times_header()
{
    std::string h = "n\tclass\tsession";
    for (const std::string_view r : kGateRoles) {
        h += "\t" + std::string(r);
    }
    return h + "\t" + kTwinKey;
}

std::string gate_times_line(slot_id s, std::uint64_t n, const std::vector<cell_row> &cells_of_n)
{
    auto T_of = [&](const std::string &role) {
        for (const cell_row &c : cells_of_n) {
            const bool is =
                role == kTwinKey
                    ? c.spec.key == kTwinKey
                    : std::any_of(c.spec.roles.begin(), c.spec.roles.end(),
                                  [&](const std::string &r) { return played_role(r) == role; });
            if (is) {
                if (c.missing || std::isnan(c.T)) {
                    return kNA;
                }
                char buf[40];
                std::snprintf(buf, sizeof buf, "%.17g", c.T);
                return std::string(buf);
            }
        }
        return kNA;
    };
    std::string line = std::to_string(n) + "\t" + class_of(n) + "\t" + name_of(s);
    for (const std::string_view r : kGateRoles) {
        line += "\t" + T_of(std::string(r));
    }
    return line + "\t" + T_of(kTwinKey);
}

bool length_missing(slot_id s, const std::vector<cell_row> &cells_of_n)
{
    for (const cell_row &c : cells_of_n) {
        if (!c.missing) {
            continue;
        }
        if (c.spec.key == kTwinKey) {
            return true;
        }
        for (const std::string &r : c.spec.roles) {
            if (is_gate(s) ? gate_role(played_role(r)) : (r == "b1fit_1" || r == "b2_1")) {
                return true;
            }
        }
    }
    return false;
}

// ---- Void rules (b) and (c) ---------------------------------------------------------------------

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

void_check judge(slot_id s, const std::vector<cell_row> &cells, std::size_t lengths,
                 int logical_batches, int still_flagged, bool complete, bool smoke)
{
    void_check v;
    v.logical_batches = logical_batches;
    v.still_flagged = still_flagged;
    std::map<std::uint64_t, std::vector<cell_row>> by_n;
    for (const cell_row &c : cells) {
        by_n[c.spec.n].push_back(c);
    }
    v.lengths = static_cast<int>(lengths);
    for (const auto &[n, of_n] : by_n) {
        const auto b = static_cast<std::size_t>(band_of(n));
        ++v.band_lengths[b];
        if (length_missing(s, of_n)) {
            ++v.missing;
            ++v.band_missing[b];
        }
    }
    if (logical_batches > 0) {
        v.flagged_share = static_cast<double>(still_flagged) / logical_batches;
    }
    if (lengths > 0) {
        v.missing_share = static_cast<double>(v.missing) / static_cast<double>(lengths);
    }
    v.judged = complete && !smoke && by_n.size() == lengths && logical_batches > 0;
    if (!v.judged) {
        return v;
    }
    // Integer comparisons, so that exactly 10% (or 25%) is not over: x / n > p as 100x > 100pn.
    v.b = 100LL * still_flagged > 10LL * logical_batches;
    v.c = 100LL * v.missing > 10LL * v.lengths;
    for (std::size_t b = 0; b < v.band_lengths.size(); ++b) {
        v.c = v.c || 100LL * v.band_missing[b] > 25LL * v.band_lengths[b];
    }
    return v;
}

void judge_as_written(void_check &v, slot_id s, const std::vector<cell_row> &cells,
                      const std::vector<try_row> &tries, const void_check::written_check &first)
{
    std::set<std::uint64_t> lost;
    for (const try_row &tr : tries) {
        if (tr.attempt == 0 && tr.lost) {
            lost.insert(tr.n);
        }
    }
    std::vector<cell_row> as = cells;
    for (cell_row &c : as) {
        c.missing = c.missing || lost.count(c.spec.n) != 0;
    }
    const void_check w = judge(s, as, static_cast<std::size_t>(v.lengths), first.logical_batches,
                               first.still_flagged, v.judged, !v.judged);
    v.written = first;
    v.written.missing = w.missing;
    v.written.c = w.c;
    const long long all = static_cast<long long>(first.logical_batches) + first.not_run;
    if (all == 0) {
        return;
    }
    const long long most = static_cast<long long>(first.still_flagged) + first.not_run;
    v.written.share_min = static_cast<double>(first.still_flagged) / static_cast<double>(all);
    v.written.share_max = static_cast<double>(most) / static_cast<double>(all);
    using answer = void_check::written_check::answer;
    v.written.b = 100LL * first.still_flagged > 10LL * all ? answer::yes
                  : 100LL * most <= 10LL * all             ? answer::no
                                                           : answer::unknown;
}

aa::key_values void_lines(const void_check &v)
{
    aa::key_values kv{
        {"judged", v.judged ? "1" : "0"},
        {"logical_batches", std::to_string(v.logical_batches)},
        {"still_flagged", std::to_string(v.still_flagged)},
        {"flagged_share", std::isnan(v.flagged_share) ? kNA : fmt(v.flagged_share, 6)},
        {"void_b", v.judged ? (v.b ? "1" : "0") : kNA},
        {"lengths", std::to_string(v.lengths)},
        {"lengths_missing", std::to_string(v.missing)},
        {"missing_share", std::isnan(v.missing_share) ? kNA : fmt(v.missing_share, 6)}};
    for (std::size_t b = 0; b < v.band_lengths.size(); ++b) {
        kv.emplace_back(std::string("band ") + kBandNames[b],
                        std::to_string(v.band_missing[b]) + " of " +
                            std::to_string(v.band_lengths[b]) + " missing");
    }
    kv.emplace_back("void_c", v.judged ? (v.c ? "1" : "0") : kNA);
    // Without deviations 12 and 13 (docs/prereg.md §0: an outcome as written is reported first).
    using answer = void_check::written_check::answer;
    const auto &w = v.written;
    const std::string b_text = w.b == answer::yes ? "1" : w.b == answer::no ? "0" : "unknown";
    kv.emplace_back("batches_not_run", std::to_string(v.not_run));
    kv.emplace_back("written_logical_batches", std::to_string(w.logical_batches));
    kv.emplace_back("written_still_flagged", std::to_string(w.still_flagged));
    kv.emplace_back("written_batches_not_run", std::to_string(w.not_run));
    kv.emplace_back("written_flagged_share_min",
                    std::isnan(w.share_min) ? kNA : fmt(w.share_min, 6));
    kv.emplace_back("written_flagged_share_max",
                    std::isnan(w.share_max) ? kNA : fmt(w.share_max, 6));
    kv.emplace_back("written_void_b", v.judged ? b_text : kNA);
    kv.emplace_back("written_lengths_missing", std::to_string(w.missing));
    kv.emplace_back("written_void_c", v.judged ? (w.c ? "1" : "0") : kNA);
    kv.emplace_back("void_b_or_c", v.judged ? (v.b || v.c ? "1" : "0") : kNA);
    return kv;
}

// ---- Ledger files -------------------------------------------------------------------------------

ledger_parts::ledger_parts(std::size_t header_bytes, std::uint64_t cap)
    : header_(header_bytes), cap_(cap)
{
}

int ledger_parts::place(std::size_t bytes)
{
    if (header_ + bytes >= cap_) {
        throw std::length_error("a ledger line of " + std::to_string(bytes) +
                                " bytes does not fit in a file below " + std::to_string(cap_));
    }
    if (part_ == 0 || bytes_ + bytes >= cap_) {
        ++part_;
        bytes_ = header_;
    }
    bytes_ += bytes;
    return part_;
}

std::string ledger_name(std::uint64_t n, int part)
{
    return "ledger-" + std::to_string(n) + "-" + std::to_string(part) + ".tsv";
}

// ---- The driver ---------------------------------------------------------------------------------

command parse_args(const std::vector<std::string> &args, options &o, std::string &why)
{
    bool attempt_set = false, part_options = false, fit_options = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string &a = args[i];
        auto value = [&](std::string &out) {
            if (i + 1 >= args.size()) {
                why = a + " needs a value";
                return false;
            }
            out = args[++i];
            return true;
        };
        std::string v;
        if (a == "--slot") {
            if (!value(v)) {
                return command::usage;
            }
            if (!parse_slot(v, o.slot)) {
                why = "--slot " + v + " is not S1 to S3, E0 to E3 or T0 to T3";
                return command::usage;
            }
            o.slot_set = true;
        } else if (a == "--attempt") {
            if (!value(v)) {
                return command::usage;
            }
            if (!decimal(v, 3) || std::stoi(v) < 1 || std::stoi(v) > kMaxAttempt) {
                why = "--attempt " + v + " is not 1 to " + std::to_string(kMaxAttempt);
                return command::usage;
            }
            o.attempt = std::stoi(v);
            attempt_set = true;
        } else if (a == "--list") {
            if (!value(o.list)) {
                return command::usage;
            }
        } else if (a == "--out") {
            if (!value(o.out)) {
                return command::usage;
            }
        } else if (a == "--max-load15") {
            if (!value(v)) {
                return command::usage;
            }
            char *end = nullptr;
            const double x = std::strtod(v.c_str(), &end);
            if (v.empty() || end != v.c_str() + v.size() || !(x > 0) || !std::isfinite(x)) {
                why = "--max-load15 " + v + " is not a number above 0";
                return command::usage;
            }
            o.max_load15 = x;
        } else if (a == "--rehearsal") {
            o.rehearsal = true;
        } else if (a == "--eval") {
            o.eval = true;
        } else if (a == "--smoke") {
            o.smoke = true;
        } else if (a == "--n") {
            if (!value(v)) {
                return command::usage;
            }
            if (!decimal(v, 7) || std::stoull(v) == 0) {
                why = "--n " + v + " is not a length";
                return command::usage;
            }
            o.n = std::stoull(v);
            part_options = true;
        } else if (a.size() == 6 && a.rfind("--b2_", 0) == 0 && a[5] >= '1' && a[5] <= '3') {
            if (!value(o.b2[static_cast<std::size_t>(a[5] - '1')])) {
                return command::usage;
            }
            fit_options = true;
        } else if (a.size() == 9 && a.rfind("--b1fit_", 0) == 0 && a[8] >= '1' && a[8] <= '3') {
            if (!value(o.b1fit[static_cast<std::size_t>(a[8] - '1')])) {
                return command::usage;
            }
            fit_options = true;
        } else if (a == "--accuracy") {
            if (!value(o.accuracy)) {
                return command::usage;
            }
        } else if (a == "--estimate") {
            if (!value(o.estimate)) {
                return command::usage;
            }
            part_options = true;
        } else if (a == "--vdsp") {
            if (!value(o.vdsp)) {
                return command::usage;
            }
            if (o.vdsp != "none" && o.vdsp != "dft" && o.vdsp != "fft-else-dft") {
                why = "--vdsp takes none, dft or fft-else-dft";
                return command::usage;
            }
            part_options = true;
        } else if (a == "--partial") {
            o.partial = true;
            part_options = true;
        } else if (a == "--following-part") {
            o.following_part = true;
            part_options = true;
        } else if (a == "--time-limit-s") {
            if (!value(v)) {
                return command::usage;
            }
            char *end = nullptr;
            const double x = std::strtod(v.c_str(), &end);
            if (v.empty() || end != v.c_str() + v.size() || !(x > 0) || !std::isfinite(x)) {
                why = "--time-limit-s " + v + " is not a number above 0";
                return command::usage;
            }
            o.time_limit_s = x;
            part_options = true;
        } else if (a == "--handshake") {
            o.handshake = true;
        } else if (a == "--commit") {
            if (!value(v)) {
                return command::usage;
            }
            if (v.size() != 40 || v.find_first_not_of("0123456789abcdef") != std::string::npos) {
                why = "--commit " + v + " is not 40 lowercase hex digits";
                return command::usage;
            }
            o.commit = v;
        } else if (a == "--launcher-sha256") {
            if (!value(v)) {
                return command::usage;
            }
            if (v.size() != 64 || v.find_first_not_of("0123456789abcdef") != std::string::npos) {
                why = "--launcher-sha256 " + v + " is not 64 lowercase hex digits";
                return command::usage;
            }
            o.launcher_sha256 = v;
        } else if (a == "--heartbeat-fd") {
            if (!value(v)) {
                return command::usage;
            }
            if (v.empty() || v.size() > 3 ||
                v.find_first_not_of("0123456789") != std::string::npos ||
                std::atoi(v.c_str()) < 3) {
                why = "--heartbeat-fd " + v + " is not a descriptor number of 3 or more";
                return command::usage;
            }
            o.heartbeat_fd = std::atoi(v.c_str());
        } else if (a == "--watchdog-s") {
            if (!value(v)) {
                return command::usage;
            }
            char *end = nullptr;
            const double x = std::strtod(v.c_str(), &end);
            if (v.empty() || end != v.c_str() + v.size() || !(x > 0) || !std::isfinite(x)) {
                why = "--watchdog-s " + v + " is not a number above 0";
                return command::usage;
            }
            o.watchdog_s = x;
        } else {
            why = "unknown argument " + a;
            return command::usage;
        }
    }
    if (!o.slot_set || !attempt_set || o.out.empty()) {
        why = "--slot, --attempt and --out are required";
        return command::usage;
    }
    if (is_part(o.slot)) {
        if (o.n == 0 || !o.list.empty()) {
            why = name_of(o.slot) + " runs one part per length: it takes --n, and no --list";
            return command::usage;
        }
    } else if (o.list.empty() || part_options || (fit_options && !o.eval)) {
        why = name_of(o.slot) + " takes --list, and none of the E0 and T0 parts' options";
        return command::usage;
    }
    why = mode_refusal(o);
    return why.empty() ? command::run : command::usage;
}

mode mode_of(const options &o)
{
    return o.eval ? mode::eval : mode::rehearsal;
}

std::string mode_name(const options &o)
{
    return o.eval ? "eval" : o.smoke ? "rehearsal smoke" : "rehearsal";
}

std::string mode_refusal(const options &o)
{
    if (o.eval == o.rehearsal) {
        return "one of --rehearsal and --eval is required";
    }
    if (!o.eval) {
        return o.accuracy.empty() ? "" : "--accuracy is for eval mode";
    }
    if (o.smoke) {
        return "there is no smoke in eval mode: smoke tests use train lengths (§3, Attempts)";
    }
    if (!o.handshake || o.commit.empty() || o.launcher_sha256.empty() || o.heartbeat_fd < 0 ||
        !(o.watchdog_s > 0)) {
        return "eval mode starts only through the launcher (fcp_launch --eval)";
    }
    auto given = [](const std::array<std::string, 3> &files) {
        return std::none_of(files.begin(), files.end(),
                            [](const std::string &f) { return f.empty(); });
    };
    if (o.accuracy.empty() || !given(o.b2) || !given(o.b1fit)) {
        return "eval mode plans every length again with the six fits and checks each plan against "
               "--accuracy (§3, Attempts): it needs --b2_1..3, --b1fit_1..3 and --accuracy";
    }
    return "";
}

session_config session_of(const options &o)
{
    session_config cfg;
    cfg.rounds = o.smoke ? kSmokeRounds : kRounds;
    cfg.stop_missing = true; // deviation 12
    return cfg;
}

std::uint64_t seed_of(const options &o)
{
    return kSeedBase + static_cast<std::uint64_t>(o.attempt);
}

std::string out_dir_refusal(const options &o, const std::string &path)
{
    if (path.empty()) {
        return "no output directory given";
    }
    std::vector<std::string> comps;
    std::size_t pos = 0;
    while (pos <= path.size()) {
        const std::size_t slash = path.find('/', pos);
        const std::string c =
            path.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
        if (c == "..") {
            return "a '..' component";
        }
        if (!c.empty() && c != ".") {
            std::string lower = c;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
            comps.push_back(lower);
        }
        if (slash == std::string::npos) {
            break;
        }
        pos = slash + 1;
    }
    // The Mac's APFS volume is case-insensitive, so RESULTS/RAW is results/raw there.
    for (std::size_t i = 0; i < comps.size(); ++i) {
        if (comps[i] != "results") {
            continue;
        }
        if (o.smoke) {
            return "smoke output may not go under results/";
        }
        if (i + 1 < comps.size() && comps[i + 1] == "raw") {
            return "results/raw holds slot attempts only, which eval mode writes";
        }
    }
    return "";
}

aa::key_values preflight_record(const options &o, const std::vector<check> &checks,
                                const run_data &d, bool reference_ok, const std::string &home,
                                const std::string &utc, const std::string &error)
{
    aa::key_values kv{{"tool", "fcp_slot"},
                      {"mode", mode_name(o)},
                      {"slot", name_of(o.slot)},
                      {"attempt", std::to_string(o.attempt)},
                      {"preflight_utc", utc}};
    for (const check &c : checks) {
        kv.emplace_back("preflight." + c.name,
                        clockdiag::redact_home((c.ok ? "ok " : "FAIL ") + c.detail, home));
    }
    kv.emplace_back("sentinel_preflight", !error.empty() ? "FAIL " + error
                                          : d.sp.ok      ? "ok"
                                                         : "FAIL a batch stayed flagged");
    kv.emplace_back("sentinel_m", std::to_string(d.sp.ref.sentinel_m));
    kv.emplace_back("sentinel_ns", fmt(d.sp.ref.sentinel_ns, 3));
    kv.emplace_back("reference_frequency_hz", fmt(d.sp.ref.frequency_hz, 0));
    kv.emplace_back("reference_guard", reference_ok ? "ok" : "FAIL");
    return kv;
}

aa::key_values values_lines(const options &o, std::size_t lengths)
{
    aa::run_settings run;
    run.seed = seed_of(o);
    run.max_load15 = o.max_load15;
    run.lengths = lengths;
    run.lengths_sha256 = std::string(builtin_lengths_sha256());
    aa::key_values kv;
    for (auto &v : aa::values_in_force(session_of(o), run)) {
        // fcp_aa's bootstrap, bound and coverage are its own; the void rules replace them.
        if (v.first != "bootstrap_seed" && v.first != "bootstrap_reps" && v.first != "bound" &&
            v.first.rfind("coverage_", 0) != 0) {
            kv.push_back(std::move(v));
        }
    }
    return kv;
}

void add_preflight_lines(aa::key_values &kv, const std::vector<check> &checks, const run_data &d,
                         const std::string &home)
{
    for (const check &c : checks) {
        kv.emplace_back("preflight." + c.name,
                        clockdiag::redact_home((c.ok ? "ok " : "FAIL ") + c.detail, home));
    }
    kv.emplace_back("sentinel_m", std::to_string(d.sp.ref.sentinel_m));
    kv.emplace_back("sentinel_ns", fmt(d.sp.ref.sentinel_ns, 3));
    kv.emplace_back("reference_frequency_hz", fmt(d.sp.ref.frequency_hz, 0));
}

aa::key_values record_head(const options &o, const binary_facts &bin, const std::string &home)
{
    return {{"tool", "fcp_slot"},
            {"record", "start record, docs/prereg.md section 3 (Attempts); docs/slot.md"},
            {"mode", mode_name(o)},
            {"slot", name_of(o.slot)},
            {"attempt", std::to_string(o.attempt)},
            {"build", std::to_string(o.build)},
            {"binary", clockdiag::redact_home(bin.path, home)},
            {"binary_sha256", bin.sha256}};
}

bool await_push(std::FILE *in, std::FILE *out, std::string &why)
{
    std::fprintf(out, "%s\n", kStartReadyLine);
    std::fflush(out);
    char buf[256];
    if (std::fgets(buf, sizeof buf, in) == nullptr) {
        why = "the launcher gave no reply to the start record";
        return false;
    }
    std::string reply(buf);
    while (!reply.empty() && (reply.back() == '\n' || reply.back() == '\r')) {
        reply.pop_back();
    }
    if (reply != kPushedReply) {
        why = "the launcher did not push the start record (" + reply + ")";
        return false;
    }
    return true;
}

void add_launcher_lines(aa::key_values &kv, const options &o)
{
    // A launcher's smoke gives its SHA-256 but no commit: it reads no git.
    kv.emplace_back("commit", !o.commit.empty()           ? o.commit
                              : o.launcher_sha256.empty() ? "NA (no launcher)"
                                                          : "NA (smoke: no git)");
    kv.emplace_back("launcher_sha256",
                    o.launcher_sha256.empty() ? "NA (no launcher)" : o.launcher_sha256);
    kv.emplace_back("handshake", o.handshake ? "1" : "0");
    kv.emplace_back("heartbeat_fd", o.heartbeat_fd >= 0 ? std::to_string(o.heartbeat_fd) : "none");
    kv.emplace_back("watchdog_s", o.watchdog_s > 0 ? fmt(o.watchdog_s, 3) : "none");
    kv.emplace_back("pid", o.pid > 0 ? std::to_string(o.pid) : kNA);
    kv.emplace_back("ppid", o.ppid > 0 ? std::to_string(o.ppid) : kNA);
}

void add_host_lines(aa::key_values &kv, const micro::host_facts &host)
{
    kv.emplace_back("hw_model", host.hw_model);
    kv.emplace_back("cpu_brand", host.cpu_brand);
    kv.emplace_back("macos_version", host.macos_version);
    kv.emplace_back("macos_build", host.macos_build);
    kv.emplace_back("build_type", host.build_type);
    kv.emplace_back("native", host.native ? "1" : "0");
    kv.emplace_back("started_utc", host.started_utc);
}

std::vector<std::pair<std::string, std::string>> input_files(const options &o)
{
    std::vector<std::pair<std::string, std::string>> out;
    auto add = [&out](const std::string &option, const std::string &path) {
        if (!path.empty()) {
            out.emplace_back(option, path);
        }
    };
    for (std::size_t f = 0; f < 3; ++f) {
        add("--b1fit_" + std::to_string(f + 1), o.b1fit[f]);
    }
    for (std::size_t f = 0; f < 3; ++f) {
        add("--b2_" + std::to_string(f + 1), o.b2[f]);
    }
    add("--estimate", o.estimate);
    add("--accuracy", o.accuracy);
    return out;
}

void add_input_lines(aa::key_values &kv, const options &o, const std::vector<std::string> &shas,
                     const std::string &home)
{
    const std::vector<std::pair<std::string, std::string>> files = input_files(o);
    for (std::size_t i = 0; i < files.size(); ++i) {
        const std::string key = files[i].first.substr(2);
        kv.emplace_back(key, clockdiag::redact_home(files[i].second, home));
        kv.emplace_back(key + "_sha256", i < shas.size() ? shas[i] : kNA);
    }
}

aa::key_values start_record(const options &o, const std::vector<list_row> &rows,
                            const std::string &list_sha256,
                            const std::vector<std::string> &input_shas, const binary_facts &bin,
                            const micro::host_facts &host, const run_data &d,
                            const std::vector<check> &checks, const std::string &home)
{
    std::size_t candidates = 0;
    const std::map<std::uint64_t, std::vector<list_row>> lengths = by_length(rows);
    for (const auto &kv : lengths) {
        candidates += candidates_of(kv.second).size();
    }
    aa::key_values kv = record_head(o, bin, home);
    kv.emplace_back("plan_list", clockdiag::redact_home(o.list, home));
    kv.emplace_back("plan_list_sha256", list_sha256);
    add_input_lines(kv, o, input_shas, home);
    add_launcher_lines(kv, o);
    for (auto &v : values_lines(o, lengths.size())) {
        kv.push_back(std::move(v));
    }
    kv.emplace_back("plans", std::to_string(rows.size()));
    kv.emplace_back("candidates", std::to_string(candidates));
    if (is_null_control(rows)) {
        kv.emplace_back("null_control",
                        "1 (docs/prereg.md section 5: copy_f is b2_f's plan again)");
    }
    kv.emplace_back("placement", "forward, out of place");
    kv.emplace_back("length_rule",
                    !o.eval ? "a train length of results/prereg/lengths.tsv (rehearsal)"
                            : std::string("every test-") + (name_of(o.slot)[0] == 'T' ? "B" : "A") +
                                  " length of results/prereg/lengths.tsv (eval)");
    kv.emplace_back("void_b_share", fmt(kVoidFlaggedShare, 2));
    kv.emplace_back("void_c_share", fmt(kVoidMissingShare, 2));
    kv.emplace_back("void_c_band_share", fmt(kVoidBandMissingShare, 2));
    kv.emplace_back("void_c_missing_for", is_gate(o.slot) ? "the gate" : "G");
    const session_config cfg = session_of(o);
    kv.emplace_back("stop_missing", cfg.stop_missing ? "1 (deviation 12)" : "0");
    for (auto &v : retry_lines(o.smoke ? 1 : kLengthTries, cfg.th.max_host_load)) { // deviation 13
        kv.push_back(std::move(v));
    }
    kv.emplace_back("ledger_file_cap_bytes", std::to_string(kLedgerFileCap));
    add_preflight_lines(kv, checks, d, home);
    add_host_lines(kv, host);
    return kv;
}

aa::key_values end_record(const run_data &d, const std::string &ended_utc, double wall_s, int exit)
{
    std::string order;
    for (const std::uint64_t n : d.order) {
        order += (order.empty() ? "" : ",") + std::to_string(n);
    }
    aa::key_values kv{{"length_order", order.empty() ? kNA : order},
                      {"lengths_begun", std::to_string(d.order.size())},
                      {"lengths_done", std::to_string(d.lengths_done)},
                      {"batch_reruns", std::to_string(d.batch_reruns)},
                      {"round_reruns", std::to_string(d.round_reruns)},
                      {"lengths_retried", std::to_string(d.retried)},
                      {"quiet_waits", std::to_string(d.wait_count)},
                      {"quiet_wait_s", fmt(d.wait_s, 3)},
                      {"ended_utc", ended_utc},
                      {"wall_s", fmt(wall_s, 3)},
                      {"slept_s", std::isnan(d.slept_s) ? kNA : fmt(d.slept_s, 3)},
                      {"exit", std::to_string(exit)}};
    return kv;
}

namespace {

// The attempt's stdout: its lines with the home directory shown as ~.
struct voice {
    const hooks &h;
    const std::string &home;
    void say(const std::string &s) const
    {
        if (h.say) {
            h.say(clockdiag::redact_home(s, home));
        }
    }
    int stop(int exit, const std::string &why) const
    {
        say("fcp_slot: " + why);
        return exit;
    }
};

} // namespace

std::string wait_row::header()
{
    return "pos\tn\tattempt\twindow\tt_us\thost_load\tquiet";
}

std::string wait_row::format() const
{
    return std::to_string(pos) + "\t" + std::to_string(n) + "\t" + std::to_string(attempt) + "\t" +
           std::to_string(w.index) + "\t" + fmt(t_us, 3) + "\t" + fmt(w.host_load, 4) + "\t" +
           std::to_string(w.quiet);
}

void read_battery(const hooks &h, run_data &d, std::uint64_t t_origin, const char *kind, int pos,
                  std::uint64_t n)
{
    auto us = [&](std::uint64_t x) {
        return x >= t_origin ? h.to_ns(x - t_origin) / 1e3 : -h.to_ns(t_origin - x) / 1e3;
    };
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
}

void report_power(const hooks &h, run_data &d, const power_sample &gate,
                  std::uint64_t asleep_at_open)
{
    const std::vector<power_row> reads(d.power.begin() + 1, d.power.end());
    d.battery = battery_report_lines(summarise_battery(gate, reads));
    if (h.asleep) {
        const std::uint64_t now = h.asleep(); // two clocks read in turn: it can fall by a tick
        d.slept_s = now > asleep_at_open ? h.to_ns(now - asleep_at_open) / 1e9 : 0;
        if (d.slept_s >= 1) {
            d.battery.push_back("the Mac slept " + fmt(d.slept_s, 0) +
                                " s during the attempt, which its times leave out");
        }
    }
}

int open_attempt(const length_table &t, const options &o, const std::string &refusal,
                 const std::string &home, const hooks &h, run_data &d, ref::SplitMix64 &rng,
                 opened &op, const start_values &start)
{
    const voice v{h, home};
    struct {
        const voice &v;
        opened &op;
        int stop(int exit, const std::string &why) const
        {
            op.stop = why;
            return v.stop(exit, why);
        }
    } const w{v, op};
    // The refusals that need nothing but the arguments and the caller's own check.
    if (const std::string why = mode_refusal(o); !why.empty()) {
        return w.stop(2, "refusing to start: " + why);
    }
    if (!refusal.empty()) {
        return w.stop(2, "refusing to start: " + refusal);
    }
    if (t.of(aa::kSentinelN) != split::train) {
        return w.stop(2, "refusing to start: the sentinel is not a train length");
    }
    if (o.attempt < 1 || o.attempt > kMaxAttempt) {
        return w.stop(2,
                      "refusing to start: the attempt is not 1 to " + std::to_string(kMaxAttempt));
    }
    if (o.build != build_of(o.slot)) {
        return w.stop(2, "refusing to start: " + name_of(o.slot) + " runs build " +
                             std::to_string(build_of(o.slot)) + ", and this binary is build " +
                             std::to_string(o.build));
    }
    if (o.following_part && !is_part(o.slot)) {
        return w.stop(2, "refusing to start: only E0's and T0's parts follow one another");
    }
    if (!o.smoke && !o.release_native) {
        return w.stop(2, "refusing to start: a full run needs a Release build with FCP_NATIVE on");
    }
    if (const std::string why = out_dir_refusal(o, o.out); !why.empty()) {
        return w.stop(2, "refusing --out " + o.out + ": " + why);
    }
    const std::string resolved = h.resolve ? h.resolve(o.out) : std::string();
    if (!resolved.empty()) {
        if (const std::string why = out_dir_refusal(o, resolved); !why.empty()) {
            return w.stop(2,
                          "refusing --out " + o.out + " (it resolves to " + resolved + "): " + why);
        }
    }
    std::string why;
    if (!h.files_absent(why)) {
        return w.stop(8, why + " (results are never overwritten); nothing created");
    }

    // The preflight: the system's checks, then the sentinel's reference (§3, Attempts).
    // The system preflight, with its time. A failed one leaves no file (exit 6): its log is this
    // output, which the launcher keeps.
    const std::string preflight_utc = h.utc ? h.utc() : kNA;
    v.say("preflight at " + preflight_utc);
    op.checks = h.preflight(&op.gate);
    for (check &c : op.checks) {
        // §3, Slots: of a launcher run's E0 or T0 parts, only the first checks the load average.
        if (o.following_part && c.name == "load_average") {
            c.ok = true;
            c.detail = "not checked, a following part (" + c.detail + ")";
        }
        char buf[64];
        std::snprintf(buf, sizeof buf, "preflight %s %-22s ", c.ok ? "ok  " : "FAIL",
                      c.name.c_str());
        v.say(buf + c.detail);
    }
    const clockdiag::run_mode cmode =
        o.smoke ? clockdiag::run_mode::smoke : clockdiag::run_mode::full;
    if (!clockdiag::gate_ok(cmode, op.checks)) {
        return w.stop(6, o.smoke
                             ? "smoke needs the bench lock and no fuzz processes; nothing created"
                             : "preflight failed; no attempt started, nothing created");
    }
    if (!h.qos()) {
        return w.stop(6, "could not set QOS_CLASS_USER_INTERACTIVE; nothing created");
    }
    if (!h.hold_power(why)) {
        return w.stop(6, "could not hold the power assertion: " + why + "; nothing created");
    }
    if (!h.create_files(why)) {
        return w.stop(8, why + "; nothing timed");
    }
    power_row gate_row; // read by the preflight, before the session has a clock: t_us is NA
    gate_row.kind = "gate";
    gate_row.p = op.gate;
    gate_row.threads = h.threads();
    d.power.push_back(gate_row);

    const session_config cfg = session_of(o);
    // The sentinel's blob is written before the spin, as fcp_aa writes it, so that only the spin
    // comes between it and the sentinel's batches.
    op.sentinel = candidate{"sentinel", {}, 0};
    try {
        op.sentinel.make = h.sentinel();
        h.env.spin(aa::kRefWarmS);
        d.sp = run_sentinel_preflight(op.sentinel, rng, cfg, h.env, aa::kRefBatches);
    } catch (const std::exception &ex) {
        h.preflight_out(preflight_record(o, op.checks, d, false, home, preflight_utc, ex.what()));
        h.flush(d);
        return w.stop(3, std::string("the sentinel's preflight could not run: ") + ex.what() +
                             "; no attempt started");
    }
    const bool guard_ok = d.sp.ok && aa::ref_frequency_ok(d.sp.ref.frequency_hz);
    const bool preflight_written =
        h.preflight_out(preflight_record(o, op.checks, d, guard_ok, home, preflight_utc));
    if (!d.sp.ok) {
        h.flush(d);
        return w.stop(1, "a sentinel batch stayed flagged in the preflight; no attempt started");
    }
    if (!guard_ok) {
        const std::string what = "the preflight's reference frequency, " +
                                 fmt(d.sp.ref.frequency_hz / 1e9, 4) +
                                 " GHz, is more than 1% from 4.415 GHz (deviation 4's guard)";
        if (!o.smoke) {
            h.flush(d);
            return w.stop(5, what + "; no attempt started");
        }
        v.say("fcp_slot: smoke: " + what + "; a full run stops here, smoke runs on");
    }
    if (!preflight_written) {
        h.flush(d);
        return w.stop(3, "cannot write preflight.tsv; nothing timed");
    }
    v.say("sentinel reference " + fmt(d.sp.ref.frequency_hz / 1e9, 3) + " GHz; preflight " +
          (guard_ok ? "passed" : "done (smoke)"));

    // The start record, written whole before the first timed batch, then the launcher's push.
    aa::key_values record;
    if (!start(op, record, why)) {
        h.flush(d);
        return w.stop(3, why + "; nothing timed");
    }
    if (!h.start_out(record)) {
        h.flush(d);
        return w.stop(3, "cannot write start.tsv; nothing timed");
    }
    if (h.before_timing && !h.before_timing(why)) {
        h.flush(d);
        return w.stop(4, why + "; nothing timed");
    }
    h.flush(d);
    return 0;
}

std::string freeze_refusal(const hooks &h, const std::vector<list_row> &rows, drop_set *drops)
{
    if (!h.accuracy) {
        return "eval mode needs the preflight's check of every plan against accuracy-model-v1.tsv";
    }
    drop_set out;
    std::string why;
    if (!h.accuracy(rows, out, why)) {
        return why.empty() ? "the check against accuracy-model-v1.tsv failed" : why;
    }
    if (drops != nullptr) {
        *drops = std::move(out);
    }
    return "";
}

int run_slot(const length_table &t, const options &o, const std::vector<list_row> &rows,
             const std::string &home, std::uint64_t t_origin, const hooks &h, run_data &d)
{
    const voice v{h, home};
    const std::uint64_t asleep_at_open = h.asleep ? h.asleep() : 0;
    auto say = [&](const std::string &s) { v.say(s); };
    auto us = [&](std::uint64_t x) {
        return x >= t_origin ? h.to_ns(x - t_origin) / 1e3 : -h.to_ns(t_origin - x) / 1e3;
    };
    ref::SplitMix64 rng(seed_of(o));
    opened op;
    const start_values start = [&](const opened &got, aa::key_values &kv, std::string &why) {
        std::string list_sha;
        if (!h.file_sha256(o.list, list_sha, why)) {
            why = "cannot hash the plan list: " + why;
            return false;
        }
        std::vector<std::string> shas;
        for (const auto &[option, path] : input_files(o)) {
            std::string hex;
            if (!h.file_sha256(path, hex, why)) {
                why = "cannot hash " + option + "'s file: " + why;
                return false;
            }
            shas.push_back(hex);
        }
        kv = start_record(o, rows, list_sha, shas, h.binary(), h.host(), d, got.checks, home);
        return true;
    };
    // Eval mode checks every plan against the model freeze before anything else (§3, Attempts).
    drop_set drops;
    std::string refusal = o.eval ? freeze_refusal(h, rows, &drops) : "";
    if (refusal.empty()) {
        refusal = check_list(t, o.slot, mode_of(o), rows, drops);
    }
    if (const int exit = open_attempt(t, o, refusal, home, h, d, rng, op, start); exit != 0) {
        return exit;
    }
    const session_config cfg = session_of(o);
    candidate &sentinel = op.sentinel;
    const power_sample gate = op.gate;

    const std::map<std::uint64_t, std::vector<list_row>> lengths = by_length(rows);
    std::vector<std::uint64_t> order;
    for (const auto &kv : lengths) {
        order.push_back(kv.first);
    }
    shuffle(order, rng);
    int exit = 0;
    int pos = 0;
    const int length_tries = o.smoke ? 1 : kLengthTries;
    double wait_left = kQuietWaitTotalS;
    for (const std::uint64_t n : order) {
        const std::vector<candidate_spec> specs = candidates_of(lengths.at(n));
        ++pos;
        d.order.push_back(n);
        const int group = static_cast<int>(std::distance(lengths.begin(), lengths.find(n)));
        const std::string head =
            std::to_string(pos) + "/" + std::to_string(order.size()) + " n " + std::to_string(n);
        auto row = [&](const ledger_row &r) {
            ledger_row out = r;
            out.n = r.id == "sentinel" ? aa::kSentinelN : r.id == micro::kRoundId ? 0 : n;
            h.ledger({group, out, us(h.env.now())});
        };
        // b2_1's place, when the twin is there to take its m.
        const bool twin = !specs.empty() && specs.back().key == kTwinKey;
        const std::size_t b2 = static_cast<std::size_t>(
            std::find_if(specs.begin(), specs.end(),
                         [](const candidate_spec &s) {
                             return std::find(s.roles.begin(), s.roles.end(), "b2_1") !=
                                    s.roles.end();
                         }) -
            specs.begin());
        std::vector<candidate> cands;
        length_result res;
        quiet_wait w; // the wait before this try
        for (int attempt = 0;; ++attempt) {
            try_row tr;
            tr.pos = pos;
            tr.group = group;
            tr.n = n;
            tr.attempt = attempt;
            tr.wait_end = w.end;
            tr.wait_s = w.seconds;
            tr.windows = w.windows;
            tr.t_us = us(h.env.now());
            read_battery(h, d, t_origin, attempt == 0 ? "length_start" : "length_retry", pos, n);
            if (attempt > 0) {
                h.env.spin(kRetryWarmS);
            }
            try {
                if (attempt == 0) {
                    h.length_begin(n);
                    cands.reserve(specs.size());
                    for (const candidate_spec &s : specs) {
                        cands.push_back({s.key, h.make_factory(s), 0});
                    }
                } else {
                    for (candidate &c : cands) {
                        c.m = 0; // every try probes again
                    }
                }
                // The twin takes b2_1's m (§3, Unit), so b2_1's candidate is probed first.
                if (twin) {
                    candidate &c = cands[b2];
                    c.m = probe_after_pause(c, rng, cfg, h.env, [&](int doubling, const batch &b) {
                        row(probe_row(n, c.id, doubling, b));
                    });
                    if (c.m == 0) {
                        // Only a plan that never reaches probe_min_ns in 64 doublings: there is no
                        // m for the twin to take, so the attempt stops on its own error (rule
                        // (d)).
                        throw std::runtime_error("b2_1's probe found no m, so the twin has none");
                    }
                    cands.back().m = c.m;
                }
                res = run_length(n, cands, sentinel, d.sp.ref, cfg, rng, row, h.env);
            } catch (const std::exception &ex) {
                // A blob that could not be written or read back, or b2_1 with no m: the run stops
                // here.
                say("fcp_slot: n = " + std::to_string(n) + ": " + ex.what());
                tr.stopped = true;
                d.tries.push_back(tr);
                exit = 3;
                break;
            }
            // Every try's batches are the attempt's, so each counts in (b).
            d.logical_batches += res.logical_batches;
            d.still_flagged += res.flagged_after_reruns + res.sentinel_flagged_after_reruns;
            d.not_run += res.batches_not_run;
            if (attempt == 0) {
                d.first.logical_batches += res.logical_batches;
                d.first.still_flagged +=
                    res.flagged_after_reruns + res.sentinel_flagged_after_reruns;
                d.first.not_run += res.batches_not_run;
            }
            d.batch_reruns += res.batch_reruns;
            d.round_reruns += res.round_reruns;
            tr.lost = res.all_missing;
            d.tries.push_back(tr);
            if (!res.all_missing || attempt + 1 >= length_tries || wait_left < kQuietWindowS) {
                break;
            }
            // Lost whole by round flags (deviation 13): its cells are not kept, and it is timed
            // again after a wait, every candidate with it, stopped ones included. The round flags
            // alone decide this, never a candidate's time.
            const std::string try_head = head + "  try " + std::to_string(attempt + 1);
            say(try_head + " lost whole (round flags); waiting for a quiet Mac");
            h.flush(d);
            w = wait_quiet(h.env, h.sleep, h.to_ns, std::min(kQuietWaitMaxS, wait_left),
                           cfg.th.max_host_load, [&](const quiet_window &q) {
                               d.waits.push_back({pos, n, attempt + 1, q, us(h.env.now())});
                               h.flush(d);
                               if (h.alive) {
                                   h.alive();
                               }
                           });
            wait_left -= w.seconds;
            d.retried += attempt == 0 ? 1 : 0;
            ++d.wait_count;
            d.wait_s += w.seconds;
            say(try_head + " waited " + fmt(w.seconds, 0) + " s: " + w.end);
        }
        h.length_end(n);
        if (exit != 0) {
            break;
        }
        std::vector<cell_row> of_n;
        for (std::size_t k = 0; k < specs.size(); ++k) {
            of_n.push_back(measured_row(specs[k], res.cells[k]));
        }
        int missing = 0;
        for (const cell_row &c : of_n) {
            missing += c.missing ? 1 : 0;
            if (!o.smoke) {
                d.times.push_back({times_line(o.slot, c)});
            }
            d.cells.push_back(c);
        }
        if (is_gate(o.slot) && !o.smoke) {
            d.gate_times.push_back({gate_times_line(o.slot, n, of_n)});
        }
        ++d.lengths_done;
        // Progress and flag counts only (§3, Blind).
        say(head + "  candidates " + std::to_string(specs.size()) + "  missing " +
            std::to_string(missing) + "  batch re-runs " + std::to_string(res.batch_reruns) +
            "  round re-runs " + std::to_string(res.round_reruns));
        h.flush(d);
    }

    read_battery(h, d, t_origin, "final", 0, 0);
    // Into end.tsv: no battery read is shown while the attempt runs, nor before its ledger is
    // pushed.
    report_power(h, d, gate, asleep_at_open);
    const bool complete = exit == 0 && static_cast<std::size_t>(d.lengths_done) == lengths.size();
    d.verdict = judge(o.slot, d.cells, lengths.size(), d.logical_batches, d.still_flagged, complete,
                      o.smoke);
    d.verdict.not_run = d.not_run;
    judge_as_written(d.verdict, o.slot, d.cells, d.tries, d.first);
    h.flush(d);
    say(std::string("fcp_slot: ") + (exit == 0 ? "every length ran" : "stopped early") +
        "; logical batches " + std::to_string(d.logical_batches) + ", still flagged " +
        std::to_string(d.still_flagged) + ", lengths missing " + std::to_string(d.verdict.missing) +
        " of " + std::to_string(lengths.size()) +
        (d.verdict.judged ? std::string("; void (b) ") + (d.verdict.b ? "yes" : "no") + ", (c) " +
                                (d.verdict.c ? "yes" : "no")
                          : std::string("; (b) and (c) not judged")));
    return exit;
}

} // namespace fcp::bench::slot
