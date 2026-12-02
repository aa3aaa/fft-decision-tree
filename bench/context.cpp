#include "context.hpp"

#include "fcp/planner.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <stdexcept>
#include <utility>

namespace fcp::bench::context {

namespace {

using clockdiag::fmt;
using format::kMaxDims;

const std::string kNA = "NA";
constexpr const char *kNoVerdict = "# exploratory, no pass or fail";

double median_or_nan(const std::vector<double> &v)
{
    return v.empty() ? kNaN : median(v); // the harness's median of nothing is 0
}

bool twiddled(const format::op &o)
{
    return (o.op_flags & format::kDftTwIn) != 0;
}

// The last AUX element that o reads, counted from its first.
std::uint64_t aux_reach(const format::op &o)
{
    std::uint64_t last = std::uint64_t{o.aux.inner} * (o.radix - 1u);
    for (std::size_t d = 0; d < kMaxDims; ++d) {
        last += std::uint64_t{o.aux.strides[d]} * (std::max(o.counts[d], 1u) - 1);
    }
    return last;
}

// Whether o's AUX is what its flag says: none, or an AFFINE slice inside a COMPLEX table.
bool aux_ok(const format::plan &p, const format::op &o)
{
    if (!twiddled(o)) {
        return o.aux.kind == format::kSlotNone;
    }
    return o.aux.kind == format::kSlotAffine && o.aux.target < p.tables.size() &&
           p.tables[o.aux.target].kind == format::kTabComplex &&
           o.aux.off + aux_reach(o) < p.tables[o.aux.target].len();
}

// Whether the op's invocations have n elements in all.
bool covers(const format::op &o, std::uint64_t n)
{
    std::uint64_t elems = o.radix;
    for (std::uint32_t c : o.counts) {
        elems *= c;
        if (elems == 0 || elems > n) {
            return false;
        }
    }
    return elems == n;
}

// The op record of "ctx": the parent's, but for the buffers and the place of its twiddles.
format::op ctx_op(const format::op &parent)
{
    format::op o = parent;
    o.src.target = format::kInId;
    o.dst.target = format::kOutId;
    if (twiddled(o)) {
        o.aux.target = 0;
        o.aux.off = 0;
    }
    return o;
}

// The op record of "unit", from ctx's, whose fourth loop is free.
format::op unit_op(const format::op &ctx)
{
    const std::uint32_t r = ctx.radix;
    const std::uint32_t v = ctx.counts[0];
    const std::uint32_t b = block_of(v, r);
    // The loops (B, V / B, c1, c2) and their strides. Every product is at most n.
    const std::array<std::uint32_t, kMaxDims> counts{b, v / b, ctx.counts[1], ctx.counts[2]};
    const std::array<std::uint32_t, kMaxDims> data{1, r * b, r * v, r * v * ctx.counts[1]};
    const std::array<std::uint32_t, kMaxDims> aux{ctx.aux.strides[0], ctx.aux.strides[0] * b,
                                                  ctx.aux.strides[1], ctx.aux.strides[2]};
    format::op o = ctx;
    o.ndims = 0;
    o.counts = {1, 1, 1, 1};
    for (format::slot *s : {&o.src, &o.dst}) {
        s->off = 0;
        s->inner = b;
        s->strides = {};
    }
    o.aux.strides = {};
    // Canonical form (docs/format.md section 2): no loop of count 1.
    for (std::size_t d = 0; d < kMaxDims; ++d) {
        if (counts[d] == 1) {
            continue;
        }
        o.counts[o.ndims] = counts[d];
        o.src.strides[o.ndims] = data[d];
        o.dst.strides[o.ndims] = data[d];
        o.aux.strides[o.ndims] = aux[d];
        ++o.ndims;
    }
    return o;
}

} // namespace

const char *name(refusal r)
{
    switch (r) {
    case refusal::none:
        return "none";
    case refusal::table:
        return "table";
    case refusal::parent_test:
        return "parent_test";
    case refusal::parent_stress:
        return "parent_stress";
    case refusal::parent_unlisted:
        return "parent_unlisted";
    case refusal::parent_not_smooth:
        return "parent_not_smooth";
    case refusal::multi_op:
        return "multi_op";
    case refusal::bad_index:
        return "bad_index";
    case refusal::opcode:
        return "opcode";
    case refusal::generic:
        return "generic";
    case refusal::tw_out:
        return "tw_out";
    case refusal::radix:
        return "radix";
    case refusal::indexed:
        return "indexed";
    case refusal::same_buffer:
        return "same_buffer";
    case refusal::partial:
        return "partial";
    case refusal::whole_plan:
        return "whole_plan";
    case refusal::dims:
        return "dims";
    }
    return "?";
}

refusal refuse_parent(const length_table &t, std::uint64_t n)
{
    if (!t.ok()) {
        return refusal::table;
    }
    switch (t.of(n)) {
    case split::train:
        return planner::is_smooth7(n) ? refusal::none : refusal::parent_not_smooth;
    case split::test_a:
    case split::test_b:
        return refusal::parent_test;
    case split::stress:
        return refusal::parent_stress;
    case split::unlisted:
        break;
    }
    return refusal::parent_unlisted;
}

refusal refuse_node(const length_table &t, const format::plan &parent, node_ref node)
{
    if (const refusal r = refuse_parent(t, parent.n); r != refusal::none) {
        return r;
    }
    if (node.n_ops != 1) {
        return refusal::multi_op;
    }
    if (node.first_op >= parent.ops.size()) {
        return refusal::bad_index;
    }
    const format::op &o = parent.ops[node.first_op];
    if (o.opcode != format::kOpDft) {
        return refusal::opcode;
    }
    if ((o.op_flags & format::kDftGeneric) != 0) {
        return refusal::generic;
    }
    if ((o.op_flags & format::kDftTwOut) != 0) {
        return refusal::tw_out;
    }
    if (std::find(kCodeletRadices.begin(), kCodeletRadices.end(), o.radix) ==
        kCodeletRadices.end()) {
        return refusal::radix;
    }
    if (o.src.kind != format::kSlotAffine || o.dst.kind != format::kSlotAffine ||
        !aux_ok(parent, o)) {
        return refusal::indexed;
    }
    if (o.src.target == o.dst.target) {
        return refusal::same_buffer;
    }
    if (o.src.off != 0 || o.dst.off != 0 || !covers(o, parent.n)) {
        return refusal::partial;
    }
    if (o.radix == parent.n) {
        return refusal::whole_plan;
    }
    return o.ndims > 3 ? refusal::dims : refusal::none;
}

std::uint32_t block_of(std::uint32_t v, std::uint32_t r)
{
    for (std::uint32_t b = std::min(v, kMaxRun / r); b > 1; --b) {
        if (v % b == 0) {
            return b;
        }
    }
    return 1;
}

format::plan in_parent_plan(const format::plan &parent, std::size_t op)
{
    const refusal why = refuse_node(length_table::builtin(), parent, node_ref{op, 1});
    if (why != refusal::none) {
        throw std::logic_error(std::string("context: the gate refuses this node: ") + name(why));
    }
    const format::op &o = parent.ops[op];
    format::plan p;
    p.n = parent.n;
    p.flags = parent.flags & format::kFlagInverse;
    p.buffers = {{format::kBufIn, p.n, 0}, {format::kBufOut, p.n, 0}};
    if (twiddled(o)) {
        const format::table &from = parent.tables[o.aux.target];
        const auto lo = static_cast<std::ptrdiff_t>(o.aux.off);
        const auto end = lo + static_cast<std::ptrdiff_t>(aux_reach(o)) + 1;
        format::table slice;
        slice.re.assign(from.re.begin() + lo, from.re.begin() + end);
        slice.im.assign(from.im.begin() + lo, from.im.begin() + end);
        p.tables.push_back(std::move(slice));
    }
    p.ops.push_back(ctx_op(o));
    return p;
}

format::plan unit_plan(const format::plan &ctx)
{
    const refusal why = refuse_node(length_table::builtin(), ctx, node_ref{0, 1});
    if (why != refusal::none || ctx.ops.size() != 1 || ctx.ops[0] != ctx_op(ctx.ops[0])) {
        throw std::logic_error("context: unit_plan needs a plan from in_parent_plan");
    }
    format::plan p = ctx;
    p.ops[0] = unit_op(ctx.ops[0]);
    return p;
}

bool vector_loop(const format::op &o)
{
    return o.src.strides[0] == 1 && o.dst.strides[0] == 1 &&
           (o.aux.kind == format::kSlotNone || o.aux.strides[0] <= 1);
}

blob_ptr make_blob(const length_table &t, const format::plan &p, std::uint64_t parent_n)
{
    auto blob = std::make_shared<std::vector<std::uint8_t>>(format::serialize(p));
    // n as the core will read it: a little-endian u32 at byte 16 of the header (docs/format.md).
    std::uint64_t n = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        n |= std::uint64_t{blob->at(16 + i)} << (8 * i);
    }
    if (n != parent_n || refuse_parent(t, n) != refusal::none) {
        throw std::logic_error("context: a blob whose length is not its train parent's");
    }
    return blob;
}

const char *name(pass_status s)
{
    switch (s) {
    case pass_status::timed:
        return "timed";
    case pass_status::identical:
        return "identical";
    case pass_status::radix8_unit_off:
        return "radix8_unit_off";
    case pass_status::refused:
        return "refused";
    }
    return "?";
}

std::vector<std::uint64_t> default_parents(const length_table &t)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t n = 1; t.ok() && n <= std::uint64_t{1} << 20; ++n) {
        if (refuse_parent(t, n) == refusal::none) {
            out.push_back(n);
        }
    }
    return out;
}

std::vector<pass_spec> passes_of(const length_table &t, const format::plan &parent,
                                 bool radix8_unit, bool with_blobs)
{
    std::vector<pass_spec> out;
    for (std::size_t k = 0; k < parent.ops.size(); ++k) {
        pass_spec s;
        s.n = parent.n;
        s.pass = static_cast<int>(k) + 1;
        s.passes = static_cast<int>(parent.ops.size());
        s.why = refuse_node(t, parent, node_ref{k, 1});
        s.ctx = parent.ops[k];
        if (s.why == refusal::none) {
            s.ctx = ctx_op(parent.ops[k]);
            s.unit = unit_op(s.ctx);
            s.block = block_of(s.ctx.counts[0], s.ctx.radix);
            s.vector_ctx = vector_loop(s.ctx);
            // The two plans have the same buffers and table, so equal ops are equal bytes.
            s.status = s.ctx == s.unit                    ? pass_status::identical
                       : s.ctx.radix == 8 && !radix8_unit ? pass_status::radix8_unit_off
                                                          : pass_status::timed;
        }
        if (with_blobs && s.status == pass_status::timed) {
            const format::plan ctx = in_parent_plan(parent, k);
            s.ctx_blob = make_blob(t, ctx, parent.n);
            s.unit_blob = make_blob(t, unit_plan(ctx), parent.n);
        }
        out.push_back(std::move(s));
    }
    return out;
}

int twin_pass(const std::vector<pass_spec> &parent, std::size_t rank)
{
    std::vector<int> timed;
    for (const pass_spec &s : parent) {
        if (s.status == pass_status::timed) {
            timed.push_back(s.pass);
        }
    }
    return timed.empty() ? 0 : timed[rank % timed.size()];
}

void pass_counts::add(const std::vector<pass_spec> &parent)
{
    const int before = timed;
    for (const pass_spec &s : parent) {
        ++passes;
        timed += s.status == pass_status::timed ? 1 : 0;
        identical += s.status == pass_status::identical ? 1 : 0;
        radix8_off += s.status == pass_status::radix8_unit_off ? 1 : 0;
        refused += s.status == pass_status::refused ? 1 : 0;
    }
    ++parents;
    parents_timed += timed > before ? 1 : 0;
}

// ---- Rows and statistics ------------------------------------------------------------------------

std::string pass_row::static_header()
{
    return "n\tband\tpass\tpasses\tradix\ttw\tstatus\treason\tcounts\tsrc_inner\tsrc_s0\t"
           "dst_inner\tdst_s0\taux_inner\taux_s0\tpath_ctx\tblock";
}

std::string pass_row::header()
{
    return static_header() + "\tm_ctx\tm_unit\tT_ctx_ns\tT_unit_ns\tratio\tc\tcyc_ctx\tcyc_unit\t"
                             "ins_ctx\tins_unit\ttwin_T_ns\tnull_a\tmissing";
}

std::string pass_row::static_format() const
{
    const format::op &o = spec.ctx;
    const bool tw = twiddled(o);
    const bool refused = spec.status == pass_status::refused;
    std::string counts;
    for (std::size_t d = 0; d < std::min<std::size_t>(o.ndims, kMaxDims); ++d) {
        counts += (d == 0 ? "" : ",") + std::to_string(o.counts[d]);
    }
    std::string out;
    for (const std::string &f :
         {std::to_string(spec.n), std::to_string(clockdiag::band(spec.n)),
          std::to_string(spec.pass), std::to_string(spec.passes), std::to_string(o.radix),
          std::string(tw ? "in" : "none"), std::string(name(spec.status)),
          std::string(name(spec.why)), counts.empty() ? std::string("1") : counts,
          std::to_string(o.src.inner), std::to_string(o.src.strides[0]),
          std::to_string(o.dst.inner), std::to_string(o.dst.strides[0]),
          tw ? std::to_string(o.aux.inner) : kNA, tw ? std::to_string(o.aux.strides[0]) : kNA,
          refused           ? kNA
          : spec.vector_ctx ? std::string("vector")
                            : std::string("general"),
          refused ? kNA : std::to_string(spec.block)}) {
        out += (out.empty() ? "" : "\t") + f;
    }
    return out;
}

std::string pass_row::format() const
{
    auto m = [](std::uint64_t v) { return v == 0 ? kNA : std::to_string(v); };
    std::string out = static_format();
    for (const std::string &f :
         {m(m_ctx), m(m_unit), fmt(T_ctx, 3), fmt(T_unit, 3), fmt(std::exp(c), 5), fmt(c, 6),
          fmt(cyc_ctx, 3), fmt(cyc_unit, 3), fmt(ins_ctx, 3), fmt(ins_unit, 3), fmt(T_twin, 3),
          fmt(null_a, 6),
          spec.status == pass_status::timed ? std::string(missing ? "1" : "0") : kNA}) {
        out += "\t" + f;
    }
    return out;
}

std::string id_of(int pass, const char *side)
{
    return "p" + std::to_string(pass) + "." + side;
}

per_butterfly butterfly_costs(const std::vector<ledger_row> &rows, const std::string &id,
                              double butterflies)
{
    std::set<std::pair<int, int>> rerun; // the round tries that were run again
    for (const ledger_row &r : rows) {
        if (r.id == "round") {
            rerun.insert({r.round, r.round_try});
        }
    }
    std::vector<double> cycles, instructions;
    for (const ledger_row &r : rows) {
        if (r.id != id || !r.accepted || r.b.m == 0 || rerun.count({r.round, r.round_try}) != 0) {
            continue;
        }
        const double calls = static_cast<double>(r.b.m) * butterflies;
        cycles.push_back(static_cast<double>(r.b.cycles) / calls);
        instructions.push_back(static_cast<double>(r.b.instructions) / calls);
    }
    return {median_or_nan(cycles), median_or_nan(instructions)};
}

pass_row measured_row(const pass_spec &s, const length_result &r,
                      const std::vector<ledger_row> &rows)
{
    pass_row out;
    out.spec = s;
    out.spec.ctx_blob.reset();
    out.spec.unit_blob.reset();
    const double butterflies = static_cast<double>(s.n) / s.ctx.radix;
    auto time_of = [&](const char *side, std::uint64_t *m) {
        for (const cell &c : r.cells) {
            if (c.id == id_of(s.pass, side)) {
                if (m != nullptr) {
                    *m = c.m;
                }
                return c.missing ? kNaN : c.T;
            }
        }
        return kNaN;
    };
    out.T_ctx = time_of("ctx", &out.m_ctx);
    out.T_unit = time_of("unit", &out.m_unit);
    out.T_twin = time_of("twin", nullptr);
    out.c = std::log(out.T_ctx) - std::log(out.T_unit);
    out.null_a = std::log(out.T_twin) - std::log(out.T_ctx);
    out.missing = std::isnan(out.c);
    if (!std::isnan(out.T_ctx)) {
        const per_butterfly b = butterfly_costs(rows, id_of(s.pass, "ctx"), butterflies);
        out.cyc_ctx = b.cycles;
        out.ins_ctx = b.instructions;
    }
    if (!std::isnan(out.T_unit)) {
        const per_butterfly b = butterfly_costs(rows, id_of(s.pass, "unit"), butterflies);
        out.cyc_unit = b.cycles;
        out.ins_unit = b.instructions;
    }
    return out;
}

null_stat summarise_null(const std::vector<pass_row> &rows)
{
    null_stat n;
    double sum = 0, sum_abs = 0, max_abs = 0;
    for (const pass_row &r : rows) {
        if (std::isnan(r.null_a)) {
            continue;
        }
        ++n.count;
        sum += r.null_a;
        sum_abs += std::abs(r.null_a);
        max_abs = std::max(max_abs, std::abs(r.null_a));
    }
    if (n.count > 0) {
        n.mean = sum / n.count;
        n.mean_abs = sum_abs / n.count;
        n.max_abs = max_abs;
    }
    return n;
}

std::string null_stat::line() const
{
    if (count == 0) {
        return "null: no twin was timed";
    }
    return "null: " + std::to_string(count) + " twins, mean a " + fmt(mean, 6) + ", mean |a| " +
           fmt(mean_abs, 6) + ", max |a| " + fmt(max_abs, 6);
}

std::string group_row::header()
{
    return "group\tkey\tpasses\tpresent\tratio_median\tratio_geomean\tratio_min\tratio_max\t"
           "ins_ratio_median\tabove_null\tbelow_null";
}

std::string group_row::format() const
{
    auto count = [](int v) { return v < 0 ? kNA : std::to_string(v); };
    return group + "\t" + key + "\t" + std::to_string(passes) + "\t" + std::to_string(present) +
           "\t" + fmt(ratio_median, 5) + "\t" + fmt(ratio_geomean, 5) + "\t" + fmt(ratio_min, 5) +
           "\t" + fmt(ratio_max, 5) + "\t" + fmt(ins_ratio_median, 5) + "\t" + count(above_null) +
           "\t" + count(below_null);
}

std::vector<group_row> summarise(const std::vector<pass_row> &rows)
{
    const double a = summarise_null(rows).max_abs;
    std::vector<group_row> out;
    auto add = [&](const char *group, const std::string &key, auto in_group) {
        group_row g;
        g.group = group;
        g.key = key;
        std::vector<double> ratios, ins;
        double sum_c = 0;
        int above = 0, below = 0;
        for (const pass_row &r : rows) {
            if (r.spec.status != pass_status::timed || !in_group(r.spec)) {
                continue;
            }
            ++g.passes;
            if (r.missing) {
                continue;
            }
            ++g.present;
            ratios.push_back(std::exp(r.c));
            ins.push_back(r.ins_ctx / r.ins_unit);
            sum_c += r.c;
            above += r.c > a ? 1 : 0;
            below += r.c < -a ? 1 : 0;
        }
        g.ratio_median = median_or_nan(ratios);
        g.ins_ratio_median = median_or_nan(ins);
        if (g.present > 0) {
            g.ratio_geomean = std::exp(sum_c / g.present);
            g.ratio_min = *std::min_element(ratios.begin(), ratios.end());
            g.ratio_max = *std::max_element(ratios.begin(), ratios.end());
        }
        if (!std::isnan(a)) {
            g.above_null = above;
            g.below_null = below;
        }
        out.push_back(std::move(g));
    };
    add("path", "same", [](const pass_spec &s) { return s.vector_ctx; });
    add("path", "changed", [](const pass_spec &s) { return !s.vector_ctx; });
    for (int b = 0; b < 4; ++b) {
        add("band", std::to_string(b),
            [b](const pass_spec &s) { return s.vector_ctx && clockdiag::band(s.n) == b; });
    }
    add("position", "first", [](const pass_spec &s) { return s.pass == 1; });
    add("position", "middle", [](const pass_spec &s) { return s.pass > 1 && s.pass < s.passes; });
    add("position", "last", [](const pass_spec &s) { return s.pass > 1 && s.pass == s.passes; });
    for (unsigned r : kCodeletRadices) {
        for (const bool tw : {false, true}) {
            add("kernel", std::to_string(r) + (tw ? "/in" : "/none"),
                [r, tw](const pass_spec &s) { return s.ctx.radix == r && twiddled(s.ctx) == tw; });
        }
    }
    return out;
}

bool incomplete(const std::vector<pass_row> &rows)
{
    int timed = 0, missing = 0;
    for (const pass_row &r : rows) {
        timed += r.spec.status == pass_status::timed ? 1 : 0;
        missing += r.missing ? 1 : 0;
    }
    return missing > kIncompleteShare * timed;
}

std::vector<std::string> summary_lines(const std::vector<pass_row> &rows, int still_flagged,
                                       int logical_batches)
{
    std::vector<std::string> out;
    for (const group_row &g : summarise(rows)) {
        out.push_back(g.format());
    }
    out.push_back("# " + summarise_null(rows).line());
    out.push_back("# still flagged after their re-runs: " + std::to_string(still_flagged) + " of " +
                  std::to_string(logical_batches) + " logical batches (information)");
    out.push_back(std::string("# incomplete ") + (incomplete(rows) ? "1" : "0"));
    out.emplace_back(kNoVerdict);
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
        } else if (a == "--radix8-unit") {
            o.radix8_unit = true;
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
        return args.size() == 1 + seen.count("--radix8-unit") ? command::list : command::usage;
    }
    if (o.out.empty() || (o.smoke && seen.size() != 2)) {
        return command::usage;
    }
    return command::run;
}

session_config session_of(const options &o)
{
    session_config cfg;
    if (o.smoke) {
        cfg.rounds = kSmokeRounds;
    }
    return cfg;
}

std::uint64_t seed_of(const options &o)
{
    return kDefaultSeed + static_cast<std::uint64_t>(o.run) - 1;
}

std::vector<std::uint64_t> parents_of(const length_table &t, const options &o)
{
    if (o.smoke) {
        return {kSmokeParents.begin(), kSmokeParents.end()};
    }
    return default_parents(t);
}

namespace {

// fcp_aa's values in force with this session's seed, less those only fcp_aa uses.
aa::key_values values_of(const options &o, const pass_counts &counts)
{
    aa::run_settings run;
    run.seed = seed_of(o);
    run.max_load15 = o.max_load15;
    run.lengths = static_cast<std::size_t>(counts.parents_timed);
    run.lengths_sha256 = std::string(builtin_lengths_sha256());
    aa::key_values out;
    for (auto &kv : aa::values_in_force(session_of(o), run)) {
        if (kv.first != "bootstrap_seed" && kv.first != "bootstrap_reps" && kv.first != "bound" &&
            kv.first.rfind("coverage_", 0) != 0) {
            out.push_back(std::move(kv));
        }
    }
    return out;
}

} // namespace

aa::key_values config_head(const options &o, const pass_counts &counts,
                           const std::vector<check> &checks, const host_facts &host,
                           const std::string &home)
{
    aa::key_values kv{{"tool", "fcp_context"},
                      {"test", "context matters, docs/plan.md M2 row; docs/context-test.md"},
                      {"exploratory", "yes"},
                      {"pass_fail", "none"},
                      {"mode", o.smoke ? "smoke" : "full"},
                      {"run", std::to_string(o.run)}};
    for (auto &v : values_of(o, counts)) {
        kv.push_back(std::move(v));
    }
    kv.emplace_back("parents", std::to_string(counts.parents));
    kv.emplace_back("parents_timed", std::to_string(counts.parents_timed));
    kv.emplace_back("max_run", std::to_string(kMaxRun));
    kv.emplace_back("radix8_unit", o.radix8_unit ? "1" : "0");
    kv.emplace_back("twin_rule", "a second instance of the ctx of the parent's timed pass number "
                                 "rank mod (its timed passes), both from 0, rank over the timed "
                                 "parents ascending; its ctx's m");
    kv.emplace_back("passes", std::to_string(counts.passes));
    kv.emplace_back("passes_timed", std::to_string(counts.timed));
    kv.emplace_back("passes_identical", std::to_string(counts.identical));
    kv.emplace_back("passes_radix8_off", std::to_string(counts.radix8_off));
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
    for (std::uint64_t n : d.order) {
        order += (order.empty() ? "" : ",") + std::to_string(n);
    }
    return {{"parent_order", order.empty() ? kNA : order},
            {"sentinel_m", std::to_string(d.sp.ref.sentinel_m)},
            {"sentinel_ns", fmt(d.sp.ref.sentinel_ns, 3)},
            {"reference_frequency_hz", fmt(d.sp.ref.frequency_hz, 0)},
            {"ended_utc", ended_utc},
            {"wall_s", fmt(wall_s, 3)},
            {"exit", std::to_string(exit)}};
}

int run_context(const length_table &t, const options &o, const std::string &home,
                std::uint64_t t_origin, const hooks &h, run_data &d)
{
    auto say = [&](const std::string &s) {
        if (h.say) {
            h.say(clockdiag::redact_home(s, home));
        }
    };
    auto stop = [&](int exit, const std::string &why) {
        say("fcp_context: " + why);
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

    // The lengths, the run number, the build and the path, before anything else.
    if (!t.ok()) {
        return stop(2, "refusing to start: the lengths table does not parse");
    }
    const std::vector<std::uint64_t> parents = parents_of(t, o);
    if (parents.empty()) {
        return stop(2, "refusing to start: no parent");
    }
    for (std::uint64_t n : parents) {
        if (const refusal r = refuse_parent(t, n); r != refusal::none) {
            return stop(2, "refusing to start: a parent is refused (" + std::string(name(r)) + ")");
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
    const std::string real = h.resolve ? h.resolve(o.out) : std::string();
    if (!real.empty() && !clockdiag::out_dir_ok(mode, real, &why)) {
        return stop(2, "refusing --out " + o.out + " (it resolves to " + real + "): " + why);
    }
    if (!h.files_absent(why)) {
        return stop(8, why + " (results are never overwritten); nothing created");
    }

    // What there is to time. n = 16 has one pass, so it has a row and no place in the order.
    std::vector<std::uint64_t> timed;
    std::vector<pass_row> untimed_rows;
    for (std::uint64_t n : parents) {
        const format::plan p = h.parent_plan(n);
        if (p.n != n) {
            return stop(2, "refusing to start: a parent's plan has another length");
        }
        const std::vector<pass_spec> specs = passes_of(t, p, o.radix8_unit, false);
        const int before = d.counts.parents_timed;
        d.counts.add(specs);
        if (d.counts.parents_timed > before) {
            timed.push_back(n);
            continue;
        }
        for (const pass_spec &s : specs) {
            untimed_rows.emplace_back().spec = s;
        }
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
    gate_row.threads = h.threads(); // as fcp_aa's gate row has it
    d.power.push_back(gate_row);
    // A stop once the files exist: they say that no parent was timed.
    auto stop_untimed = [&](int exit, const std::string &what) {
        d.summary.push_back({"# no parent was timed: exit " + std::to_string(exit)});
        d.summary.push_back({kNoVerdict});
        h.flush(d);
        return stop(exit, what);
    };
    if (!h.config(config_head(o, d.counts, checks, h.host(), home))) {
        return stop_untimed(3, "cannot write config.tsv; nothing timed");
    }
    say(aa::values_line(values_of(o, d.counts)));

    // fcp_aa's steps: the rng, the spin, the sentinel's preflight and the reference guard.
    const session_config cfg = session_of(o);
    ref::SplitMix64 rng(seed_of(o));
    h.env.spin(aa::kRefWarmS);
    candidate sentinel{
        "sentinel", h.make_factory(make_blob(t, h.parent_plan(aa::kSentinelN), aa::kSentinelN)), 0};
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
            return stop_untimed(5, what + "; no parent timed");
        }
        say("fcp_context: smoke: " + what + "; a full run stops here, smoke runs on");
    }
    d.passes = untimed_rows;
    h.flush(d);

    d.order = timed;
    shuffle(d.order, rng);
    int pos = 0;
    for (std::uint64_t n : d.order) {
        read_battery("length_start", ++pos, n);
        // The parent's plan goes away here; its passes' blobs go away at the end of this turn.
        const std::vector<pass_spec> specs =
            passes_of(t, h.parent_plan(n), o.radix8_unit, /*with_blobs=*/true);
        const auto rank =
            static_cast<std::size_t>(std::find(timed.begin(), timed.end(), n) - timed.begin());
        const int twin_of = twin_pass(specs, rank);
        std::vector<candidate> cands;
        candidate twin;
        for (const pass_spec &s : specs) {
            if (s.status != pass_status::timed) {
                continue;
            }
            for (const bool ctx : {true, false}) {
                candidate c{id_of(s.pass, ctx ? "ctx" : "unit"),
                            h.make_factory(ctx ? s.ctx_blob : s.unit_blob), 0};
                c.m = probe_after_pause(c, rng, cfg, h.env);
                if (ctx && s.pass == twin_of) {
                    twin = {id_of(s.pass, "twin"), h.make_factory(s.ctx_blob), c.m};
                }
                cands.push_back(std::move(c));
            }
        }
        cands.push_back(std::move(twin));
        std::vector<ledger_row> rows;
        const length_result r = run_length(
            n, cands, sentinel, base, cfg, rng,
            [&](const ledger_row &row) {
                rows.push_back(row);
                d.ledger.push_back({row, us(h.env.now())});
            },
            h.env);
        d.logical_batches += r.logical_batches;
        d.still_flagged += r.flagged_after_reruns + r.sentinel_flagged_after_reruns;
        int missing = 0;
        for (const pass_spec &s : specs) {
            pass_row row;
            row.spec = s;
            if (s.status == pass_status::timed) {
                row = measured_row(s, r, rows);
            }
            missing += row.missing ? 1 : 0;
            d.passes.push_back(std::move(row));
        }
        say(std::to_string(pos) + " n " + std::to_string(n) + "  timed passes " +
            std::to_string(cands.size() / 2) + "  missing " + std::to_string(missing) +
            "  batch re-runs " + std::to_string(r.batch_reruns) + "  round re-runs " +
            std::to_string(r.round_reruns));
        h.flush(d);
    }

    read_battery("final", 0, 0);
    for (const std::string &line : summary_lines(d.passes, d.still_flagged, d.logical_batches)) {
        d.summary.push_back({line});
    }
    h.flush(d);
    const std::vector<power_row> reads(d.power.begin() + 1, d.power.end());
    for (const std::string &line : battery_report_lines(summarise_battery(gate, reads))) {
        say(line);
    }
    const std::vector<group_row> groups = summarise(d.passes);
    say("exploratory, no pass or fail; " + group_row::header());
    say(groups[0].format());
    say(groups[1].format());
    say(summarise_null(d.passes).line());
    return 0;
}

std::vector<std::string> list_lines(const length_table &t, bool radix8_unit,
                                    const std::function<format::plan(std::uint64_t)> &parent_plan)
{
    std::vector<std::string> out{pass_row::static_header()};
    for (std::uint64_t n : default_parents(t)) {
        for (pass_spec &s : passes_of(t, parent_plan(n), radix8_unit, false)) {
            pass_row r;
            r.spec = std::move(s);
            out.push_back(r.static_format());
        }
    }
    return out;
}

} // namespace fcp::bench::context
