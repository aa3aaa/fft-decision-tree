// The plan builder: allocates scratch buffers and tables, appends ops, and puts each op in the
// canonical form tools/fmt_model.py's Builder gives it, so the two write the same bytes.
//
// Canonical form: loops with count 1 are dropped (A1 makes invocation order irrelevant, so this
// changes nothing), the remaining counts are padded with 1 and their strides with 0, and inner
// is zeroed in a slot of one element.
#pragma once

#include "fcp/plan.hpp"

#include <complex>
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

class builder {
  public:
    builder(std::uint32_t n, bool inverse, bool in_place);

    // A new SCRATCH buffer after the previous ones in the work area; returns its id.
    std::uint8_t scratch(std::uint32_t len);
    std::uint8_t complex_table(const std::vector<std::complex<double>> &values);
    // The r roots of unity of the plan's direction, for a GENERIC DFT.
    std::uint8_t roots(unsigned r);

    // Throws std::invalid_argument when (opcode, radix, op_flags) is not in format section 3's
    // table, a count is 0, more than 4 counts exceed 1, or a slot's strides do not match counts.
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

    bool inverse() const
    {
        return inverse_;
    }
    const format::plan &peek() const
    {
        return plan_;
    }
    format::plan take()
    {
        return std::move(plan_);
    }

  private:
    format::plan plan_;
    bool inverse_;
};

// Section 3's (DST, SRC, AUX) elements per invocation, or false for an invalid combination.
bool op_schema(std::uint8_t opcode, unsigned radix, std::uint8_t op_flags, unsigned elems[3]);

inline constexpr unsigned kFixedRadices[] = {2, 3, 4, 5, 7, 8, 16};
inline constexpr unsigned kRadixMax = 64;
bool is_fixed_radix(unsigned r);

} // namespace fcp::planner
