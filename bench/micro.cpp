#include "micro.hpp"

#include "builder.hpp" // planner/, the plan builder
#include "rng.hpp"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>
#include <utility>

namespace fcp::bench::micro {

namespace {

using clockdiag::fmt;
using format::kInId;
using format::kOutId;
using planner::aff;
using planner::idx;

const std::string kNA = "NA";
constexpr const char *kNoVerdict = "# Stage A has no pass or fail";

double median_or_nan(const std::vector<double> &v)
{
    return v.empty() ? kNaN : median(v); // the harness's median of nothing is 0
}

std::string num(std::uint64_t v)
{
    return v == 0 ? kNA : std::to_string(v);
}

std::string real(double v, int decimals)
{
    return std::isnan(v) ? kNA : fmt(v, decimals);
}

std::uint64_t ceil_div(std::uint64_t a, std::uint64_t b)
{
    return (a + b - 1) / b;
}

// The smallest c >= start for which c * step is a header_ok length.
std::uint64_t raise(const length_table &t, std::uint64_t start, std::uint64_t step)
{
    std::uint64_t c = start;
    while (!header_ok(t, c * step)) {
        ++c;
    }
    return c;
}

std::uint64_t round_pow2(int j, int q)
{
    return static_cast<std::uint64_t>(std::floor(std::exp2(static_cast<double>(j) / q) + 0.5));
}

std::complex<double> omega(std::uint64_t big_n, std::uint64_t k)
{
    // The forward root exp(-2 pi i k / N), with k reduced first so the angle stays small.
    const double a =
        -2.0 * std::numbers::pi * static_cast<double>(k % big_n) / static_cast<double>(big_n);
    return {std::cos(a), std::sin(a)};
}

case_spec machine(const char *suite, const char *op, std::uint64_t units, const char *per)
{
    case_spec c;
    c.id = std::string(suite) + "." + op;
    c.unit = "machine";
    c.suite = suite;
    c.op = op;
    c.units = units;
    c.per = per;
    return c;
}

// Cuts the cases of each unit, in order, into ceil(count / kGroupMax) consecutive groups whose
// sizes differ by at most 1, the larger first, and numbers the groups from 0 in that order.
void assign_groups(std::vector<case_spec> &cases)
{
    std::vector<std::string> units;
    std::map<std::string, std::vector<std::size_t>> members;
    for (std::size_t i = 0; i < cases.size(); ++i) {
        auto [it, fresh] = members.try_emplace(cases[i].unit);
        if (fresh) {
            units.push_back(cases[i].unit);
        }
        it->second.push_back(i);
    }
    int next = 0;
    for (const std::string &u : units) {
        const std::vector<std::size_t> &m = members[u];
        const std::size_t groups = ceil_div(m.size(), kGroupMax);
        const std::size_t base = m.size() / groups, extra = m.size() % groups;
        std::size_t k = 0;
        for (std::size_t g = 0; g < groups; ++g) {
            const std::size_t size = base + (g < extra ? 1 : 0);
            for (std::size_t j = 0; j < size; ++j) {
                cases[m[k++]].group = next;
            }
            ++next;
        }
    }
}

} // namespace

const char *name(level l)
{
    switch (l) {
    case level::none:
        return "NA";
    case level::l1:
        return "L1";
    case level::l2:
        return "L2";
    case level::dram:
        return "DRAM";
    }
    return "?";
}

std::uint64_t target_of(level l)
{
    switch (l) {
    case level::none:
        return 0;
    case level::l1:
        return 1024;
    case level::l2:
        return 65536;
    case level::dram:
        return 2097152;
    }
    return 0;
}

bool header_ok(const length_table &t, std::uint64_t n)
{
    if (!t.ok() || n == 0) {
        return false;
    }
    const split s = t.of(n);
    return s == split::train || s == split::unlisted;
}

std::uint64_t first_ok(const length_table &t, std::uint64_t target)
{
    return t.ok() ? raise(t, target, 1) : 0;
}

std::vector<std::uint64_t> geometric(const length_table &t, int q)
{
    std::vector<std::uint64_t> out;
    for (int j = 6 * q; j <= 21 * q; ++j) {
        out.push_back(first_ok(t, round_pow2(j, q)));
    }
    return out;
}

std::vector<std::uint32_t> strides()
{
    std::vector<std::uint32_t> s{1, 2, 3, 4, 6, 8, 12, 16};
    for (unsigned k = 5; k <= 14; ++k) {
        const std::uint32_t p = 1u << k;
        s.push_back(p);
        s.push_back(p + 1);
        s.push_back(3 * (p / 2));
    }
    std::sort(s.begin(), s.end());
    return s;
}

std::vector<std::uint64_t> chase_sizes()
{
    std::vector<std::uint64_t> out;
    for (int j = 10; j <= 38; ++j) {
        out.push_back(round_pow2(j, 2));
    }
    return out;
}

std::string case_spec::header()
{
    return "id\tgroup\tunit\tsuite\top\tkind\tlayout\tlevel\tradix\tstride\tblock\tcount\tn\t"
           "elements\tunits\tper";
}

std::string case_spec::format() const
{
    return id + "\t" + std::to_string(group) + "\t" + unit + "\t" + suite + "\t" + op + "\t" +
           kind + "\t" + layout + "\t" + name(lv) + "\t" + num(radix) + "\t" + num(stride) + "\t" +
           num(block) + "\t" + num(count) + "\t" + num(n) + "\t" + num(elements) + "\t" +
           std::to_string(units) + "\t" + per;
}

std::vector<case_spec> grid(const length_table &t)
{
    std::vector<case_spec> out;
    if (!t.ok()) {
        return out;
    }
    // Machine loops: 7, then the chase's 29.
    out.push_back(machine("clock", "add", 65536, "add"));
    out.push_back(machine("fp", "add_lat", 16384, "add"));
    out.push_back(machine("fp", "fma_lat", 16384, "fma"));
    out.push_back(machine("fp", "fma_tput", 65536, "fma"));
    out.push_back(machine("ls", "load", 32768, "double"));
    out.push_back(machine("ls", "store", 32768, "double"));
    out.push_back(machine("ls", "copy", 32768, "double"));
    for (std::uint64_t nodes : chase_sizes()) {
        case_spec c;
        c.id = "chase.L" + std::to_string(nodes);
        c.unit = c.suite = "chase";
        c.op = "chase";
        c.count = nodes;
        c.units = nodes;
        c.per = "step";
        out.push_back(c);
    }
    auto plan_case = [&](std::string id, std::string unit, std::string suite, std::string op) {
        case_spec c;
        c.id = std::move(id);
        c.unit = std::move(unit);
        c.suite = std::move(suite);
        c.op = std::move(op);
        return c;
    };
    // Bandwidth: 154.
    const std::vector<std::uint64_t> g2 = geometric(t, 2), g4 = geometric(t, 4);
    const std::pair<const char *, const char *> bw[] = {
        {"copy", "COPY"}, {"zero", "ZERO"}, {"cmul", "CMUL"}, {"addb", "ADDB"}};
    for (const auto &[name_, op] : bw) {
        const std::string suite = std::string("bw.") + name_;
        for (std::uint64_t n : std::string(name_) == "copy" ? g4 : g2) {
            case_spec c = plan_case(suite + ".n" + std::to_string(n), suite, suite, op);
            c.n = c.elements = c.units = n;
            c.per = "element";
            out.push_back(c);
        }
    }
    // Stride and conflict: 191.
    for (const char *dir : {"read", "write"}) {
        const std::string suite = std::string("stride.") + dir;
        for (const level lv : {level::l1, level::l2, level::dram}) {
            const std::uint64_t target = target_of(lv);
            for (std::uint32_t s : strides()) {
                if (2 * std::uint64_t{s} > target || (s == 1 && std::string(dir) == "write")) {
                    continue;
                }
                const std::uint64_t c0 = raise(t, ceil_div(target, s), s);
                case_spec c = plan_case(suite + "." + name(lv) + ".s" + std::to_string(s),
                                        suite + "." + name(lv), suite, "COPY");
                c.layout = dir;
                c.lv = lv;
                c.stride = s;
                c.count = c0;
                c.n = c.elements = c.units = c0 * s;
                c.per = "element";
                out.push_back(c);
            }
        }
    }
    // Gather and scatter: 124.
    for (const char *dir : {"gather", "scatter"}) {
        for (const char *table : {"ident", "rand"}) {
            const std::string suite = std::string(dir) + "." + table;
            for (std::uint64_t n : g2) {
                case_spec c = plan_case(suite + ".n" + std::to_string(n), suite, suite, "COPY");
                c.kind = table;
                c.layout = dir;
                c.n = c.elements = c.units = n;
                c.per = "element";
                out.push_back(c);
            }
        }
    }
    // Codelets: 182, then the generic direct DFT's 45.
    struct vec_point {
        level lv;
        std::uint32_t block;
    };
    const vec_point vec[] = {
        {level::l1, 4}, {level::l1, 16}, {level::l1, 64}, {level::l2, 64}, {level::dram, 64}};
    auto codelet = [&](const std::string &suite, unsigned r, const std::string &kind,
                       const std::string &layout, level lv, std::uint32_t block,
                       std::uint64_t count, std::uint64_t n) {
        std::string id = suite + "." + kind + "." + layout;
        if (layout != "staged") {
            id += std::string(".") + name(lv);
        }
        if (layout == "vec" && suite != "codelet.generic") {
            id += ".B" + std::to_string(block);
        }
        if (suite == "codelet.generic") {
            id = suite + ".g" + std::to_string(r) + "." + layout + "." + name(lv);
        }
        case_spec c = plan_case(id, suite, suite, "DFT");
        c.kind = kind;
        c.layout = layout;
        c.lv = lv;
        c.radix = r;
        c.block = block;
        c.count = count;
        c.n = c.elements = n;
        c.units = n / r;
        c.per = "butterfly";
        out.push_back(c);
    };
    for (unsigned r : kCodeletRadices) {
        const std::string suite = "codelet.r" + std::to_string(r);
        for (const char *kind : {"notw", "twin", "twout"}) {
            for (const vec_point &p : vec) {
                const std::uint64_t step = std::uint64_t{r} * p.block;
                const std::uint64_t k = raise(t, ceil_div(target_of(p.lv), step), step);
                codelet(suite, r, kind, "vec", p.lv, p.block, k, k * step);
            }
            for (const level lv : {level::l1, level::l2, level::dram}) {
                const std::uint64_t v = raise(t, ceil_div(target_of(lv), r), r);
                codelet(suite, r, kind, "gen", lv, 0, v, v * r);
            }
        }
        for (const char *table : {"ident", "rand"}) {
            const std::uint64_t step = std::uint64_t{r} * 16;
            const std::uint64_t k = raise(t, ceil_div(target_of(level::l1), step), step);
            codelet(suite, r, table, "staged", level::l1, 16, k, k * step);
        }
    }
    for (unsigned g : kGenericRadices) {
        for (const level lv : {level::l1, level::l2}) {
            const std::uint64_t step = std::uint64_t{g} * 4;
            const std::uint64_t k = raise(t, ceil_div(target_of(lv), step), step);
            codelet("codelet.generic", g, "generic", "vec", lv, 4, k, k * step);
        }
        const std::uint64_t v = raise(t, ceil_div(target_of(level::l1), g), g);
        codelet("codelet.generic", g, "generic", "gen", level::l1, 0, v, v * g);
    }
    // Op chains: 27.
    for (std::uint32_t e : kChainElems) {
        for (std::uint32_t k : kChainOps) {
            case_spec c = plan_case("chain.e" + std::to_string(e) + ".k" + std::to_string(k),
                                    "chain", "chain", "COPY");
            c.layout = "chain";
            c.block = e;
            c.count = k;
            c.n = c.elements = std::uint64_t{k} * e;
            c.units = k;
            c.per = "op";
            out.push_back(c);
        }
    }
    assign_groups(out);
    return out;
}

std::vector<case_spec> smoke_grid(const length_table &t)
{
    std::vector<case_spec> out;
    std::set<std::string> seen;
    for (case_spec &c : grid(t)) {
        if (seen.insert(c.unit).second) {
            out.push_back(std::move(c));
        }
    }
    for (case_spec &c : out) {
        c.unit = "smoke";
    }
    assign_groups(out);
    return out;
}

std::vector<std::vector<std::size_t>> groups_of(const std::vector<case_spec> &cases)
{
    std::vector<std::vector<std::size_t>> out;
    for (std::size_t i = 0; i < cases.size(); ++i) {
        if (cases[i].group < 0) {
            continue;
        }
        const auto g = static_cast<std::size_t>(cases[i].group);
        if (out.size() <= g) {
            out.resize(g + 1);
        }
        out[g].push_back(i);
    }
    return out;
}

std::vector<std::uint32_t> chase_cycle(std::uint64_t nodes)
{
    std::vector<std::uint32_t> next(static_cast<std::size_t>(nodes));
    for (std::size_t i = 0; i < next.size(); ++i) {
        next[i] = static_cast<std::uint32_t>(i);
    }
    // Sattolo: j below i, never i itself, so the permutation is one cycle.
    ref::SplitMix64 rng(kChaseSeed ^ nodes);
    for (std::size_t i = next.size(); i > 1; --i) {
        const auto j = static_cast<std::size_t>(rng.below(i - 1));
        std::swap(next[i - 1], next[j]);
    }
    return next;
}

std::vector<std::uint32_t> perm_table(std::uint64_t n, bool random)
{
    std::vector<std::uint32_t> v(static_cast<std::size_t>(n));
    for (std::size_t i = 0; i < v.size(); ++i) {
        v[i] = static_cast<std::uint32_t>(i);
    }
    if (random) {
        ref::SplitMix64 rng(kGatherSeed ^ n);
        shuffle(v, rng);
    }
    return v;
}

format::plan plan_of(const case_spec &c)
{
    if (!c.is_plan()) {
        throw std::logic_error("micro: plan_of needs a plan case, not " + c.id);
    }
    const auto n = static_cast<std::uint32_t>(c.n);
    planner::builder b(n, false, false);
    const std::string &s = c.suite;
    auto dense = [](std::uint8_t id) { return aff(id, 0, 0, {1}); };
    if (s == "bw.copy") {
        b.copy(dense(kOutId), dense(kInId), {n});
    } else if (s == "bw.zero") {
        b.zero(dense(kOutId), {n});
    } else if (s == "bw.cmul") {
        std::vector<std::complex<double>> v(n);
        for (std::uint32_t k = 0; k < n; ++k) {
            v[k] = omega(n, k);
        }
        b.cmul(dense(kOutId), dense(kInId), aff(b.complex_table(v), 0, 0, {1}), {n});
    } else if (s == "bw.addb") {
        b.addb(dense(kOutId), dense(kInId), aff(kInId, 0, 0, {0}), {n});
    } else if (s == "stride.read" || s == "stride.write") {
        const auto cc = static_cast<std::uint32_t>(c.count);
        const std::uint32_t st = c.stride;
        const bool read = c.layout == "read";
        b.copy(aff(kOutId, 0, 0, read ? std::vector<std::uint32_t>{1, cc} : std::vector{st, 1u}),
               aff(kInId, 0, 0, read ? std::vector{st, 1u} : std::vector<std::uint32_t>{1, cc}),
               {cc, st});
    } else if (c.layout == "gather" || c.layout == "scatter") {
        const std::uint8_t tab = b.index_table(perm_table(n, c.kind == "rand"), planner::perm);
        if (c.layout == "gather") {
            b.copy(dense(kOutId), idx(kInId, tab, 0, 0, {1}), {n});
        } else {
            b.copy(idx(kOutId, tab, 0, 0, {1}), dense(kInId), {n});
        }
    } else if (c.op == "DFT") {
        const std::uint32_t r = c.radix;
        const auto cnt = static_cast<std::uint32_t>(c.count);
        const std::uint32_t blk = c.block;
        const bool generic = c.kind == "generic";
        const std::uint8_t tw = c.kind == "twin"    ? format::kDftTwIn
                                : c.kind == "twout" ? format::kDftTwOut
                                                    : 0;
        if (c.layout == "vec" || c.layout == "staged") {
            const std::uint32_t run = r * blk;
            const std::vector<std::uint32_t> counts{blk, cnt};
            const planner::slot_spec dst = aff(kOutId, 0, blk, {1, run});
            planner::slot_spec src = aff(kInId, 0, blk, {1, run});
            if (c.layout == "staged") {
                const std::uint8_t tab =
                    b.index_table(perm_table(n, c.kind == "rand"), planner::perm);
                src = idx(kInId, tab, 0, blk, {1, run});
            }
            if (generic) {
                b.generic_dft(r, dst, src, b.roots(r), counts);
            } else if (tw != 0) {
                std::vector<std::complex<double>> v(run);
                for (std::uint32_t j = 0; j < r; ++j) {
                    for (std::uint32_t q = 0; q < blk; ++q) {
                        v[j * blk + q] = omega(run, std::uint64_t{j} * q);
                    }
                }
                b.dft_tw(r, tw, dst, src, counts, aff(b.complex_table(v), 0, blk, {1, 0}));
            } else {
                b.dft(r, dst, src, counts);
            }
        } else if (c.layout == "gen") {
            const planner::slot_spec dst = aff(kOutId, 0, 1, {r});
            const planner::slot_spec src = aff(kInId, 0, cnt, {1});
            if (generic) {
                b.generic_dft(r, dst, src, b.roots(r), {cnt});
            } else if (tw != 0) {
                std::vector<std::complex<double>> v(n);
                for (std::uint32_t j = 0; j < r; ++j) {
                    for (std::uint32_t q = 0; q < cnt; ++q) {
                        v[j * cnt + q] = omega(n, std::uint64_t{j} * q);
                    }
                }
                b.dft_tw(r, tw, dst, src, {cnt}, aff(b.complex_table(v), 0, cnt, {1}));
            } else {
                b.dft(r, dst, src, {cnt});
            }
        } else {
            throw std::logic_error("micro: no DFT layout " + c.layout);
        }
    } else if (s == "chain") {
        const std::uint32_t e = c.block;
        for (std::uint32_t k = 0; k < c.count; ++k) {
            b.copy(aff(kOutId, k * e, 0, {1}), aff(kInId, k * e, 0, {1}), {e});
        }
    } else {
        throw std::logic_error("micro: no plan for suite " + s);
    }
    return b.take();
}

// ---- Rows and statistics ------------------------------------------------------------------------

std::string ledger_rec::header()
{
    return "group\t" + clockdiag2::ledger_header();
}

std::string ledger_rec::format() const
{
    return std::to_string(group) + "\t" + clockdiag2::ledger_line(r, t_us);
}

per_unit unit_costs(const std::vector<ledger_row> &rows, const std::string &id, double units)
{
    std::set<std::pair<int, int>> flagged;
    for (const ledger_row &r : rows) {
        if (r.id == kRoundId) {
            flagged.insert({r.round, r.round_try});
        }
    }
    std::vector<double> cyc, ins;
    for (const ledger_row &r : rows) {
        if (r.id != id || !r.accepted || r.round < 0 || r.b.m == 0 ||
            flagged.count({r.round, r.round_try}) != 0) {
            continue;
        }
        const auto m = static_cast<double>(r.b.m);
        cyc.push_back(static_cast<double>(r.b.cycles) / m / units);
        ins.push_back(static_cast<double>(r.b.instructions) / m / units);
    }
    return {median_or_nan(cyc), median_or_nan(ins)};
}

std::string case_row::header()
{
    return case_spec::header() + "\tm\tT_ns\tT_unit_ns\tcycles_unit\tinstructions_unit\tstatus";
}

std::string case_row::format() const
{
    const char *status = !timed ? "not_run" : missing ? "missing" : "timed";
    return spec.format() + "\t" + num(m) + "\t" + real(T, 3) + "\t" + real(T_unit, 6) + "\t" +
           real(cyc_unit, 6) + "\t" + real(ins_unit, 6) + "\t" + status;
}

case_row measured_row(const case_spec &s, const cell &c, const std::vector<ledger_row> &rows)
{
    case_row r;
    r.spec = s;
    r.timed = true;
    r.m = c.m;
    r.missing = c.missing;
    const auto units = static_cast<double>(s.units);
    if (!c.missing) {
        r.T = c.T;
        r.T_unit = c.T / units;
        const per_unit pu = unit_costs(rows, s.id, units);
        r.cyc_unit = pu.cycles;
        r.ins_unit = pu.instructions;
    }
    return r;
}

bool incomplete(const std::vector<case_row> &rows, std::size_t cases)
{
    std::size_t present = 0;
    for (const case_row &r : rows) {
        present += r.timed && !r.missing ? 1 : 0;
    }
    return static_cast<double>(cases - std::min(present, cases)) >
           kIncompleteShare * static_cast<double>(cases);
}

std::string summary_header()
{
    return "suite\tcases\tmissing";
}

std::vector<std::string> summary_lines(const std::vector<case_spec> &cases,
                                       const std::vector<case_row> &rows, int still_flagged,
                                       int logical_batches)
{
    std::set<std::string> present;
    for (const case_row &r : rows) {
        if (r.timed && !r.missing) {
            present.insert(r.spec.id);
        }
    }
    std::vector<std::string> suites;
    std::map<std::string, std::pair<int, int>> counts; // cases, missing
    for (const case_spec &c : cases) {
        auto [it, fresh] = counts.try_emplace(c.suite, 0, 0);
        if (fresh) {
            suites.push_back(c.suite);
        }
        ++it->second.first;
        it->second.second += present.count(c.id) == 0 ? 1 : 0;
    }
    std::vector<std::string> out;
    for (const std::string &s : suites) {
        out.push_back(s + "\t" + std::to_string(counts[s].first) + "\t" +
                      std::to_string(counts[s].second));
    }
    const std::string share =
        logical_batches > 0 ? fmt(static_cast<double>(still_flagged) / logical_batches, 6) : kNA;
    out.push_back("# still_flagged_after_reruns\t" + std::to_string(still_flagged) +
                  "\tlogical_batches\t" + std::to_string(logical_batches) + "\tshare\t" + share);
    out.push_back(std::string("# incomplete\t") + (incomplete(rows, cases.size()) ? "1" : "0"));
    out.push_back(kNoVerdict);
    return out;
}

// ---- The driver ---------------------------------------------------------------------------------

command parse_args(const std::vector<std::string> &args, options &o)
{
    std::set<std::string> seen;
    bool list = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string &a = args[i];
        if (!seen.insert(a).second) {
            return command::usage;
        }
        if (a == "--list") {
            list = true;
        } else if (a == "--smoke") {
            o.smoke = true;
        } else if (i + 1 == args.size()) {
            return command::usage; // the options below take a value, and nothing else is known
        } else if (a == "--out") {
            o.out = args[++i];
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
    if (list) {
        return args.size() == 1 ? command::list : command::usage;
    }
    if (o.out.empty() || (o.smoke && seen.size() != 2)) {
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
    return kDefaultSeed + static_cast<std::uint64_t>(o.run) - 1;
}

namespace {

// fcp_aa's values in force with this session's seed and rounds, less those only fcp_aa uses.
aa::key_values values_of(const options &o, std::size_t cases)
{
    aa::run_settings run;
    run.seed = seed_of(o);
    run.max_load15 = o.max_load15;
    run.lengths = cases;
    run.lengths_sha256 = std::string(builtin_lengths_sha256());
    aa::key_values out;
    for (auto &kv : aa::values_in_force(session_of(o), run)) {
        if (kv.first == "lengths") {
            out.emplace_back("cases", kv.second);
        } else if (kv.first != "bootstrap_seed" && kv.first != "bootstrap_reps" &&
                   kv.first != "bound" && kv.first.rfind("coverage_", 0) != 0) {
            out.push_back(std::move(kv));
        }
    }
    return out;
}

} // namespace

aa::key_values config_head(const options &o, const std::vector<case_spec> &cases,
                           const std::vector<check> &checks, const host_facts &host,
                           const std::string &home)
{
    aa::key_values kv{{"tool", "fcp_micro"},
                      {"stage", "Stage A, docs/plan.md section 3; docs/stage-a.md"},
                      {"pass_fail", "none"},
                      {"mode", o.smoke ? "smoke" : "full"},
                      {"run", std::to_string(o.run)}};
    for (auto &v : values_of(o, cases.size())) {
        kv.push_back(std::move(v));
    }
    std::set<std::string> units;
    for (const case_spec &c : cases) {
        units.insert(c.unit);
    }
    kv.emplace_back("units", std::to_string(units.size()));
    kv.emplace_back("groups", std::to_string(groups_of(cases).size()));
    kv.emplace_back("group_max", std::to_string(kGroupMax));
    kv.emplace_back("header_rule", "a train or unlisted length of results/prereg/lengths.tsv");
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
            {"ended_utc", ended_utc},
            {"wall_s", fmt(wall_s, 3)},
            {"exit", std::to_string(exit)}};
}

int run_micro(const length_table &t, const options &o, const std::vector<case_spec> &cases,
              const std::string &home, std::uint64_t t_origin, const hooks &h, run_data &d)
{
    auto say = [&](const std::string &s) {
        if (h.say) {
            h.say(clockdiag::redact_home(s, home));
        }
    };
    auto stop = [&](int exit, const std::string &why) {
        say("fcp_micro: " + why);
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

    // The table, the cases, the run number, the build and the path, before anything else.
    if (!t.ok()) {
        return stop(2, "refusing to start: the lengths table does not parse");
    }
    const std::vector<std::vector<std::size_t>> groups = groups_of(cases);
    if (cases.empty() || groups.empty()) {
        return stop(2, "refusing to start: no case");
    }
    std::set<std::string> ids;
    for (const case_spec &c : cases) {
        if (c.group < 0 || !ids.insert(c.id).second) {
            return stop(2, "refusing to start: a case without a group, or an id twice");
        }
        if (c.is_plan() && !header_ok(t, c.n)) {
            return stop(2, "refusing to start: a case's n is not a train or unlisted length");
        }
        if (c.kind == "generic" && !header_ok(t, c.radix)) {
            return stop(2, "refusing to start: a generic radix is not a train or unlisted length");
        }
    }
    for (const std::vector<std::size_t> &g : groups) {
        if (g.empty() || g.size() > kGroupMax) {
            return stop(2, "refusing to start: a group is empty or holds more than " +
                               std::to_string(kGroupMax) + " cases");
        }
    }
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
    // A stop once the files exist: they say that no group was timed.
    auto stop_untimed = [&](int exit, const std::string &what) {
        d.summary.push_back({"# no group was timed: exit " + std::to_string(exit)});
        d.summary.push_back({kNoVerdict});
        h.flush(d);
        return stop(exit, what);
    };
    if (!h.config(config_head(o, cases, checks, h.host(), home))) {
        return stop_untimed(3, "cannot write config.tsv; nothing timed");
    }
    say(aa::values_line(values_of(o, cases.size())));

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
            return stop_untimed(5, what + "; no group timed");
        }
        say("fcp_micro: smoke: " + what + "; a full run stops here, smoke runs on");
    }
    h.flush(d);

    d.order.resize(groups.size());
    for (std::size_t g = 0; g < groups.size(); ++g) {
        d.order[g] = static_cast<int>(g);
    }
    shuffle(d.order, rng);
    int pos = 0;
    int exit = 0;
    for (int g : d.order) {
        const std::vector<std::size_t> &members = groups[static_cast<std::size_t>(g)];
        read_battery("group_start", ++pos, static_cast<std::uint64_t>(g));
        if (h.group_begin) {
            h.group_begin(g);
        }
        auto end_group = [&] {
            if (h.group_end) {
                h.group_end(g);
            }
        };
        std::map<std::string, std::uint64_t> n_of{{"sentinel", aa::kSentinelN}};
        for (std::size_t i : members) {
            n_of[cases[i].id] = cases[i].n;
        }
        std::vector<ledger_row> rows;
        length_result r;
        try {
            std::vector<candidate> cands;
            for (std::size_t i : members) {
                cands.push_back({cases[i].id, h.make_factory(cases[i]), 0});
            }
            r = run_length(
                0, cands, sentinel, base, cfg, rng,
                [&](const ledger_row &row) {
                    ledger_row out = row;
                    const auto it = n_of.find(row.id);
                    out.n = it != n_of.end() ? it->second : 0;
                    rows.push_back(out);
                    d.ledger.push_back({g, out, us(h.env.now())});
                },
                h.env);
        } catch (const std::exception &ex) {
            // A blob that could not be written or read back: the run stops here, with what the
            // ledger holds so far.
            end_group();
            say(std::string("fcp_micro: group ") + std::to_string(g) + ": " + ex.what());
            exit = 3;
            h.flush(d);
            break;
        }
        end_group();
        d.logical_batches += r.logical_batches;
        d.still_flagged += r.flagged_after_reruns + r.sentinel_flagged_after_reruns;
        int missing = 0;
        for (std::size_t k = 0; k < members.size(); ++k) {
            case_row row = measured_row(cases[members[k]], r.cells[k], rows);
            missing += row.missing ? 1 : 0;
            d.cases.push_back(std::move(row));
        }
        say(std::to_string(pos) + " group " + std::to_string(g) + "  " + cases[members[0]].unit +
            "  cases " + std::to_string(members.size()) + "  missing " + std::to_string(missing) +
            "  batch re-runs " + std::to_string(r.batch_reruns) + "  round re-runs " +
            std::to_string(r.round_reruns));
        h.flush(d);
    }

    read_battery("final", 0, 0);
    if (exit != 0) {
        d.summary.push_back({"# stopped before every group ran: exit " + std::to_string(exit)});
    }
    for (const std::string &line :
         summary_lines(cases, d.cases, d.still_flagged, d.logical_batches)) {
        d.summary.push_back({line});
    }
    h.flush(d);
    const std::vector<power_row> reads(d.power.begin() + 1, d.power.end());
    for (const std::string &line : battery_report_lines(summarise_battery(gate, reads))) {
        say(line);
    }
    std::size_t present = 0;
    for (const case_row &row : d.cases) {
        present += row.timed && !row.missing ? 1 : 0;
    }
    say("Stage A, no pass or fail: " + std::to_string(present) + " of " +
        std::to_string(cases.size()) + " cases present; incomplete " +
        (incomplete(d.cases, cases.size()) ? "1" : "0"));
    return exit;
}

std::vector<std::string> list_lines(const length_table &t)
{
    std::vector<std::string> out{case_spec::header()};
    for (const case_spec &c : grid(t)) {
        out.push_back(c.format());
    }
    return out;
}

} // namespace fcp::bench::micro
