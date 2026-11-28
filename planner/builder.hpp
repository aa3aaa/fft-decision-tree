// The plan builder: allocates scratch buffers and tables, appends ops, and puts each op in the
// canonical form tools/fmt_model.py's Builder gives it, so the two write the same bytes.
//
// Canonical form: loops with count 1 are dropped (A1 makes invocation order irrelevant, so this
// changes nothing), the remaining counts are padded with 1 and their strides with 0, and inner
// is zeroed in a slot of one element.
//
// The builder also refuses, as it goes, a plan that passes one of format v1's caps (docs/format.md
// sections 2 and 5): more than 4096 ops, 14 SCRATCH buffers or 64 tables, an op with more than 4
// loops of count above 1, a work area past 2^28 elements, or a blob past 2^31 bytes. Each throws
// unlowerable (fcp/planner/errors.hpp) with its v1_limit, before the builder changes anything, so
// a lowering learns that a tree does not fit v1 before it serialises a plan fcp_load would reject.
// The builder checks nothing else a plan's safety depends on (index bounds, permutations,
// aliasing, initialisation): those are fcp_load's rules, and a planner bug must reach them.
#pragma once

#include "fcp/plan.hpp"

#include <complex>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace fcp::planner {

// A slot before canonicalisation: one stride per loop count given to builder::op.
struct slot_spec {
    std::uint8_t kind = format::kSlotNone;
    std::uint8_t target = 0;
    std::uint8_t index = 0;
    std::uint32_t off = 0;
    std::uint32_t inner = 0;
    std::vector<std::uint32_t> strides;
};

inline slot_spec aff(std::uint8_t target, std::uint32_t off = 0, std::uint32_t inner = 0,
                     std::vector<std::uint32_t> strides = {})
{
    return {format::kSlotAffine, target, 0, off, inner, std::move(strides)};
}

inline slot_spec idx(std::uint8_t target, std::uint8_t table, std::uint32_t off = 0,
                     std::uint32_t inner = 0, std::vector<std::uint32_t> strides = {})
{
    return {format::kSlotIndexed, target, table, off, inner, std::move(strides)};
}

// The caps the builder enforces that a test may want to lower: the defaults are format v1's
// (docs/format.md section 5; FCP_MAX_BLOB_BYTES in fcp/fcp.h). Lowerings use the defaults.
struct builder_limits {
    std::size_t ops = 4096;
    std::uint64_t work_elems = std::uint64_t{1} << 28;
    std::uint64_t blob_bytes = std::uint64_t{1} << 31;
};

// The tag of a PERM index table (builder::index_table).
struct perm_t {
    explicit perm_t() = default;
};
inline constexpr perm_t perm{};

class builder {
  public:
    builder(std::uint32_t n, bool inverse, bool in_place, const builder_limits &limits = {});

    // A new SCRATCH buffer after the previous ones in the work area; returns its id.
    std::uint8_t scratch(std::uint32_t len);

    // Deferred layout, for a lowering that learns its buffer sizes only as it goes
    // (tools/lowerings/lower_rader.py, _Lowerer.scratch and finish). deferred_scratch() allocates
    // the id of a SCRATCH buffer whose length is not known yet; reserve() raises its length to at
    // least `extent`; lay_out_scratch() then gives every SCRATCH buffer, in id order, the work_off
    // where the one before it ends, from 0, and each deferred one the largest extent reserved
    // for it. A buffer from scratch() keeps its length; its work_off moves only when a deferred
    // buffer comes before it. take() refuses a plan with a deferred buffer whose layout is not
    // current, and lay_out_scratch() refuses a deferred buffer that was never reserved.
    std::uint8_t deferred_scratch();
    void reserve(std::uint8_t buffer, std::uint32_t extent);
    void lay_out_scratch();

    std::uint8_t complex_table(const std::vector<std::complex<double>> &values);
    // An INDEX_U32 table (fmt_model.py's index_table): bound max + 1 by default, `bound` as given,
    // or, for a PERM table, bound == len. The entries are not checked: T3 and T4 are fcp_load's.
    std::uint8_t index_table(std::vector<std::uint32_t> entries);
    std::uint8_t index_table(std::vector<std::uint32_t> entries, std::uint32_t bound);
    std::uint8_t index_table(std::vector<std::uint32_t> entries, perm_t);
    // The r roots of a GENERIC DFT in the plan's direction, a_m = omega_r^(rotation*m): the plain
    // DFT for rotation 1, and for gcd(rotation, r) = 1 the rotated DFT of in-place Good-Thomas
    // (docs/lowerings/good-thomas.md section 6.2).
    std::uint8_t roots(unsigned r, std::uint64_t rotation = 1);

    // Throws std::invalid_argument when (opcode, radix, op_flags) is not in format section 3's
    // table, a count is 0, or a slot's strides do not match counts.
    void op(std::uint8_t opcode, unsigned radix, std::uint8_t op_flags,
            const std::vector<std::uint32_t> &counts, const slot_spec &dst,
            const slot_spec &src = {}, const slot_spec &aux = {});
    void dft(unsigned r, const slot_spec &dst, const slot_spec &src,
             const std::vector<std::uint32_t> &counts);
    void dft_tw(unsigned r, std::uint8_t tw_flag, const slot_spec &dst, const slot_spec &src,
                const std::vector<std::uint32_t> &counts, const slot_spec &twiddles);
    void generic_dft(unsigned r, const slot_spec &dst, const slot_spec &src, std::uint8_t roots,
                     const std::vector<std::uint32_t> &counts);
    void copy(const slot_spec &dst, const slot_spec &src, const std::vector<std::uint32_t> &counts);
    // The element-wise ops of format section 3, as fmt_model.py's Builder writes them.
    void cmul(const slot_spec &dst, const slot_spec &src, const slot_spec &aux,
              const std::vector<std::uint32_t> &counts);
    void zero(const slot_spec &dst, const std::vector<std::uint32_t> &counts);
    void sum(unsigned r, const slot_spec &dst, const slot_spec &src,
             const std::vector<std::uint32_t> &counts);
    void addb(unsigned r, const slot_spec &dst, const slot_spec &src, const slot_spec &aux,
              const std::vector<std::uint32_t> &counts);

    bool inverse() const
    {
        return inverse_;
    }
    // The bytes serialize() gives the plan as it stands (format section 2).
    std::uint64_t blob_bytes() const;
    // The plan as it stands; with a deferred buffer, its lengths and offsets are only those of
    // the last lay_out_scratch().
    const format::plan &peek() const
    {
        return plan_;
    }
    format::plan take();

  private:
    std::uint8_t add_buffer(std::uint32_t len, bool deferred);
    std::uint8_t add_table(format::table t, std::uint64_t data_bytes);
    // Each throws unlowerable unless one more table of data_bytes (or `more` bytes) fits.
    void require_table(std::uint64_t data_bytes) const;
    void require_blob(std::uint64_t more) const;

    format::plan plan_;
    bool inverse_;
    builder_limits limits_;
    std::uint64_t data_bytes_ = 0;    // table data, padded, as serialize() lays it out
    std::uint64_t committed_ = 0;     // SCRATCH elements: fixed lengths plus deferred reservations
    std::vector<bool> deferred_;      // per buffer id: its length is set by lay_out_scratch()
    std::vector<std::uint32_t> need_; // per buffer id: the largest extent reserved
    bool layout_current_ = true;
};

// Section 3's (DST, SRC, AUX) elements per invocation, or false for an invalid combination.
bool op_schema(std::uint8_t opcode, unsigned radix, std::uint8_t op_flags, unsigned elems[3]);

inline constexpr unsigned kFixedRadices[] = {2, 3, 4, 5, 7, 8, 16};
inline constexpr unsigned kRadixMax = 64;
bool is_fixed_radix(unsigned r);

} // namespace fcp::planner
