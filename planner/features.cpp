// B2's features (features.hpp; docs/planners/b2.md section 2).
#include "features.hpp"

#include "builder.hpp"

#include <cmath>
#include <stdexcept>
#include <string>

namespace fcp::planner::model {

using namespace fcp::format;

namespace {

constexpr feature_info kInfo[kFeatures] = {
    {"k.r2.notw", "codelet", true},
    {"k.r2.twin", "codelet", true},
    {"k.r2.twout", "codelet", true},
    {"k.r3.notw", "codelet", true},
    {"k.r3.twin", "codelet", true},
    {"k.r3.twout", "codelet", true},
    {"k.r4.notw", "codelet", true},
    {"k.r4.twin", "codelet", true},
    {"k.r4.twout", "codelet", true},
    {"k.r5.notw", "codelet", true},
    {"k.r5.twin", "codelet", true},
    {"k.r5.twout", "codelet", true},
    {"k.r7.notw", "codelet", true},
    {"k.r7.twin", "codelet", true},
    {"k.r7.twout", "codelet", true},
    {"k.r8.notw", "codelet", true},
    {"k.r8.twin", "codelet", true},
    {"k.r8.twout", "codelet", true},
    {"k.r16.notw", "codelet", true},
    {"k.r16.twin", "codelet", true},
    {"k.r16.twout", "codelet", true},
    {"generic.terms", "generic", true},
    {"generic.elems", "generic", true},
    {"cmul", "glue", true},
    {"cadd", "glue", true},
    {"op", "dispatch", true},
    {"move", "memory", false},
    {"calls", "dispatch", false},
    {"scalar", "loop", false},
    {"staged", "loop", false},
    {"index", "re-indexing", false},
    {"index.far", "re-indexing", false},
    {"stride.2", "stride", false},
    {"stride.4", "stride", false},
    {"stride.16", "stride", false},
    {"conflict", "stride", false},
    {"tlb", "stride", false},
    {"bytes.l2", "memory", false},
    {"bytes.dram", "memory", false},
    {"table.bytes", "memory", false},
    {"twiddle", "twiddle", false},
};

// The product of an op's counts from dimension `from` up.
std::uint64_t product(const op &o, unsigned from)
{
    std::uint64_t v = 1;
    for (unsigned d = from; d < o.ndims; ++d) {
        v *= o.counts[d];
    }
    return v;
}

// The elements a slot spans: sum_d (count_d - 1) * stride_d + (e - 1) * inner + 1.
std::uint64_t span(const op &o, const slot &s, unsigned elems)
{
    if (s.kind == kSlotNone || elems == 0) {
        return 0;
    }
    std::uint64_t v = 1 + std::uint64_t{elems - 1} * s.inner;
    for (unsigned d = 0; d < o.ndims; ++d) {
        v += std::uint64_t{o.counts[d] - 1} * s.strides[d];
    }
    return v;
}

bool is_fourth_root(double re, double im)
{
    return (im == 0.0 && (re == 1.0 || re == -1.0)) || (re == 0.0 && (im == 1.0 || im == -1.0));
}

} // namespace

std::size_t codelet_feature(unsigned r, unsigned kind)
{
    for (std::size_t i = 0; i < kRadices.size(); ++i) {
        if (kRadices[i] == r && kind < 3) {
            return f_codelet_first + 3 * i + kind;
        }
    }
    throw std::invalid_argument("fcp::planner::model::codelet_feature: no codelet radix " +
                                std::to_string(r) + " kind " + std::to_string(kind));
}

std::span<const feature_info> features()
{
    return kInfo;
}

fvec &operator+=(fvec &a, const fvec &b)
{
    for (std::size_t f = 0; f < kFeatures; ++f) {
        a[f] += b[f];
    }
    return a;
}

op_shape bare(const op &o)
{
    op_shape s;
    s.op = o;
    s.same_slot = o.dst.kind == o.src.kind && o.dst.target == o.src.target &&
                  o.dst.off == o.src.off && o.dst.inner == o.src.inner &&
                  o.dst.strides == o.src.strides;
    for (slot *sl : {&s.op.dst, &s.op.src, &s.op.aux}) {
        sl->target = 0;
        sl->index = 0;
        sl->off = 0;
    }
    return s;
}

op_shape shape_of(const plan &p, std::size_t i)
{
    const op &o = p.ops.at(i);
    op_shape s = bare(o);
    if (o.opcode != kOpDft || (o.op_flags & (kDftTwIn | kDftTwOut)) == 0) {
        return s;
    }
    const table &t = p.tables.at(o.aux.target);
    std::array<std::uint32_t, kMaxDims> idx{};
    const std::uint64_t v = product(o, 0);
    for (std::uint64_t k = 0; k < v; ++k) {
        std::uint64_t pos = o.aux.off;
        for (unsigned d = 0; d < o.ndims; ++d) {
            pos += std::uint64_t{idx[d]} * o.aux.strides[d];
        }
        for (unsigned j = 0; j < o.radix; ++j) {
            const std::uint64_t q = pos + std::uint64_t{j} * o.aux.inner;
            s.trivial += is_fourth_root(t.re.at(q), t.im.at(q)) ? 1 : 0;
        }
        for (unsigned d = 0; d < o.ndims; ++d) { // the next index, innermost first
            if (++idx[d] < o.counts[d]) {
                break;
            }
            idx[d] = 0;
        }
    }
    return s;
}

std::vector<op_shape> shapes_of(const plan &p)
{
    std::vector<op_shape> out;
    out.reserve(p.ops.size());
    for (std::size_t i = 0; i < p.ops.size(); ++i) {
        out.push_back(shape_of(p, i));
    }
    return out;
}

std::uint64_t footprint_of(const op_shape &s)
{
    const op &o = s.op;
    unsigned e[3] = {};
    if (!op_schema(o.opcode, o.radix, o.op_flags, e)) {
        throw std::invalid_argument("fcp::planner::model::footprint_of: an invalid op");
    }
    std::uint64_t footprint = 0;
    const slot *data[2] = {&o.dst, &o.src};
    for (int k = 0; k < 2; ++k) {
        const slot &sl = *data[k];
        if (sl.kind != kSlotNone) {
            // 16 bytes of data per position, and 4 of index where the slot is indexed.
            footprint += (sl.kind == kSlotIndexed ? 20 : 16) * span(o, sl, e[k]);
        }
    }
    if (o.aux.kind != kSlotNone) {
        footprint += 16 * span(o, o.aux, e[2]);
    }
    return footprint;
}

fvec features_of(const op_shape &s, const feature_params &params)
{
    fvec f{};
    const op &o = s.op;
    unsigned e[3] = {};
    if (!op_schema(o.opcode, o.radix, o.op_flags, e)) {
        throw std::invalid_argument("fcp::planner::model::features_of: an invalid op");
    }
    const std::uint64_t v = product(o, 0);
    const std::uint64_t r = o.radix;
    const bool dft = o.opcode == kOpDft;
    const bool generic = dft && (o.op_flags & kDftGeneric) != 0;
    const unsigned tw = o.op_flags & (kDftTwIn | kDftTwOut);
    const bool staged =
        dft && (generic || o.dst.kind == kSlotIndexed || o.src.kind == kSlotIndexed);

    if (dft) {
        if (generic) {
            f[f_generic_terms] += r * r * v;
            f[f_generic_elems] += r * v;
        } else {
            f[codelet_feature(o.radix, tw == kDftTwIn ? 1 : tw == kDftTwOut ? 2 : 0)] += v;
        }
        if (staged && !generic) {
            f[f_staged] += r * v;
        }
        if (!staged) {
            f[f_calls] += product(o, 1);
            const auto inner0 = [&](const slot &sl) { return o.ndims > 0 ? sl.strides[0] : 0u; };
            const std::uint32_t as = inner0(o.aux);
            const bool vec = !s.same_slot && inner0(o.src) == 1 && inner0(o.dst) == 1 &&
                             (tw == 0 || as == 0 || as == 1);
            if (!vec) {
                f[f_scalar] += r * v;
            }
        }
        if (tw != 0) {
            f[f_twiddle] += r * v - s.trivial;
        }
    } else {
        f[f_op] += 1;
        if (o.opcode == kOpCmul) {
            f[f_cmul] += v;
        } else if (o.opcode == kOpAddb) {
            f[f_cadd] += v;
        } else {
            f[f_move] += v;
        }
    }

    // The data slots: re-indexing, strides, bytes moved.
    std::uint64_t moved = 0;
    const slot *data[2] = {&o.dst, &o.src};
    for (int k = 0; k < 2; ++k) {
        const slot &sl = *data[k];
        if (sl.kind == kSlotNone) {
            continue;
        }
        const std::uint64_t elems = std::uint64_t{e[k]} * v;
        const std::uint64_t sp = span(o, sl, e[k]);
        moved += 16 * elems;
        if (sl.kind == kSlotIndexed) {
            f[f_table_bytes] += 4 * sp;
            f[f_index] += elems;
            if (sp > params.far_elems) {
                f[f_index_far] += elems;
            }
            continue;
        }
        std::uint64_t stride = 0;
        if (dft && !staged) {
            stride = o.ndims > 0 ? sl.strides[0] : sl.inner;
        } else if (dft) {
            stride = sl.inner;
        } else {
            stride = o.ndims > 0 ? sl.strides[0] : 0;
        }
        if (stride >= 16) {
            f[f_stride16] += elems;
            if (stride % params.conflict_stride == 0) {
                f[f_conflict] += elems;
            }
            if (stride >= params.page_stride) {
                f[f_tlb] += elems;
            }
        } else if (stride >= 4) {
            f[f_stride4] += elems;
        } else if (stride >= 2) {
            f[f_stride2] += elems;
        }
    }
    if (o.aux.kind != kSlotNone && o.opcode != kOpAddb) { // a COMPLEX table; ADDB's AUX is a buffer
        f[f_table_bytes] += 16 * span(o, o.aux, e[2]);
    }
    const std::uint64_t footprint = footprint_of(s);
    if (footprint > params.l2_bytes) {
        f[f_bytes_l2] += moved;
    }
    if (footprint > params.dram_bytes) {
        f[f_bytes_dram] += moved;
    }
    return f;
}

fvec features_of(std::span<const op_shape> shapes, const feature_params &params)
{
    fvec f{};
    for (const op_shape &s : shapes) {
        f += features_of(s, params);
    }
    return f;
}

double cost(const theta &t, const fvec &phi)
{
    double c = 0.0;
    for (std::size_t f = 0; f < kFeatures; ++f) {
        c += t[f] * static_cast<double>(phi[f]);
    }
    return c;
}

void check_theta(const theta &t)
{
    for (std::size_t f = 0; f < kFeatures; ++f) {
        if (!std::isfinite(t[f]) || t[f] < 0.0) {
            throw std::invalid_argument("fcp::planner::model: coefficient " +
                                        std::string(kInfo[f].name) +
                                        " is not a finite number >= 0");
        }
    }
}

} // namespace fcp::planner::model
