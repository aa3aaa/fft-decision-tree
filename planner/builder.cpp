#include "builder.hpp"

#include "fcp/planner.hpp"
#include "fcp/planner/errors.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string>

namespace fcp::planner {

using namespace fcp::format;

namespace {

constexpr std::size_t kMaxBuffers = 16; // IN, OUT and 14 SCRATCH (format section 2.1)
constexpr std::size_t kMaxTables = 64;

std::uint64_t padded8(std::uint64_t bytes)
{
    return (bytes + 7) & ~std::uint64_t{7};
}

} // namespace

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
    if (limits.work_elems > std::numeric_limits<std::uint32_t>::max()) {
        throw std::invalid_argument("fcp::planner::builder: work_elems is a u32 field");
    }
    plan_.n = n;
    plan_.flags = (inverse ? kFlagInverse : 0u) | (in_place ? kFlagInPlace : 0u);
    plan_.buffers.push_back({kBufIn, n, 0});
    plan_.buffers.push_back({kBufOut, n, 0});
    deferred_.assign(2, false);
    need_.assign(2, 0);
}

std::uint64_t builder::blob_bytes() const
{
    return kHeaderSize + std::uint64_t{kBufferEntrySize} * plan_.buffers.size() +
           std::uint64_t{kTableEntrySize} * plan_.tables.size() +
           std::uint64_t{kOpRecordSize} * plan_.ops.size() + data_bytes_;
}

void builder::require_blob(std::uint64_t more) const
{
    const std::uint64_t now = blob_bytes();
    if (now > limits_.blob_bytes || more > limits_.blob_bytes - now) {
        throw unlowerable(v1_limit::blob_bytes, "fcp::planner::builder: the blob would pass " +
                                                    std::to_string(limits_.blob_bytes) + " bytes");
    }
}

std::uint8_t builder::add_buffer(std::uint32_t len, bool deferred)
{
    if (plan_.buffers.size() >= kMaxBuffers) {
        throw unlowerable(v1_limit::buffers, "fcp::planner::builder: more than 14 SCRATCH buffers");
    }
    if (!deferred && len > limits_.work_elems - committed_) {
        throw unlowerable(v1_limit::work_elems, "fcp::planner::builder: the work area would pass " +
                                                    std::to_string(limits_.work_elems) +
                                                    " elements");
    }
    require_blob(kBufferEntrySize);
    plan_.buffers.push_back({kBufScratch, len, plan_.work_elems});
    plan_.work_elems += len;
    committed_ += len;
    deferred_.push_back(deferred);
    need_.push_back(0);
    if (deferred) {
        layout_current_ = false;
    }
    return static_cast<std::uint8_t>(plan_.buffers.size() - 1);
}

std::uint8_t builder::scratch(std::uint32_t len)
{
    if (len < 1) {
        throw std::invalid_argument("fcp::planner::builder: an empty SCRATCH buffer");
    }
    return add_buffer(len, false);
}

std::uint8_t builder::deferred_scratch()
{
    return add_buffer(0, true);
}

void builder::reserve(std::uint8_t buffer, std::uint32_t extent)
{
    if (buffer >= plan_.buffers.size() || !deferred_[buffer]) {
        throw std::invalid_argument("fcp::planner::builder: buffer " + std::to_string(buffer) +
                                    " is not a deferred SCRATCH buffer");
    }
    if (extent <= need_[buffer]) {
        return;
    }
    const std::uint64_t more = extent - need_[buffer];
    if (more > limits_.work_elems - committed_) {
        throw unlowerable(v1_limit::work_elems, "fcp::planner::builder: the work area would pass " +
                                                    std::to_string(limits_.work_elems) +
                                                    " elements");
    }
    committed_ += more;
    need_[buffer] = extent;
    layout_current_ = false;
}

void builder::lay_out_scratch()
{
    std::vector<buffer> laid = plan_.buffers;
    std::uint64_t at = 0;
    for (std::size_t i = 2; i < laid.size(); ++i) {
        if (deferred_[i]) {
            if (need_[i] == 0) {
                throw std::logic_error("fcp::planner::builder: deferred SCRATCH buffer " +
                                       std::to_string(i) + " was never reserved");
            }
            laid[i].len = need_[i];
        }
        laid[i].work_off = static_cast<std::uint32_t>(at); // at <= committed_ <= 2^32 - 1
        at += laid[i].len;
    }
    plan_.buffers = std::move(laid);
    plan_.work_elems = static_cast<std::uint32_t>(at);
    layout_current_ = true;
}

format::plan builder::take()
{
    if (!layout_current_) {
        throw std::logic_error("fcp::planner::builder: a deferred SCRATCH buffer is not laid out "
                               "(lay_out_scratch)");
    }
    return std::move(plan_);
}

void builder::require_table(std::uint64_t data_bytes) const
{
    if (plan_.tables.size() >= kMaxTables) {
        throw unlowerable(v1_limit::tables, "fcp::planner::builder: more than 64 tables");
    }
    if (data_bytes > limits_.blob_bytes) {
        throw unlowerable(v1_limit::blob_bytes, "fcp::planner::builder: a table of " +
                                                    std::to_string(data_bytes) + " bytes");
    }
    require_blob(kTableEntrySize + data_bytes);
}

std::uint8_t builder::add_table(format::table t, std::uint64_t data_bytes)
{
    require_table(data_bytes);
    plan_.tables.push_back(std::move(t));
    data_bytes_ += data_bytes;
    return static_cast<std::uint8_t>(plan_.tables.size() - 1);
}

std::uint8_t builder::complex_table(const std::vector<std::complex<double>> &values)
{
    // 16 bytes an entry. Checked before the values are copied, so a table past the blob cap
    // costs no second copy.
    const std::uint64_t bytes = 16 * std::uint64_t{values.size()};
    require_table(bytes);
    table t;
    t.kind = kTabComplex;
    t.re.reserve(values.size());
    t.im.reserve(values.size());
    for (const auto &v : values) {
        t.re.push_back(v.real());
        t.im.push_back(v.imag());
    }
    return add_table(std::move(t), bytes);
}

std::uint8_t builder::index_table(std::vector<std::uint32_t> entries)
{
    if (entries.empty()) {
        throw std::invalid_argument("fcp::planner::builder: an empty index table");
    }
    const std::uint32_t max = *std::max_element(entries.begin(), entries.end());
    if (max == std::numeric_limits<std::uint32_t>::max()) {
        throw std::invalid_argument("fcp::planner::builder: an index table entry of 2^32 - 1 "
                                    "has no default bound");
    }
    return index_table(std::move(entries), max + 1);
}

std::uint8_t builder::index_table(std::vector<std::uint32_t> entries, std::uint32_t bound)
{
    if (entries.empty()) {
        throw std::invalid_argument("fcp::planner::builder: an empty index table");
    }
    table t;
    t.kind = kTabIndexU32;
    t.bound = bound;
    const std::uint64_t bytes = padded8(4 * std::uint64_t{entries.size()});
    t.entries = std::move(entries);
    return add_table(std::move(t), bytes);
}

std::uint8_t builder::index_table(std::vector<std::uint32_t> entries, perm_t)
{
    if (entries.empty() || entries.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw std::invalid_argument(
            "fcp::planner::builder: a PERM table needs 1 to 2^32 - 1 entries");
    }
    table t;
    t.kind = kTabIndexU32;
    t.flags = kTabPerm;
    t.bound = static_cast<std::uint32_t>(entries.size());
    const std::uint64_t bytes = padded8(4 * std::uint64_t{entries.size()});
    t.entries = std::move(entries);
    return add_table(std::move(t), bytes);
}

std::uint8_t builder::roots(unsigned r, std::uint64_t rotation)
{
    if (r < 1) {
        throw std::invalid_argument("fcp::planner::builder: roots of order 0");
    }
    const std::uint64_t u = rotation % r;
    std::vector<std::complex<double>> v;
    for (std::uint64_t m = 0; m < r; ++m) {
        v.push_back(omega(r, u * m, inverse_));
    }
    return complex_table(v);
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
        throw unlowerable(v1_limit::dims,
                          "fcp::planner::builder: more than 4 loops with count > 1");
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
    if (plan_.ops.size() >= limits_.ops) {
        throw unlowerable(v1_limit::ops, "fcp::planner::builder: more than " +
                                             std::to_string(limits_.ops) + " ops");
    }
    require_blob(kOpRecordSize);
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

void builder::cmul(const slot_spec &dst, const slot_spec &src, const slot_spec &aux,
                   const std::vector<std::uint32_t> &counts)
{
    op(kOpCmul, 1, 0, counts, dst, src, aux);
}

void builder::zero(const slot_spec &dst, const std::vector<std::uint32_t> &counts)
{
    op(kOpZero, 1, 0, counts, dst);
}

void builder::sum(unsigned r, const slot_spec &dst, const slot_spec &src,
                  const std::vector<std::uint32_t> &counts)
{
    op(kOpSum, r, 0, counts, dst, src);
}

void builder::addb(unsigned r, const slot_spec &dst, const slot_spec &src, const slot_spec &aux,
                   const std::vector<std::uint32_t> &counts)
{
    op(kOpAddb, r, 0, counts, dst, src, aux);
}

} // namespace fcp::planner
