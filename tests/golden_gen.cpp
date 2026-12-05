// The generator of the golden blobs (core_tests/golden/README.md says what they are and when they
// may change).
//
//   fcp_golden_gen --write DIR    writes the files into DIR, which must be new or empty
//   fcp_golden_gen --check DIR    compares DIR with what --write would write (ctest
//                                 golden_matches_planner, on core_tests/golden)
//
// Three tables below say what the blobs are: the plan trees that the planner lowers; the plans
// built by hand, which are legal v1 that no planner path writes; and the negative blobs, each a
// positive one with one field changed. The vector files follow from the plans that run, and the
// manifest from all of them. --write stops, before it writes anything, if the core does not load a
// positive blob, if a negative one gives another status than its table says, or if a length is a
// pre-registered test or stress length (docs/prereg.md section 2).
#include "plan_runner.hpp"
#include "prereg_lengths.hpp"
#include "reference.hpp"
#include "sha256.hpp"

#include "fcp/fcp.h"
#include "fcp/planner.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <compare>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

using namespace fcp;
using bytes = std::vector<std::uint8_t>;

// A plan with W(P) above this is only loaded, not run (core_tests/test_golden.c).
constexpr std::uint64_t kMaxExecWork = std::uint64_t{1} << 20;

// ---- Lengths ------------------------------------------------------------------------------------

void require_golden_length(std::uint64_t n)
{
    const prereg::split s = prereg::split_of(n);
    if (s != prereg::split::train && s != prereg::split::unlisted) {
        throw std::logic_error("golden: " + std::to_string(n) +
                               " is a pre-registered test or stress length");
    }
}

void require_golden_lengths(const planner::tree &t)
{
    require_golden_length(t.n);
    if (t.m != 0) {
        require_golden_length(t.m);
    }
    for (const planner::tree &child : t.children) {
        require_golden_lengths(child);
    }
}

// ---- The positive blobs -------------------------------------------------------------------------

struct positive {
    std::string name;              // <stem>-<combo>
    std::string source;            // the manifest's source column
    std::optional<unsigned> depth; // L; none for a plan that does not run
    format::plan plan;
};

// The combos are the four values of the header's flags.
constexpr std::array<std::string_view, 4> kComboName = {"fwd", "inv", "fwd-ip", "inv-ip"};
constexpr unsigned kAllFour = 0b1111;
// A stem that is there for the shape of its ops needs each placement and each direction once: the
// ops depend on the placement only, and the direction changes the flag and the table values.
constexpr unsigned kPair = 0b1001;
constexpr unsigned kOutOfPlace = 0b0011;
constexpr unsigned kInPlace = 0b1100;

struct planner_stem {
    const char *stem;
    const char *tree;
    unsigned combos;
};

constexpr planner_stem kPlannerStems[] = {
    // The families and variants.
    {"copy-1", "direct 1", kPair},
    {"codelet-5", "codelet 5", kAllFour},
    {"direct-11", "direct 11", kAllFour},
    {"dit-2x2x3", "stockham 12 dit [2 2 3]", kAllFour},
    {"dif-3x2x2", "stockham 12 dif [3 2 2]", kAllFour},
    {"gt-12-scratch", "gt 12 scratch (codelet 3) (codelet 4)", kAllFour},
    {"gt-12-direct", "gt 12 direct (codelet 3) (codelet 4)", kOutOfPlace},
    {"gt-12-rotated", "gt 12 rotated (codelet 3) (direct 4)", kAllFour},
    {"rader-11-a", "rader 11 a M=10 K=4 (direct 10) (direct 10)", kAllFour},
    {"rader-11-a-fuse", "rader 11 a M=10 K=4 fuse (stockham 10 dit [5 2]) (stockham 10 dit [5 2])",
     kAllFour},
    {"rader-11-b", "rader 11 b M=21 K=5 (direct 21) (direct 21)", kAllFour},
    {"rader-11-b-fuse", "rader 11 b M=24 K=5 fuse (stockham 24 dit [8 3]) (stockham 24 dit [8 3])",
     kAllFour},
    {"bluestein-6", "bluestein 6 M=12 K=4 (direct 12) (direct 12)", kAllFour},
    {"to-scratch-12", "adapter 12 to_scratch (stockham 12 dit [4 3])", kAllFour},
    {"by-copy-12", "adapter 12 in_place_by_copy (stockham 12 dit [4 3])", kInPlace},
    // The codelet radices, plain and with twiddles on their inputs (dit) or outputs (dif).
    {"dit-5x7", "stockham 35 dit [5 7]", kPair},
    {"dif-7x5", "stockham 35 dif [7 5]", kPair},
    {"dit-2x4x5", "stockham 40 dit [2 4 5]", kPair},
    {"dif-4x5x2", "stockham 40 dif [4 5 2]", kPair},
    {"dit-8x5", "stockham 40 dit [8 5]", kPair},
    {"dif-8x5", "stockham 40 dif [8 5]", kPair},
    {"dit-3x16", "stockham 48 dit [3 16]", kPair},
    {"dif-16x3", "stockham 48 dif [16 3]", kPair},
    {"dif-3x16", "stockham 48 dif [3 16]", kPair},
    // A GENERIC pass, its twiddles applied by a CMUL.
    {"dit-3x11", "stockham 33 dit [3 11]", kPair},
    {"dif-11x3", "stockham 33 dif [11 3]", kPair},
    // A codelet that writes behind another element, A_0: the second DFT of a Rader node.
    {"rader-5-a", "rader 5 a M=4 K=2 (codelet 4) (codelet 4)", kPair},
    // Nested trees: slots and loops that no single family has.
    {"gt-48-2x8", "gt 48 scratch (codelet 3) (stockham 16 dit [2 8])", kPair},
    {"gt-48-loops",
     "gt 48 scratch (codelet 3) (stockham 16 dit [4 2 2] (codelet 4) (direct 2) (direct 2))",
     kPair},
    {"gt-33-bluestein", "gt 33 scratch (codelet 3) (bluestein 11 M=21 K=5 (direct 21) (direct 21))",
     kPair},
    {"gt-35-rader", "gt 35 scratch (rader 5 a M=4 K=2 (codelet 4) (codelet 4)) (codelet 7)", kPair},
    // TW_OUT from an INDEXED SRC, a GENERIC DFT from one INDEXED slot to another, and an INDEXED
    // DST in a buffer that is longer than the index table's bound.
    {"gt-12-dif", "gt 12 scratch (stockham 4 dif [2 2]) (codelet 3)", kPair},
    {"gt-6-rotated", "gt 6 rotated (direct 3) (codelet 2)", kOutOfPlace},
    {"ct-12-nested",
     "stockham 12 dit [6 2] (gt 6 scratch (codelet 2) (codelet 3)) "
     "(bluestein 2 M=3 K=2 (codelet 3) (codelet 3))",
     kPair},
};

format::slot affine(std::uint8_t target, std::uint32_t off = 0, std::uint32_t inner = 0,
                    std::uint32_t stride = 0)
{
    format::slot s;
    s.kind = format::kSlotAffine;
    s.target = target;
    s.off = off;
    s.inner = inner;
    s.strides[0] = stride;
    return s;
}

format::slot indexed(std::uint8_t target, std::uint8_t index, std::uint32_t off = 0,
                     std::uint32_t inner = 0, std::uint32_t stride = 0)
{
    format::slot s = affine(target, off, inner, stride);
    s.kind = format::kSlotIndexed;
    s.index = index;
    return s;
}

format::table index_table(std::vector<std::uint32_t> entries, std::uint32_t bound, bool perm)
{
    format::table t;
    t.kind = format::kTabIndexU32;
    t.flags = perm ? format::kTabPerm : std::uint8_t{0};
    t.bound = bound;
    t.entries = std::move(entries);
    return t;
}

void set_entry(format::table &t, std::size_t at, std::complex<double> v)
{
    t.re.at(at) = v.real();
    t.im.at(at) = v.imag();
}

// A COMPLEX table of `len` entries, all `fill`.
format::table complex_table(std::size_t len, double fill)
{
    format::table t;
    t.re.assign(len, fill);
    t.im.assign(len, fill);
    return t;
}

// An op with at most one loop.
format::op make_op(std::uint8_t opcode, std::uint8_t radix, std::uint8_t op_flags,
                   std::uint32_t count, const format::slot &dst, const format::slot &src = {},
                   const format::slot &aux = {})
{
    format::op o;
    o.opcode = opcode;
    o.radix = radix;
    o.op_flags = op_flags;
    o.ndims = count > 1 ? 1 : 0;
    o.counts[0] = count;
    o.dst = dst;
    o.src = src;
    o.aux = aux;
    return o;
}

// IN and OUT of length n and SCRATCH buffers of these lengths, one after the other.
format::plan hand_plan(std::uint32_t n, std::initializer_list<std::uint32_t> scratch)
{
    format::plan p;
    p.n = n;
    p.buffers = {{format::kBufIn, n, 0}, {format::kBufOut, n, 0}};
    for (const std::uint32_t len : scratch) {
        p.buffers.push_back({format::kBufScratch, len, p.work_elems});
        p.work_elems += len;
    }
    return p;
}

constexpr std::uint32_t k2to28 = std::uint32_t{1} << 28;

// ADDB without a loop.
format::plan addb_1()
{
    format::plan p = hand_plan(1, {1});
    p.ops = {make_op(format::kOpZero, 1, 0, 1, affine(2)),
             make_op(format::kOpAddb, 1, 0, 1, affine(format::kOutId), affine(format::kInId),
                     affine(2))};
    return p;
}

// CMUL by the second of two table entries; the first is not 1.
format::plan cmul_1()
{
    format::plan p = hand_plan(1, {});
    p.tables = {complex_table(2, 3.0)};
    set_entry(p.tables[0], 1, 1.0);
    p.ops = {make_op(format::kOpCmul, 1, 0, 1, affine(format::kOutId), affine(format::kInId),
                     affine(0, 1))};
    return p;
}

// The GENERIC DFT of 5 with its roots at 1, 3, 5, 7 and 9 of a table of 11.
format::plan roots_5()
{
    format::plan p = hand_plan(5, {});
    p.tables = {complex_table(11, 3.0)};
    for (std::uint32_t m = 0; m < 5; ++m) {
        set_entry(p.tables[0], 1 + 2 * m, planner::omega(5, m, false));
    }
    p.ops = {make_op(format::kOpDft, 5, format::kDftGeneric, 1, affine(format::kOutId, 0, 1),
                     affine(format::kInId, 0, 1), affine(0, 1, 2))};
    return p;
}

// 2 x 3 in two passes: TW_OUT in place on the SCRATCH, then a scatter into OUT. The last op is
// the only one that the executor stages, and only its DST is INDEXED.
format::plan twout_6()
{
    format::plan p = hand_plan(6, {6});
    p.tables = {complex_table(6, 0.0), index_table({0, 2, 4, 1, 3, 5}, 6, true)};
    for (std::uint32_t i = 0; i < 3; ++i) {
        for (std::uint32_t k = 0; k < 2; ++k) {
            set_entry(p.tables[0], i + 3 * k, planner::omega(6, i * k, false));
        }
    }
    const format::slot passes = affine(2, 0, 3, 1);
    p.ops = {
        make_op(format::kOpCopy, 1, 0, 6, affine(2, 0, 0, 1), affine(format::kInId, 0, 0, 1)),
        make_op(format::kOpDft, 2, format::kDftTwOut, 3, passes, passes, affine(0, 0, 3, 1)),
        make_op(format::kOpDft, 3, 0, 2, indexed(format::kOutId, 1, 0, 1, 3), affine(2, 0, 1, 3))};
    return p;
}

// 3 x 2 with a gather and TW_IN in one op. Its twiddle factors start at 1 and are 3 apart.
format::plan twin_6()
{
    format::plan p = hand_plan(6, {6});
    p.tables = {complex_table(7, 3.0), index_table({0, 3, 1, 4, 2, 5}, 6, false)};
    for (std::uint32_t k = 0; k < 3; ++k) {
        for (std::uint32_t j = 0; j < 2; ++j) {
            set_entry(p.tables[0], 1 + k + 3 * j, planner::omega(6, j * k, false));
        }
    }
    p.ops = {make_op(format::kOpDft, 3, 0, 2, affine(2, 0, 1, 3), affine(format::kInId, 0, 2, 1)),
             make_op(format::kOpDft, 2, format::kDftTwIn, 3, affine(format::kOutId, 0, 3, 1),
                     indexed(2, 1, 0, 1, 2), affine(0, 1, 3, 1))};
    return p;
}

// An INDEXED slot reads [0, bound) of its buffer: not the whole buffer, and not as many elements
// as the index table has. Only element 0 of the SCRATCH is written when the second op reads it
// through the table, and that op writes element 1.
format::plan index_1()
{
    format::plan p = hand_plan(1, {2});
    p.tables = {index_table({0, 0}, 1, false)};
    p.ops = {make_op(format::kOpCopy, 1, 0, 1, affine(2), affine(format::kInId)),
             make_op(format::kOpCopy, 1, 0, 1, affine(2, 1), indexed(2, 0, 1)),
             make_op(format::kOpCopy, 1, 0, 1, affine(format::kOutId), affine(2, 1))};
    return p;
}

// In place, with SCRATCH buffers [4, 6), [6, 7) and [1, 3) of a work area of 8, in this order and
// the second unused. ADDB writes the buffer that its AUX is in, next to it.
format::plan scratch_1()
{
    format::plan p = hand_plan(1, {2, 1, 2});
    p.flags = format::kFlagInPlace;
    p.work_elems = 8;
    p.buffers[2].work_off = 4;
    p.buffers[3].work_off = 6;
    p.buffers[4].work_off = 1;
    p.ops = {make_op(format::kOpZero, 1, 0, 1, affine(2)),
             make_op(format::kOpCopy, 1, 0, 1, affine(4, 1), affine(format::kOutId)),
             make_op(format::kOpAddb, 1, 0, 1, affine(2, 1), affine(4, 1), affine(2)),
             make_op(format::kOpCopy, 1, 0, 1, affine(format::kOutId), affine(2, 1))};
    return p;
}

// In SCRATCH 2 (n is 1, so only OUT = IN counts): one op each with four loops, a codelet and a
// GENERIC DFT in place.
format::plan loops_4()
{
    format::plan p = hand_plan(1, {32});
    p.tables = {complex_table(2, 1.0)};
    format::slot all = affine(2, 0, 1, 2);
    all.strides = {2, 4, 8, 16};
    format::op codelet = make_op(format::kOpDft, 2, 0, 2, all, all);
    codelet.ndims = 4;
    codelet.counts = {2, 2, 2, 2};
    format::op generic = codelet;
    generic.op_flags = format::kDftGeneric;
    generic.aux = affine(0, 0, 1);
    p.ops = {make_op(format::kOpZero, 1, 0, 32, affine(2, 0, 0, 1)), codelet, generic,
             make_op(format::kOpCopy, 1, 0, 1, affine(format::kOutId), affine(format::kInId))};
    return p;
}

// SCRATCH 2 is the 4 elements right behind SCRATCH 3. Its upper half is written first: {x, 0},
// whose DFT {x, x} goes to the lower half. Then one op reads its two ends, so all that lies between
// them.
format::plan halves_1()
{
    format::plan p = hand_plan(1, {4, 2});
    p.buffers[2].work_off = 2;
    p.buffers[3].work_off = 0;
    p.ops = {make_op(format::kOpCopy, 1, 0, 1, affine(2, 2), affine(format::kInId)),
             make_op(format::kOpZero, 1, 0, 1, affine(2, 3)),
             make_op(format::kOpDft, 2, 0, 1, affine(2, 0, 1), affine(2, 2, 1)),
             make_op(format::kOpCopy, 1, 0, 2, affine(3, 0, 0, 1), affine(2, 0, 0, 3)),
             make_op(format::kOpCopy, 1, 0, 1, affine(format::kOutId), affine(3))};
    return p;
}

// A stride and an inner of 2^28 - 1, the largest that a buffer has room for. The first two ops
// read the two ends of IN, each into a SCRATCH that is not read.
format::plan limit_strides()
{
    format::plan p = hand_plan(k2to28, {3, 2});
    p.ops = {
        make_op(format::kOpCopy, 1, 0, 2, affine(2, 0, 0, 1),
                affine(format::kInId, 0, 0, k2to28 - 1)),
        make_op(format::kOpDft, 2, 0, 1, affine(3, 0, 1), affine(format::kInId, 0, k2to28 - 1)),
        make_op(format::kOpCopy, 1, 0, k2to28, affine(format::kOutId, 0, 0, 1),
                affine(format::kInId, 0, 0, 1))};
    return p;
}

// n, a buffer's length and a count at their caps.
format::plan limit_n_copy()
{
    format::plan p = hand_plan(k2to28, {});
    p.ops = {make_op(format::kOpCopy, 1, 0, k2to28, affine(format::kOutId, 0, 0, 1),
                     affine(format::kInId, 0, 0, 1))};
    return p;
}

// 16 buffers and 64 tables.
format::plan limit_entries_copy()
{
    format::plan p = hand_plan(1, {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1});
    format::table one;
    one.re = {1.0};
    one.im = {0.0};
    p.tables.assign(64, one);
    p.ops = {make_op(format::kOpCopy, 1, 0, 1, affine(format::kOutId), affine(format::kInId))};
    return p;
}

// work_elems = 2^28, r = 64 and W(P) = 2^34: (2^22 - 2) * 64^2 for the first op, which fills nearly
// all of the SCRATCH from IN, 4096 for the ZERO and 64^2 for the DFT into OUT.
format::plan limit_work_64()
{
    constexpr std::uint32_t r = 64;
    format::plan p = hand_plan(r, {k2to28});
    format::table roots;
    for (std::uint32_t m = 0; m < r; ++m) {
        const std::complex<double> w = planner::omega(r, m, false);
        roots.re.push_back(w.real());
        roots.im.push_back(w.imag());
    }
    p.tables = {roots};
    const format::slot in = affine(format::kInId, 0, 1);
    const format::slot table = affine(0, 0, 1);
    p.ops = {make_op(format::kOpDft, r, format::kDftGeneric, (k2to28 / r) - 2, affine(2, 0, 1, r),
                     in, table),
             make_op(format::kOpZero, 1, 0, 4096, affine(2, 0, 0, 1)),
             make_op(format::kOpDft, r, format::kDftGeneric, 1, affine(format::kOutId, 0, 1), in,
                     table)};
    return p;
}

struct hand_stem {
    const char *stem;
    const char *what;
    std::optional<unsigned> depth;
    format::plan (*build)();
};

const hand_stem kHandStems[] = {
    {"hand-addb-1", "ZERO into SCRATCH, then OUT = IN + SCRATCH by ADDB", 0, addb_1},
    {"hand-cmul-1", "CMUL with AUX at off 1", 0, cmul_1},
    {"hand-roots-5", "GENERIC DFT with its roots at off 1, inner 2", 3, roots_5},
    {"hand-twout-6", "2 x 3 with TW_OUT in place, then an INDEXED DST", 3, twout_6},
    {"hand-twin-6", "3 x 2 with TW_IN from an INDEXED SRC", 3, twin_6},
    {"hand-index-1", "INDEXED SRC with bound 1, a table of 2 and a SCRATCH of 2", 0, index_1},
    {"hand-scratch-1", "SCRATCH out of order and with gaps, AUX next to DST in one buffer", 0,
     scratch_1},
    {"hand-loops-1", "DFTs with four loops in place, a codelet and a GENERIC one", 0, loops_4},
    {"hand-halves-1", "touching SCRATCH, DST below SRC in one buffer, the upper half written first",
     0, halves_1},
    {"limit-strides", "SRC with a stride and an inner of 2^28 - 1", std::nullopt, limit_strides},
    {"limit-n-copy", "one COPY of 2^28 elements", std::nullopt, limit_n_copy},
    {"limit-entries-copy", "one COPY in a plan of 16 buffers and 64 tables", 0, limit_entries_copy},
    {"limit-work-64", "GENERIC DFTs of radix 64 and a ZERO with W = 2^34 in all", std::nullopt,
     limit_work_64},
};

std::vector<positive> positives()
{
    std::vector<positive> out;
    for (const planner_stem &s : kPlannerStems) {
        const planner::tree t = planner::from_text(s.tree);
        require_golden_lengths(t);
        for (unsigned flags = 0; flags < kComboName.size(); ++flags) {
            if ((s.combos >> flags & 1u) != 0) {
                out.push_back({std::string(s.stem) + "-" + std::string(kComboName[flags]), s.tree,
                               planner::accuracy_depth(t),
                               planner::lower(t, (flags & format::kFlagInverse) != 0,
                                              (flags & format::kFlagInPlace) != 0)});
            }
        }
    }
    for (const hand_stem &s : kHandStems) {
        format::plan p = s.build();
        out.push_back({std::string(s.stem) + "-" + std::string(kComboName.at(p.flags)),
                       std::string("hand: ") + s.what, s.depth, std::move(p)});
    }
    for (const positive &p : out) {
        require_golden_length(p.plan.n);
    }
    return out;
}

// ---- The negative blobs -------------------------------------------------------------------------

// `base`, which may be an earlier negative, with the `width` bytes at `at` set to `value`,
// little-endian. With width 0 it is cut to `at` bytes instead.
struct negative {
    const char *name;
    const char *base;
    std::uint32_t at;
    unsigned width;
    std::uint32_t value;
    fcp_status want;
    const char *note;
};

constexpr negative kNegatives[] = {
    {"h1-version-2", "copy-1-fwd", 4, 2, 2, FCP_E_H1_HEADER, "a later version"},
    {"h1-header-size", "copy-1-fwd", 6, 2, 72, FCP_E_H1_HEADER, "a longer header"},
    {"h1-magic", "copy-1-fwd", 3, 1, 50, FCP_E_H1_HEADER, "the last byte of the magic"},
    {"h2-flag-bit-2", "copy-1-fwd", 20, 4, 4, FCP_E_H2_SIZE_FLAGS, "the first undefined flag"},
    {"h2-reserved-48", "copy-1-fwd", 48, 1, 1, FCP_E_H2_SIZE_FLAGS, "a reserved header byte"},
    {"h2-total-size", "copy-1-fwd", 8, 8, 232, FCP_E_H2_SIZE_FLAGS, "not the blob's length"},
    {"h2-reserved-63", "copy-1-fwd", 63, 1, 1, FCP_E_H2_SIZE_FLAGS,
     "the last reserved header byte"},
    {"h3-n", "limit-n-copy-fwd", 16, 4, k2to28 + 1, FCP_E_H3_LIMITS, "n above its cap"},
    {"h3-work-elems", "limit-work-64-fwd", 24, 4, k2to28 + 1, FCP_E_H3_LIMITS,
     "work_elems above its cap"},
    {"h3-n-buffers", "limit-entries-copy-fwd", 28, 1, 17, FCP_E_H3_LIMITS,
     "n_buffers above its cap"},
    {"h3-n-tables", "limit-entries-copy-fwd", 29, 1, 65, FCP_E_H3_LIMITS, "n_tables above its cap"},
    {"h3-n-ops", "copy-1-fwd", 30, 2, 4097, FCP_E_H3_LIMITS, "n_ops above its cap"},
    {"h3-n-0", "copy-1-fwd", 16, 4, 0, FCP_E_H3_LIMITS, "n = 0"},
    {"h3-n-buffers-1", "copy-1-fwd", 28, 1, 1, FCP_E_H3_LIMITS, "no OUT"},
    {"h3-n-ops-0", "copy-1-fwd", 30, 2, 0, FCP_E_H3_LIMITS, "no ops"},
    {"h4-off-tables", "dit-2x2x3-fwd", 36, 4, 120, FCP_E_H4_OFFSETS, "a gap before the tables"},
    {"h4-off-buffers", "copy-1-fwd", 32, 4, 72, FCP_E_H4_OFFSETS, "off_buffers is not 64"},
    {"h4-off-ops", "copy-1-fwd", 40, 4, 104, FCP_E_H4_OFFSETS, "a gap before the ops"},
    {"h4-off-data", "hand-cmul-1-fwd", 44, 4, 256, FCP_E_H4_OFFSETS, "a gap before the table data"},
    {"b1-kind-3", "dit-2x2x3-fwd", 96, 1, 3, FCP_E_B1_BUFFER, "a new buffer kind"},
    {"b1-reserved", "copy-1-fwd", 65, 1, 1, FCP_E_B1_BUFFER, "a reserved byte of a buffer"},
    {"b1-reserved-word", "copy-1-fwd", 76, 4, 1, FCP_E_B1_BUFFER, "the reserved word of a buffer"},
    {"b1-work-off", "copy-1-fwd", 88, 4, 1, FCP_E_B1_BUFFER, "work_off on OUT"},
    {"b1-in-len", "copy-1-fwd", 68, 4, 2, FCP_E_B1_BUFFER, "IN is not n long"},
    {"b1-out-len", "codelet-5-fwd", 84, 4, 4, FCP_E_B1_BUFFER, "OUT is not n long"},
    {"b1-scratch-len", "hand-addb-1-fwd", 100, 4, 0, FCP_E_B1_BUFFER, "an empty SCRATCH"},
    {"s1-work-off", "dit-2x2x3-fwd", 104, 4, 1, FCP_E_S1_SCRATCH_RANGE,
     "a SCRATCH that ends past work_elems"},
    {"s2-work-off", "rader-11-a-fwd", 120, 4, 10, FCP_E_S2_SCRATCH_OVERLAP,
     "a SCRATCH that starts in the one before"},
    {"s2-apart", "hand-scratch-1-fwd-ip", 104, 4, 2, FCP_E_S2_SCRATCH_OVERLAP,
     "a SCRATCH that starts in one two entries later"},
    {"t1-kind-3", "rader-11-a-fwd", 152, 1, 3, FCP_E_T1_TABLE, "a new table kind"},
    {"t1-flag-bit-1", "rader-11-a-fwd", 201, 1, 3, FCP_E_T1_TABLE,
     "the first undefined table flag"},
    {"t1-complex-flag", "rader-11-a-fwd", 153, 1, 1, FCP_E_T1_TABLE, "a flag on a COMPLEX table"},
    {"t1-reserved", "rader-11-a-fwd", 154, 2, 1, FCP_E_T1_TABLE, "the reserved field of a table"},
    {"t1-reserved-word", "hand-cmul-1-fwd", 108, 4, 1, FCP_E_T1_TABLE,
     "the reserved word of a table"},
    {"t1-len-0", "hand-cmul-1-fwd", 100, 4, 0, FCP_E_T1_TABLE, "an empty table"},
    {"t1-complex-bound", "hand-cmul-1-fwd", 104, 4, 1, FCP_E_T1_TABLE,
     "a bound on a COMPLEX table"},
    {"t1-perm-bound", "hand-twout-6-fwd", 144, 4, 7, FCP_E_T1_TABLE,
     "a PERM table whose bound is not its length"},
    {"t2-padding", "rader-11-a-fwd", 1140, 1, 1, FCP_E_T2_TABLE_DATA, "padding that is not zero"},
    {"t2-data-off", "hand-cmul-1-fwd", 112, 8, 240, FCP_E_T2_TABLE_DATA,
     "a table that starts before the data does"},
    {"t2-short", "hand-roots-5-fwd", 100, 4, 10, FCP_E_T2_TABLE_DATA,
     "16 bytes after the last table"},
    {"t2-long", "hand-cmul-1-fwd", 100, 4, 3, FCP_E_T2_TABLE_DATA,
     "a table that ends past the blob"},
    {"t3-entry", "rader-11-a-fwd", 736, 4, 11, FCP_E_T3_INDEX_BOUND, "an entry equal to its bound"},
    {"t4-repeat", "rader-11-a-fwd", 1096, 4, 1, FCP_E_T4_PERM, "a PERM table with an entry twice"},
    {"o1-opcode-5", "copy-1-fwd", 96, 1, 5, FCP_E_O1_OP, "5 is no opcode, on a COPY"},
    {"o1-opcode-5-cmul", "hand-cmul-1-fwd", 120, 1, 5, FCP_E_O1_OP, "5 is no opcode, on a CMUL"},
    {"o1-opcode-7", "copy-1-fwd", 96, 1, 7, FCP_E_O1_OP, "the number after the last opcode"},
    {"o1-op-flag-bit-3", "codelet-5-fwd", 98, 1, 8, FCP_E_O1_OP,
     "op_flags bit 3, REVERSE, which v1 does not have"},
    {"o1-generic-tw", "direct-11-fwd", 122, 1, 5, FCP_E_O1_OP, "GENERIC with TW_IN"},
    {"o1-both-tw", "dit-2x2x3-fwd", 266, 1, 3, FCP_E_O1_OP, "TW_IN with TW_OUT"},
    {"o1-copy-flag", "copy-1-fwd", 98, 1, 1, FCP_E_O1_OP, "op_flags on an op that is not a DFT"},
    {"o1-radix-6", "codelet-5-fwd", 97, 1, 6, FCP_E_O1_OP, "a radix without a codelet"},
    {"o1-generic-65", "direct-11-fwd", 121, 1, 65, FCP_E_O1_OP, "a radix above its cap"},
    {"o1-ndims-5", "gt-48-loops-fwd", 491, 1, 5, FCP_E_O1_OP, "ndims above 4, on an op of 4 loops"},
    {"o1-count", "limit-n-copy-fwd", 100, 4, k2to28 + 1, FCP_E_O1_OP, "a count above its cap"},
    {"o1-op-reserved", "copy-1-fwd", 116, 1, 1, FCP_E_O1_OP, "a reserved byte of an op"},
    {"o1-slot-reserved-byte", "copy-1-fwd", 163, 1, 1, FCP_E_O1_OP, "the reserved byte of a slot"},
    {"o1-slot-reserved-word", "gt-12-scratch-fwd", 252, 4, 1, FCP_E_O1_OP,
     "the reserved word of an INDEXED slot, a base offset that v1 does not have"},
    {"o1-op-reserved-31", "copy-1-fwd", 127, 1, 1, FCP_E_O1_OP, "the last reserved byte of an op"},
    {"o1-copy-radix", "copy-1-fwd", 97, 1, 2, FCP_E_O1_OP, "COPY with radix 2"},
    {"o1-cmul-radix", "hand-cmul-1-fwd", 121, 1, 2, FCP_E_O1_OP, "CMUL with radix 2"},
    {"o1-cmul-flag", "hand-cmul-1-fwd", 122, 1, 1, FCP_E_O1_OP, "CMUL with op_flags"},
    {"o1-zero-radix", "hand-addb-1-fwd", 113, 1, 2, FCP_E_O1_OP, "ZERO with radix 2"},
    {"o1-zero-flag", "hand-addb-1-fwd", 114, 1, 1, FCP_E_O1_OP, "ZERO with op_flags"},
    {"o1-addb-0", "hand-addb-1-fwd", 241, 1, 0, FCP_E_O1_OP, "ADDB with radix 0"},
    {"o1-addb-2", "hand-addb-1-fwd", 241, 1, 2, FCP_E_O1_OP, "ADDB with radix 2"},
    {"o1-addb-65", "hand-addb-1-fwd", 241, 1, 65, FCP_E_O1_OP, "ADDB with a radix above its cap"},
    {"o1-addb-flag", "hand-addb-1-fwd", 242, 1, 1, FCP_E_O1_OP, "ADDB with op_flags"},
    {"o1-count-1", "copy-1-fwd", 99, 1, 1, FCP_E_O1_OP, "a loop of one iteration"},
    {"o1-count-unused", "copy-1-fwd", 100, 4, 2, FCP_E_O1_OP, "a count past ndims"},
    {"o1-affine-index", "copy-1-fwd", 130, 1, 1, FCP_E_O1_OP, "an index table on an AFFINE slot"},
    {"o1-none-off", "copy-1-fwd", 196, 4, 1, FCP_E_O1_OP, "off on a slot of kind NONE"},
    {"o1-inner-unused", "copy-1-fwd", 168, 4, 1, FCP_E_O1_OP, "inner on a slot of one element"},
    {"o1-inner", "codelet-5-fwd", 168, 4, k2to28 + 1, FCP_E_O1_OP, "inner above its cap"},
    {"o1-stride", "limit-n-copy-fwd", 172, 4, k2to28 + 1, FCP_E_O1_OP, "a stride above its cap"},
    {"o1-dst-stride-unused", "copy-1-fwd", 140, 4, 1, FCP_E_O1_OP, "a DST stride past ndims"},
    {"o1-src-stride-unused", "copy-1-fwd", 172, 4, 1, FCP_E_O1_OP, "a SRC stride past ndims"},
    {"o1-aux-stride-unused", "hand-cmul-1-fwd", 228, 4, 1, FCP_E_O1_OP, "an AUX stride past ndims"},
    {"o1-dst-reserved-word", "gt-12-scratch-fwd", 348, 4, 1, FCP_E_O1_OP,
     "the reserved word of DST"},
    {"o1-aux-reserved-word", "hand-cmul-1-fwd", 244, 4, 1, FCP_E_O1_OP, "the reserved word of AUX"},
    {"o2-slot-kind-3", "codelet-5-fwd", 160, 1, 3, FCP_E_O2_SLOT, "a new slot kind"},
    {"o2-aux-indexed", "rader-11-a-fwd", 704, 1, 2, FCP_E_O2_SLOT, "an INDEXED AUX"},
    {"o2-roots-stride", "gt-12-rotated-fwd", 380, 4, 1, FCP_E_O2_SLOT,
     "GENERIC roots with a stride"},
    {"o2-src-target", "copy-1-fwd", 161, 1, 2, FCP_E_O2_SLOT, "SRC names no buffer"},
    {"o2-aux-target", "hand-addb-1-fwd", 337, 1, 3, FCP_E_O2_SLOT, "AUX names no buffer"},
    {"o2-aux-table", "hand-cmul-1-fwd", 217, 1, 1, FCP_E_O2_SLOT, "AUX names no table"},
    {"o2-aux-table-kind", "hand-twout-6-fwd", 385, 1, 1, FCP_E_O2_SLOT, "AUX names an index table"},
    {"o2-index-table", "hand-twout-6-fwd", 450, 1, 2, FCP_E_O2_SLOT, "INDEXED names no table"},
    {"o2-index-kind", "hand-twout-6-fwd", 450, 1, 0, FCP_E_O2_SLOT,
     "INDEXED names a COMPLEX table"},
    {"o2-zero-src", "hand-addb-1-fwd", 176, 1, 1, FCP_E_O2_SLOT, "ZERO with a SRC"},
    {"o2-copy-aux", "copy-1-fwd", 192, 1, 1, FCP_E_O2_SLOT, "COPY with an AUX"},
    {"o3-src-off", "codelet-5-fwd", 164, 4, 1, FCP_E_O3_BOUNDS, "a read past the end of IN"},
    {"o3-dst-off", "copy-1-fwd", 132, 4, 1, FCP_E_O3_BOUNDS, "a write past the end of OUT"},
    {"o3-index-off", "gt-12-scratch-fwd", 228, 4, 1, FCP_E_O3_BOUNDS,
     "an INDEXED slot past the end of its index table"},
    {"o3-aux-table", "hand-cmul-1-fwd", 220, 4, 2, FCP_E_O3_BOUNDS, "AUX past the end of a table"},
    {"o3-aux-buffer", "hand-addb-1-fwd", 340, 4, 1, FCP_E_O3_BOUNDS,
     "AUX past the end of a buffer"},
    {"o4-target-len", "rader-11-a-fwd", 289, 1, 3, FCP_E_O4_INDEX_TARGET,
     "an index table for a longer buffer"},
    {"o4-dst", "rader-11-a-fwd", 641, 1, 3, FCP_E_O4_INDEX_TARGET,
     "a DST with a bound above its buffer's length"},
    {"d1-inner-0", "codelet-5-fwd", 136, 4, 0, FCP_E_D1_DENSE,
     "a DST that puts its 5 elements at one address"},
    {"d1-gap", "hand-twout-6-fwd", 292, 4, 2, FCP_E_D1_DENSE, "a DST that skips element 2"},
    {"d1-overlap", "hand-twout-6-fwd", 328, 4, 2, FCP_E_D1_DENSE,
     "a DST that writes element 2 twice"},
    {"d1-stride-2", "limit-strides-fwd", 172, 4, 2, FCP_E_D1_DENSE,
     "a DST that writes every second element"},
    {"d2-not-perm", "rader-11-a-fwd", 201, 1, 0, FCP_E_D2_SCATTER,
     "a scatter through a table without PERM"},
    {"d2-part", "gt-12-scratch-fwd", 292, 4, 2, FCP_E_D2_SCATTER,
     "a scatter of part of a PERM table"},
    {"d3-dst-in", "codelet-5-fwd", 129, 1, 0, FCP_E_D3_DST_TARGET, "a write to IN"},
    {"d3-in-place-src-in", "codelet-5-fwd-ip", 161, 1, 0, FCP_E_D3_DST_TARGET,
     "a slot that names IN, with IN_PLACE"},
    {"d3-in-place-aux-in", "gt-35-rader-inv-ip", 1121, 1, 0, FCP_E_D3_DST_TARGET,
     "an AUX that names IN, with IN_PLACE"},
    {"a1-overlap", "dit-2x2x3-fwd", 329, 1, 2, FCP_E_A1_ALIAS,
     "SRC and DST overlap without being the same slot"},
    {"a1-off", "ct-12-nested-fwd", 596, 4, 1, FCP_E_A1_ALIAS, "in place, but SRC has another off"},
    {"a1-inner", "codelet-5-fwd-ip", 168, 4, 0, FCP_E_A1_ALIAS,
     "in place, but SRC has another inner"},
    {"a1-stride", "hand-twout-6-fwd", 364, 4, 0, FCP_E_A1_ALIAS,
     "in place, but SRC has another stride"},
    {"a1-index", "gt-12-direct-fwd", 338, 1, 0, FCP_E_A1_ALIAS,
     "in place, but SRC has another index table"},
    {"a1-kind", "gt-12-rotated-fwd", 336, 1, 1, FCP_E_A1_ALIAS,
     "in place, but SRC is AFFINE and DST is INDEXED"},
    {"a2-aux-is-dst", "rader-11-a-fwd", 705, 1, 1, FCP_E_A2_AUX_ALIAS, "AUX in DST's buffer"},
    {"a2-aux-same-slot", "hand-addb-1-fwd", 337, 1, 1, FCP_E_A2_AUX_ALIAS, "AUX equal to DST"},
    {"i1-unwritten", "dit-2x2x3-fwd", 201, 1, 2, FCP_E_I1_UNINIT, "a read of unwritten SCRATCH"},
    {"i1-aux", "hand-scratch-1-fwd-ip", 180, 4, 1, FCP_E_I1_UNINIT,
     "a read of unwritten SCRATCH by AUX"},
    {"i1-count", "bluestein-6-fwd", 228, 4, 5, FCP_E_I1_UNINIT,
     "a read of 12 elements, 11 of them written"},
    {"i1-in-place", "hand-twout-6-fwd", 193, 1, 1, FCP_E_I1_UNINIT,
     "unwritten SCRATCH read and written by one op"},
    {"w1-one-over", "limit-work-64-fwd", 268, 4, 4097, FCP_E_W1_WORK,
     "W = 2^34 + 1, nearly all of it from a GENERIC op's r^2"},
    {"f1-in-place", "by-copy-12-fwd-ip", 412, 4, 11, FCP_E_F1_OUT,
     "OUT[11] keeps the input, which does not count as written"},
    {"f1-short", "limit-n-copy-fwd", 100, 4, k2to28 - 1, FCP_E_F1_OUT,
     "the last element unwritten"},

    // Added after format v1 was frozen, for what the mutation sweep (docs/mutation-sweep.tsv) found
    // no test for: the first or last byte, entry, dimension or table, and values far out of range.
    {"h1-short", "copy-1-fwd", 63, 0, 0, FCP_E_H1_HEADER, "shorter than a header"},
    {"h1-magic-0", "copy-1-fwd", 0, 1, 102, FCP_E_H1_HEADER, "the first byte of the magic"},
    {"h1-magic-1", "copy-1-fwd", 1, 1, 99, FCP_E_H1_HEADER, "the second byte of the magic"},
    {"h1-magic-2", "copy-1-fwd", 2, 1, 112, FCP_E_H1_HEADER, "the third byte of the magic"},
    {"h2-header-only", "copy-1-fwd", 64, 0, 0, FCP_E_H2_SIZE_FLAGS, "a header and nothing else"},
    {"h4-n-ops", "copy-1-fwd", 30, 2, 2, FCP_E_H4_OFFSETS, "room for one op, and n_ops = 2"},
    {"h4-past-end", "h4-n-ops", 44, 4, 352, FCP_E_H4_OFFSETS, "the second op is past the end"},
    {"b1-reserved-3", "copy-1-fwd", 67, 1, 1, FCP_E_B1_BUFFER,
     "the last reserved byte of a buffer's kind"},
    {"b1-reserved-15", "copy-1-fwd", 79, 1, 1, FCP_E_B1_BUFFER,
     "the last byte of a buffer's reserved word"},
    {"s1-wrap", "hand-addb-1-fwd", 104, 4, 0xFFFFFFFF, FCP_E_S1_SCRATCH_RANGE,
     "a SCRATCH whose end is 0 in 32 bits"},
    {"t1-reserved-3", "rader-11-a-fwd", 155, 1, 1, FCP_E_T1_TABLE,
     "the last byte of a table's reserved field"},
    {"t1-reserved-15", "hand-cmul-1-fwd", 111, 1, 1, FCP_E_T1_TABLE,
     "the last byte of a table's reserved word"},
    {"t2-wrap", "hand-cmul-1-fwd", 100, 4, k2to28 + 2, FCP_E_T2_TABLE_DATA,
     "a table whose size in 32 bits is that of its 2 entries"},
    {"t2-padding-last", "rader-11-a-fwd", 1143, 1, 1, FCP_E_T2_TABLE_DATA,
     "the last byte of padding is not zero"},
    {"t3-last-entry", "hand-twout-6-fwd", 660, 4, 6, FCP_E_T3_INDEX_BOUND,
     "the last entry of the last table is equal to its bound"},
    {"t4-last-entry", "hand-twout-6-fwd", 660, 4, 3, FCP_E_T4_PERM,
     "the last entry of the last table is there twice"},
    {"o1-generic-1", "hand-cmul-1-fwd", 120, 4, 0x00040101, FCP_E_O1_OP,
     "a GENERIC DFT of radix 1, valid but for that"},
    {"o1-slot-reserved-last", "copy-1-fwd", 159, 1, 1, FCP_E_O1_OP,
     "the last byte of a slot's reserved word"},
    {"o1-none-target", "copy-1-fwd", 193, 1, 1, FCP_E_O1_OP, "a target on a slot of kind NONE"},
    {"o1-none-inner", "copy-1-fwd", 200, 4, 1, FCP_E_O1_OP, "an inner on a slot of kind NONE"},
    {"o1-none-stride", "limit-n-copy-fwd", 204, 4, 1, FCP_E_O1_OP,
     "a stride on a slot of kind NONE"},
    {"o1-none-stride-3", "hand-loops-1-fwd", 384, 4, 1, FCP_E_O1_OP,
     "the fourth stride on a slot of kind NONE"},
    {"o1-count-3", "hand-loops-1-fwd", 280, 4, k2to28 + 1, FCP_E_O1_OP,
     "the fourth count above its cap"},
    {"o1-count-3-1", "hand-loops-1-fwd", 280, 4, 1, FCP_E_O1_OP,
     "the fourth loop has one iteration"},
    {"o1-ndims-3", "hand-loops-1-fwd", 267, 1, 3, FCP_E_O1_OP, "a fourth loop past ndims"},
    {"o1-stride-3", "hand-loops-1-fwd", 320, 4, k2to28 + 1, FCP_E_O1_OP,
     "the fourth stride above its cap"},
    {"o1-aux-inner", "hand-roots-5-fwd", 224, 4, k2to28 + 1, FCP_E_O1_OP,
     "inner of AUX above its cap"},
    {"o2-index-200", "hand-twout-6-fwd", 450, 1, 200, FCP_E_O2_SLOT,
     "INDEXED names a table far past the last"},
    {"o2-index-64", "limit-entries-copy-fwd", 1920, 4, 0x00400002, FCP_E_O2_SLOT,
     "INDEXED names the table after the last of 64"},
    {"o2-aux-table-200", "hand-cmul-1-fwd", 217, 1, 200, FCP_E_O2_SLOT,
     "AUX names a table far past the last"},
    {"o2-cmul-no-aux", "limit-entries-copy-fwd", 1856, 1, 2, FCP_E_O2_SLOT, "CMUL without an AUX"},
    {"o2-aux-table-64", "o2-cmul-no-aux", 1952, 4, 0x00004001, FCP_E_O2_SLOT,
     "AUX names the table after the last of 64"},
    {"o2-roots-stride-3", "hand-loops-1-fwd", 512, 4, 1, FCP_E_O2_SLOT,
     "GENERIC roots with a fourth stride"},
    {"o3-inner-cap", "limit-strides-fwd", 328, 4, k2to28, FCP_E_O3_BOUNDS,
     "an inner at its cap, which no buffer has room for"},
    {"o3-stride-cap", "limit-strides-fwd", 204, 4, k2to28, FCP_E_O3_BOUNDS,
     "a stride at its cap, which no buffer has room for"},
    {"a1-stride-3", "hand-loops-1-fwd", 352, 4, 0, FCP_E_A1_ALIAS,
     "in place, but SRC has another fourth stride"},
    {"i1-last", "hand-twout-6-fwd", 164, 4, 5, FCP_E_I1_UNINIT,
     "a read whose last element is not written"},
    {"i1-hole", "hand-halves-1-fwd", 292, 4, 0, FCP_E_I1_UNINIT,
     "a read of element 3 when 0 and 2 are written"},
    {"i1-hole-next", "i1-hole", 588, 4, 1, FCP_E_I1_UNINIT,
     "the same hole, and no later op reads past it"},
    {"i1-between", "i1-hole-next", 452, 4, 0, FCP_E_I1_UNINIT,
     "a read of element 1 when 2 and then 0 are written"},
};

// Sets the field, or cuts the blob, and says so as the manifest does.
std::string patch(bytes &blob, const negative &g)
{
    if (g.width == 0 && g.at < blob.size()) {
        blob.resize(g.at);
        return std::string(g.base) + " cut to " + std::to_string(g.at) + " bytes: " + g.note;
    }
    if (g.width == 0 || g.at + std::size_t{g.width} > blob.size()) {
        throw std::logic_error(std::string("golden: ") + g.name + " is outside its base");
    }
    std::uint64_t old = 0;
    for (unsigned i = 0; i < g.width; ++i) {
        std::uint8_t &b = blob[g.at + i];
        old |= std::uint64_t{b} << (8 * i);
        b = static_cast<std::uint8_t>(std::uint64_t{g.value} >> (8 * i));
    }
    if (old == g.value) {
        throw std::logic_error(std::string("golden: ") + g.name + " changes nothing");
    }
    return std::string(g.base) + " " + std::to_string(g.at) + "/" + std::to_string(g.width) + " " +
           std::to_string(old) + " -> " + std::to_string(g.value) + ": " + g.note;
}

// ---- The vector files ---------------------------------------------------------------------------

struct vectors {
    std::uint32_t n;
    bool inverse;
    auto operator<=>(const vectors &) const = default;
};

std::string vectors_name(const vectors &v)
{
    char name[32];
    std::snprintf(name, sizeof name, "n%03u-%s.io", v.n, v.inverse ? "inv" : "fwd");
    return name;
}

// x_re, x_im, y_re, y_im: the first accuracy input of docs/prereg.md section 4, and its transform
// in double-double rounded to double.
std::array<std::vector<double>, 4> vector_columns(const vectors &v)
{
    require_golden_length(v.n);
    const ref::vec x = ref::accuracy_inputs(v.n).at(0);
    const ref::vec_dd y = ref::dft_naive(x, v.inverse ? +1 : -1);
    std::array<std::vector<double>, 4> out = {x.re, x.im, {}, {}};
    for (std::size_t k = 0; k < v.n; ++k) {
        out[2].push_back(ref::to_double(y.re[k]));
        out[3].push_back(ref::to_double(y.im[k]));
    }
    return out;
}

std::string vectors_text(const vectors &v)
{
    const auto col = vector_columns(v);
    std::string out;
    for (std::size_t k = 0; k < v.n; ++k) {
        char line[160];
        std::snprintf(line, sizeof line, "%a %a %a %a\n", col[0][k], col[1][k], col[2][k],
                      col[3][k]);
        out += line;
    }
    return out;
}

// ---- The manifest -------------------------------------------------------------------------------

using file_set = std::map<std::string, bytes>; // by file name, so in the manifest's order

// The vector file a loaded plan runs on, or none when it does not run.
std::optional<vectors> vectors_of(const test::loaded_plan &p)
{
    if (fcp_plan_work(p.get()) > kMaxExecWork) {
        return std::nullopt;
    }
    return vectors{fcp_plan_n(p.get()), (fcp_plan_flags(p.get()) & FCP_PLAN_INVERSE) != 0};
}

// The manifest of these files: what is in them (bytes, SHA-256), what the core says of them
// (status, n, flags, work_elems, W), and what this file's tables say (L, source).
std::string manifest_text(const file_set &files, const std::vector<positive> &pos)
{
    struct columns {
        std::string depth = "-";
        std::string source;
    };
    std::map<std::string, columns> rows;
    for (const positive &p : pos) {
        rows[p.name + ".blob"] = {p.depth ? std::to_string(*p.depth) : "-", p.source};
    }
    for (const negative &g : kNegatives) {
        bytes base = files.at(std::string(g.base) + ".blob");
        rows[std::string(g.name) + ".blob"] = {"-", patch(base, g)};
    }
    std::string out =
        "file\tbytes\tsha256\tstatus\tname\tn\tflags\twork_elems\twork\tL\tio\tsource\n";
    for (const auto &[name, data] : files) {
        std::vector<std::string> row(12, "-");
        row[0] = name;
        row[1] = std::to_string(data.size());
        row[2] = test::sha256_hex(data);
        if (name.ends_with(".blob")) {
            const test::loaded_plan p(data);
            row[3] = std::to_string(p.status());
            row[4] = fcp_status_name(p.status());
            if (p.get() != nullptr) {
                row[5] = std::to_string(fcp_plan_n(p.get()));
                row[6] = std::to_string(fcp_plan_flags(p.get()));
                row[7] = std::to_string(fcp_plan_work_elems(p.get()));
                row[8] = std::to_string(fcp_plan_work(p.get()));
                if (const auto v = vectors_of(p)) {
                    row[10] = vectors_name(*v);
                }
            }
            row[9] = rows.at(name).depth;
            row[11] = rows.at(name).source;
        } else {
            const unsigned long n = std::stoul(name.substr(1, 3));
            row[11] = "reference n=" + std::to_string(n) + " " + name.substr(5, 3);
        }
        for (std::size_t i = 0; i < row.size(); ++i) {
            out += row[i] + (i + 1 < row.size() ? "\t" : "\n");
        }
    }
    return out;
}

// ---- --write ------------------------------------------------------------------------------------

file_set build_files(const std::vector<positive> &pos)
{
    file_set files;
    const auto add = [&files](const std::string &name, bytes data) {
        if (!files.emplace(name, std::move(data)).second) {
            throw std::logic_error("golden: two files named " + name);
        }
    };
    const auto load = [](const std::string &name, const bytes &blob, fcp_status want) {
        test::loaded_plan p(blob);
        if (p.status() != want) {
            throw std::runtime_error("golden: " + name + ": fcp_load says " +
                                     fcp_status_name(p.status()) + ", not " +
                                     fcp_status_name(want));
        }
        return p;
    };
    std::set<vectors> used;
    for (const positive &p : pos) {
        bytes blob = format::serialize(p.plan);
        const auto v = vectors_of(load(p.name, blob, FCP_OK));
        if (v.has_value() != p.depth.has_value()) {
            throw std::logic_error("golden: " + p.name + ": L is for exactly the plans that run");
        }
        if (v) {
            used.insert(*v);
        }
        add(p.name + ".blob", std::move(blob));
    }
    for (const negative &g : kNegatives) {
        bytes blob = files.at(std::string(g.base) + ".blob");
        patch(blob, g);
        load(g.name, blob, g.want);
        add(std::string(g.name) + ".blob", std::move(blob));
    }
    for (const vectors &v : used) {
        const std::string text = vectors_text(v);
        add(vectors_name(v), bytes(text.begin(), text.end()));
    }
    return files;
}

int write_golden(const std::filesystem::path &dir)
{
    const std::vector<positive> pos = positives();
    file_set files = build_files(pos);
    const std::string manifest = manifest_text(files, pos);
    files.emplace("MANIFEST.tsv", bytes(manifest.begin(), manifest.end()));
    std::filesystem::create_directories(dir);
    if (!std::filesystem::is_empty(dir)) {
        throw std::runtime_error("golden: " + dir.string() + " is not empty");
    }
    std::size_t total = 0;
    for (const auto &[name, data] : files) {
        std::ofstream f(dir / name, std::ios::binary);
        f.write(reinterpret_cast<const char *>(data.data()),
                static_cast<std::streamsize>(data.size()));
        f.close();
        if (!f) {
            throw std::runtime_error("golden: cannot write " + (dir / name).string());
        }
        total += data.size();
    }
    std::printf("golden: wrote %zu files, %zu bytes\n", files.size(), total);
    return 0;
}

// ---- --check ------------------------------------------------------------------------------------

// How far a COMPLEX table may be from today's planner's: ||a - b||_2 / ||b||_2, the tolerance that
// tests/rader_test.cpp and tests/bluestein_test.cpp use for kernel tables.
constexpr double kTableTolerance = 1e-13;

std::optional<bytes> read_file(const std::filesystem::path &path)
{
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return std::nullopt;
    }
    bytes out{std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()};
    return f.bad() ? std::nullopt : std::optional(std::move(out));
}

// What is different in a committed positive blob, or "".
std::string plan_difference(const bytes &committed, const format::plan &want)
{
    format::plan got;
    try {
        got = format::parse(committed);
    } catch (const std::invalid_argument &e) {
        return e.what();
    }
    std::string tables;
    for (std::size_t i = 0; i < got.tables.size() && i < want.tables.size(); ++i) {
        format::table &g = got.tables[i];
        const format::table &w = want.tables[i];
        if (g.kind != format::kTabComplex || w.kind != format::kTabComplex || g.len() != w.len()) {
            continue;
        }
        double num = 0.0;
        double den = 0.0;
        for (std::size_t k = 0; k < w.re.size(); ++k) {
            num += std::norm(std::complex(g.re[k] - w.re[k], g.im[k] - w.im[k]));
            den += std::norm(std::complex(w.re[k], w.im[k]));
        }
        if (num <= kTableTolerance * kTableTolerance * den) {
            g = w; // close enough, so the exact comparison below passes over the values
        } else {
            tables += " table " + std::to_string(i) + " is off by " +
                      std::to_string(std::sqrt(num / den) / kTableTolerance) +
                      " times the tolerance;";
        }
    }
    return got == want ? "" : "not the plan that is built today;" + tables;
}

// The bits of a vector file's numbers, or none if a line is not four numbers. The text is not
// compared, since %a may spell a number in more than one way.
std::vector<std::uint64_t> vector_bits(const bytes &file)
{
    std::istringstream in(std::string(file.begin(), file.end()));
    std::vector<std::uint64_t> out;
    for (std::string line; std::getline(in, line);) {
        const char *p = line.c_str();
        for (int c = 0; c < 4; ++c) {
            char *end = nullptr;
            out.push_back(std::bit_cast<std::uint64_t>(std::strtod(p, &end)));
            if (end == p || *end != (c < 3 ? ' ' : '\0')) {
                return {};
            }
            p = end + 1;
        }
    }
    return out;
}

// The first line in which two texts differ, from both.
std::string first_difference(const std::string &committed, const std::string &today)
{
    std::istringstream a(committed);
    std::istringstream b(today);
    std::string line_a;
    std::string line_b;
    while (line_a == line_b && (a || b)) {
        std::getline(a, line_a);
        std::getline(b, line_b);
    }
    return "The first difference, committed and today:\n  " + line_a + "\n  " + line_b;
}

int check_golden(const std::filesystem::path &dir)
{
    int differences = 0;
    const auto differs = [&differences](const std::string &name, const std::string &what) {
        std::fprintf(stderr, "golden: %s: %s\n", name.c_str(), what.c_str());
        ++differences;
    };
    const std::vector<positive> pos = positives();
    const file_set today = build_files(pos);
    std::set<std::string> names = {"MANIFEST.tsv", "README.md"};
    for (const auto &[name, _] : today) {
        names.insert(name);
    }
    std::error_code ec; // a directory that is not there has no files
    for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
        const std::string name = entry.path().filename().string();
        if (!name.starts_with(".") && names.count(name) == 0) { // not a .DS_Store
            differs(name, "not a golden file");
        }
    }
    file_set committed;
    for (const std::string &name : names) {
        if (auto data = read_file(dir / name)) {
            committed.emplace(name, std::move(*data));
        } else {
            differs(name, "missing");
        }
    }
    for (const positive &p : pos) {
        if (const auto it = committed.find(p.name + ".blob"); it != committed.end()) {
            if (const std::string what = plan_difference(it->second, p.plan); !what.empty()) {
                differs(it->first, what);
            }
        }
    }
    for (const negative &g : kNegatives) {
        const auto base = committed.find(std::string(g.base) + ".blob");
        const auto it = committed.find(std::string(g.name) + ".blob");
        if (base != committed.end() && it != committed.end()) {
            bytes want = base->second;
            patch(want, g);
            if (it->second != want) {
                differs(it->first, "not its base with the one field changed");
            }
        }
    }
    for (const auto &[name, data] : committed) {
        if (name.ends_with(".io") && vector_bits(data) != vector_bits(today.at(name))) {
            differs(name, "not the reference's numbers");
        }
    }
    if (committed.size() == names.size()) {
        const bytes got = std::move(committed.extract("MANIFEST.tsv").mapped());
        committed.erase("README.md");
        const std::string want = manifest_text(committed, pos);
        if (want != std::string(got.begin(), got.end())) {
            differs("MANIFEST.tsv", "not the manifest of these files. " +
                                        first_difference({got.begin(), got.end()}, want));
        }
    }
    std::printf("golden: %zu files compared with what is built today, %d differences\n",
                today.size(), differences);
    return differences == 0 ? 0 : 1;
}

} // namespace

int main(int argc, char **argv)
{
    try {
        if (argc == 3 && std::string_view(argv[1]) == "--write") {
            return write_golden(argv[2]);
        }
        if (argc == 3 && std::string_view(argv[1]) == "--check") {
            return check_golden(argv[2]);
        }
    } catch (const std::exception &e) {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    std::fprintf(stderr, "usage: fcp_golden_gen --write DIR | --check DIR\n");
    return 2;
}
