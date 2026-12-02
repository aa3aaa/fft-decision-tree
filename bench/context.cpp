#include "context.hpp"

#include "fcp/planner.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace fcp::bench::context {

namespace {

using format::kMaxDims;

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

// The statistics, the files' lines and the driver are stubs still.

std::string pass_row::static_header()
{
    return "";
}

std::string pass_row::header()
{
    return "";
}

std::string pass_row::static_format() const
{
    return "";
}

std::string pass_row::format() const
{
    return "";
}

std::string id_of(int, const char *)
{
    return "";
}

per_butterfly butterfly_costs(const std::vector<ledger_row> &, const std::string &, double)
{
    return {};
}

pass_row measured_row(const pass_spec &, const length_result &, const std::vector<ledger_row> &)
{
    return {};
}

std::string null_stat::line() const
{
    return "";
}

null_stat summarise_null(const std::vector<pass_row> &)
{
    return {};
}

std::string group_row::header()
{
    return "";
}

std::string group_row::format() const
{
    return "";
}

std::vector<group_row> summarise(const std::vector<pass_row> &)
{
    return {};
}

bool incomplete(const std::vector<pass_row> &)
{
    return false;
}

std::vector<std::string> summary_lines(const std::vector<pass_row> &, int, int)
{
    return {};
}

command parse_args(const std::vector<std::string> &, options &)
{
    return command::usage;
}

session_config session_of(const options &)
{
    return {};
}

std::vector<std::uint64_t> parents_of(const length_table &, const options &)
{
    return {};
}

aa::key_values config_head(const options &, const pass_counts &, const std::vector<check> &,
                           const host_facts &, const std::string &)
{
    return {};
}

aa::key_values config_tail(const run_data &, const std::string &, double, int)
{
    return {};
}

int run_context(const length_table &, const options &, const std::string &, std::uint64_t,
                const hooks &, run_data &)
{
    return 0;
}

std::vector<std::string> list_lines(const length_table &, bool,
                                    const std::function<format::plan(std::uint64_t)> &)
{
    return {};
}

} // namespace fcp::bench::context
