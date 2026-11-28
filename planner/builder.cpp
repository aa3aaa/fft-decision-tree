#include "builder.hpp"

#include "fcp/planner.hpp"
#include "fcp/planner/errors.hpp"

#include <algorithm>
#include <stdexcept>
#include <string>

namespace fcp::planner {

using namespace fcp::format;

bool is_fixed_radix(unsigned r)
{
    return std::find(std::begin(kFixedRadices), std::end(kFixedRadices), r) !=
           std::end(kFixedRadices);
}

bool op_schema(std::uint8_t opcode, unsigned r, std::uint8_t op_flags, unsigned elems[3])
{
    auto set = [&](unsigned d, unsigned s, unsigned a) {
        elems[0] = d;
        elems[1] = s;
        elems[2] = a;
        return true;
    };
    if (opcode == kOpDft) {
        if (op_flags == kDftGeneric) {
            return 2 <= r && r <= kRadixMax && set(r, r, r);
        }
        if (!is_fixed_radix(r)) {
            return false;
        }
        if (op_flags == 0) {
            return set(r, r, 0);
        }
        return (op_flags == kDftTwIn || op_flags == kDftTwOut) && set(r, r, r);
    }
    if (op_flags != 0) {
        return false;
    }
    switch (opcode) {
    case kOpCmul:
        return r == 1 && set(1, 1, 1);
    case kOpCopy:
        return r == 1 && set(1, 1, 0);
    case kOpZero:
        return r == 1 && set(1, 0, 0);
    case kOpSum:
        return 2 <= r && r <= kRadixMax && set(1, r, 0);
    case kOpAddb:
        return 1 <= r && r <= kRadixMax && set(r, r, 1);
    default:
        return false;
    }
}

builder::builder(std::uint32_t n, bool inverse, bool in_place, const builder_limits &limits)
    : inverse_(inverse), limits_(limits)
{
    plan_.n = n;
    plan_.flags = (inverse ? kFlagInverse : 0u) | (in_place ? kFlagInPlace : 0u);
    plan_.buffers.push_back({kBufIn, n, 0});
    plan_.buffers.push_back({kBufOut, n, 0});
}

std::uint8_t builder::scratch(std::uint32_t len)
{
    if (plan_.buffers.size() >= 16 || len < 1) {
        throw std::invalid_argument("fcp::planner::builder: too many buffers, or an empty one");
    }
    plan_.buffers.push_back({kBufScratch, len, plan_.work_elems});
    plan_.work_elems += len;
    return static_cast<std::uint8_t>(plan_.buffers.size() - 1);
}

std::uint8_t builder::complex_table(const std::vector<std::complex<double>> &values)
{
    if (plan_.tables.size() >= 64) {
        throw std::invalid_argument("fcp::planner::builder: more than 64 tables");
    }
    table t;
    t.kind = kTabComplex;
    for (const auto &v : values) {
        t.re.push_back(v.real());
        t.im.push_back(v.imag());
    }
    plan_.tables.push_back(std::move(t));
    return static_cast<std::uint8_t>(plan_.tables.size() - 1);
}

std::uint8_t builder::roots(unsigned r, std::uint64_t rotation)
{
    if (rotation != 1) {
        throw not_implemented("fcp::planner::builder::roots: rotation, not implemented yet");
    }
    std::vector<std::complex<double>> v;
    for (unsigned m = 0; m < r; ++m) {
        v.push_back(omega(r, m, inverse_));
    }
    return complex_table(v);
}

std::uint8_t builder::deferred_scratch()
{
    throw not_implemented("fcp::planner::builder::deferred_scratch: not implemented yet");
}

void builder::reserve(std::uint8_t, std::uint32_t)
{
    throw not_implemented("fcp::planner::builder::reserve: not implemented yet");
}

void builder::lay_out_scratch()
{
    throw not_implemented("fcp::planner::builder::lay_out_scratch: not implemented yet");
}

std::uint8_t builder::index_table(std::vector<std::uint32_t>)
{
    throw not_implemented("fcp::planner::builder::index_table: not implemented yet");
}

std::uint8_t builder::index_table(std::vector<std::uint32_t>, std::uint32_t)
{
    throw not_implemented("fcp::planner::builder::index_table: not implemented yet");
}

std::uint8_t builder::index_table(std::vector<std::uint32_t>, perm_t)
{
    throw not_implemented("fcp::planner::builder::index_table: not implemented yet");
}

std::uint64_t builder::blob_bytes() const
{
    throw not_implemented("fcp::planner::builder::blob_bytes: not implemented yet");
}

format::plan builder::take()
{
    return std::move(plan_);
}

void builder::op(std::uint8_t opcode, unsigned radix, std::uint8_t op_flags,
                 const std::vector<std::uint32_t> &counts, const slot_spec &dst,
                 const slot_spec &src, const slot_spec &aux)
{
    unsigned e[3];
    if (radix > 255 || !op_schema(opcode, radix, op_flags, e)) {
        throw std::invalid_argument("fcp::planner::builder: opcode " + std::to_string(opcode) +
                                    " radix " + std::to_string(radix) + " op_flags " +
                                    std::to_string(op_flags) + " is invalid");
    }
    std::vector<std::size_t> keep;
    for (std::size_t d = 0; d < counts.size(); ++d) {
        if (counts[d] < 1) {
            throw std::invalid_argument("fcp::planner::builder: a loop count of 0");
        }
        if (counts[d] > 1) {
            keep.push_back(d);
        }
    }
    if (keep.size() > kMaxDims) {
        throw std::invalid_argument("fcp::planner::builder: more than 4 loops with count > 1");
    }
    auto canonical = [&](const slot_spec &s, unsigned elems) {
        slot out;
        if (s.kind == kSlotNone) {
            return out;
        }
        if (s.strides.size() != counts.size()) {
            throw std::invalid_argument(
                "fcp::planner::builder: a slot needs one stride per loop count");
        }
        out.kind = s.kind;
        out.target = s.target;
        out.index = s.index;
        out.off = s.off;
        out.inner = elems == 1 ? 0 : s.inner;
        for (std::size_t k = 0; k < keep.size(); ++k) {
            out.strides[k] = s.strides[keep[k]];
        }
        return out;
    };
    format::op o;
    o.opcode = opcode;
    o.radix = static_cast<std::uint8_t>(radix);
    o.op_flags = op_flags;
    o.ndims = static_cast<std::uint8_t>(keep.size());
    for (std::size_t k = 0; k < keep.size(); ++k) {
        o.counts[k] = counts[keep[k]];
    }
    o.dst = canonical(dst, e[0]);
    o.src = canonical(src, e[1]);
    o.aux = canonical(aux, e[2]);
    plan_.ops.push_back(o);
}

void builder::dft(unsigned r, const slot_spec &dst, const slot_spec &src,
                  const std::vector<std::uint32_t> &counts)
{
    op(kOpDft, r, 0, counts, dst, src);
}

void builder::dft_tw(unsigned r, std::uint8_t tw_flag, const slot_spec &dst, const slot_spec &src,
                     const std::vector<std::uint32_t> &counts, const slot_spec &twiddles)
{
    op(kOpDft, r, tw_flag, counts, dst, src, twiddles);
}

void builder::generic_dft(unsigned r, const slot_spec &dst, const slot_spec &src,
                          std::uint8_t roots, const std::vector<std::uint32_t> &counts)
{
    op(kOpDft, r, kDftGeneric, counts, dst, src,
       aff(roots, 0, 1, std::vector<std::uint32_t>(counts.size(), 0)));
}

void builder::copy(const slot_spec &dst, const slot_spec &src,
                   const std::vector<std::uint32_t> &counts)
{
    op(kOpCopy, 1, 0, counts, dst, src);
}

void builder::cmul(const slot_spec &, const slot_spec &, const slot_spec &,
                   const std::vector<std::uint32_t> &)
{
    throw not_implemented("fcp::planner::builder::cmul: not implemented yet");
}

void builder::zero(const slot_spec &, const std::vector<std::uint32_t> &)
{
    throw not_implemented("fcp::planner::builder::zero: not implemented yet");
}

void builder::sum(unsigned, const slot_spec &, const slot_spec &,
                  const std::vector<std::uint32_t> &)
{
    throw not_implemented("fcp::planner::builder::sum: not implemented yet");
}

void builder::addb(unsigned, const slot_spec &, const slot_spec &, const slot_spec &,
                   const std::vector<std::uint32_t> &)
{
    throw not_implemented("fcp::planner::builder::addb: not implemented yet");
}

} // namespace fcp::planner
