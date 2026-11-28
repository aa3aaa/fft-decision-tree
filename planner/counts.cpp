// Exact operation counts of a plan (include/fcp/planner/counts.hpp): the executed counts of
// decision D4. Codelets come from the table tools/gen_codelets.py writes into codelet_counts.inc;
// every other op is counted from what core/exec.c runs for it, statement by statement:
//   - exec_generic, per output k and input j:  sr += xr * wr - xi * wi;  si += xr * wi + xi * wr;
//     that is 4 mul and 4 add, so r^2 * (4 add, 4 mul) per invocation;
//   - CMUL:  y.re = xr * ar - xi * ai;  y.im = xr * ai + xi * ar;  4 mul and 2 add;
//   - SUM:   sr += x.re; si += x.im;  for each of r elements, from sr = si = 0.0: 2r add;
//   - ADDB:  y.re = xr + br; y.im = xi + bi;  for each of r elements: 2r add;
//   - COPY and ZERO move data only.
// The core is built with -ffp-contract=off, so none of these is fused into an fma.
#include "fcp/planner/counts.hpp"

#include "codelet_counts.inc"

#include <cstddef>
#include <iterator>
#include <ostream>
#include <stdexcept>
#include <string>

namespace fcp::planner {

using namespace fcp::format;

namespace {

#define FCP_COUNTS_ROW(R, TW, INV, ADD, MUL, FMA)                                                  \
    codelet_count{(R), (TW), (INV) != 0, op_count{(ADD), (MUL), (FMA)}},
constexpr codelet_count kTable[] = {FCP_CODELET_COUNTS(FCP_COUNTS_ROW)};
#undef FCP_COUNTS_ROW

// The order counts.hpp documents for codelet_table(): strictly increasing in (radix, tw,
// inverse), every radix with all six (tw, inverse) rows.
constexpr bool table_in_order()
{
    constexpr std::size_t n = std::size(kTable);
    if (n == 0 || n % 6 != 0) {
        return false;
    }
    for (std::size_t i = 0; i < n; ++i) {
        const codelet_count &c = kTable[i];
        if (static_cast<std::size_t>(c.tw) != (i / 2) % 3 || c.inverse != (i % 2 == 1) ||
            (i % 6 != 0 && c.radix != kTable[i - 1].radix) ||
            (i % 6 == 0 && i != 0 && c.radix <= kTable[i - 1].radix)) {
            return false;
        }
    }
    return true;
}
static_assert(table_in_order(), "codelet_counts.inc is not in the order counts.hpp documents");

// GENERIC DFT, SUM and ADDB take r up to 64 (docs/format.md section 3).
constexpr unsigned kRadixLimit = 64;

std::uint64_t add_checked(std::uint64_t a, std::uint64_t b)
{
    std::uint64_t s = 0;
    if (__builtin_add_overflow(a, b, &s)) {
        throw std::overflow_error("fcp::planner: an op count passes 2^64 - 1");
    }
    return s;
}

std::uint64_t mul_checked(std::uint64_t a, std::uint64_t b)
{
    std::uint64_t p = 0;
    if (__builtin_mul_overflow(a, b, &p)) {
        throw std::overflow_error("fcp::planner: an op count passes 2^64 - 1");
    }
    return p;
}

const codelet_count *find_codelet(unsigned radix, std::uint8_t tw, bool inverse)
{
    for (const codelet_count &c : kTable) {
        if (c.radix == radix && c.tw == tw && c.inverse == inverse) {
            return &c;
        }
    }
    return nullptr;
}

} // namespace

std::ostream &operator<<(std::ostream &os, const op_count &c)
{
    return os << "{add " << c.add << ", mul " << c.mul << ", fma " << c.fma << "}";
}

op_count operator+(const op_count &a, const op_count &b)
{
    return {add_checked(a.add, b.add), add_checked(a.mul, b.mul), add_checked(a.fma, b.fma)};
}

op_count operator*(std::uint64_t k, const op_count &a)
{
    return {mul_checked(k, a.add), mul_checked(k, a.mul), mul_checked(k, a.fma)};
}

std::uint64_t objective(const op_count &c)
{
    return add_checked(add_checked(c.add, c.mul), mul_checked(2, c.fma));
}

std::span<const codelet_count> codelet_table()
{
    return kTable;
}

op_count codelet_counts(unsigned radix, std::uint8_t tw, bool inverse)
{
    if (const codelet_count *c = find_codelet(radix, tw, inverse)) {
        return c->per_invocation;
    }
    throw std::invalid_argument("fcp::planner::codelet_counts: no codelet of radix " +
                                std::to_string(radix) + " with twiddle bits " +
                                std::to_string(unsigned{tw}));
}

op_count per_invocation(const format::op &o, bool inverse)
{
    const unsigned r = o.radix;
    const std::uint8_t f = o.op_flags;
    switch (o.opcode) {
    case kOpDft:
        if (f == kDftGeneric) {
            if (2 <= r && r <= kRadixLimit) {
                const std::uint64_t terms = std::uint64_t{r} * r;
                return {4 * terms, 4 * terms, 0};
            }
        } else if (f == 0 || f == kDftTwIn || f == kDftTwOut) {
            if (const codelet_count *c = find_codelet(r, f, inverse)) {
                return c->per_invocation;
            }
        }
        break;
    case kOpCmul:
        if (r == 1 && f == 0) {
            return {2, 4, 0};
        }
        break;
    case kOpCopy:
    case kOpZero:
        if (r == 1 && f == 0) {
            return {};
        }
        break;
    case kOpSum:
        if (2 <= r && r <= kRadixLimit && f == 0) {
            return {2 * std::uint64_t{r}, 0, 0};
        }
        break;
    case kOpAddb:
        if (1 <= r && r <= kRadixLimit && f == 0) {
            return {2 * std::uint64_t{r}, 0, 0};
        }
        break;
    default:
        break;
    }
    throw std::invalid_argument("fcp::planner::per_invocation: opcode " +
                                std::to_string(unsigned{o.opcode}) + " with radix " +
                                std::to_string(r) + " and op_flags " + std::to_string(unsigned{f}) +
                                " is not an op fcp_load accepts (rule O1)");
}

op_count op_counts(const format::op &o, bool inverse)
{
    const op_count per = per_invocation(o, inverse);
    std::uint64_t invocations = 1;
    for (std::uint32_t c : o.counts) {
        invocations = mul_checked(invocations, c);
    }
    return invocations * per;
}

op_count op_counts(const format::plan &p)
{
    const bool inverse = (p.flags & kFlagInverse) != 0;
    op_count total;
    for (const format::op &o : p.ops) {
        total = total + op_counts(o, inverse);
    }
    return total;
}

} // namespace fcp::planner
