// The features of B2's cost model (docs/planners/b2.md section 2): integer sums over a plan's ops
// of functions of one op's shape. Planner-internal: B2's DP (planner/b2.cpp) adds them up per node,
// and the additivity check recomputes them from a lowered plan.
#pragma once

#include "fcp/plan.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace fcp::planner::model {

// The features, in the order of the coefficient list.
enum feature : std::uint8_t {
    // k.r<r>.<kind>: 7 radices (kRadices) x 3 kinds (notw, twin, twout), radix-major.
    f_codelet_first = 0,
    f_generic_terms = 21,
    f_generic_elems,
    f_cmul,
    f_cadd,
    f_op,
    f_move,
    f_calls,
    f_scalar,
    f_staged,
    f_index,
    f_index_far,
    f_stride2,
    f_stride4,
    f_stride16,
    f_conflict,
    f_tlb,
    f_bytes_l2,
    f_bytes_dram,
    f_table_bytes,
    f_twiddle,
    kFeatures
};
static_assert(kFeatures == 41);

inline constexpr std::array<unsigned, 7> kRadices{2, 3, 4, 5, 7, 8, 16};

// The index of k.r<r>.<kind>, kind 0 notw, 1 twin, 2 twout. r must be one of kRadices.
std::size_t codelet_feature(unsigned r, unsigned kind);

struct feature_info {
    std::string_view name;  // as docs/planners/b2.md writes it
    std::string_view group; // codelet, generic, glue, dispatch, memory, loop, re-indexing, stride,
                            // twiddle
    bool b1prime_fit;       // kept by B1'-fit (docs/prereg.md section 5); every other is 0 there
};

// Every feature, in order.
std::span<const feature_info> features();

using fvec = std::array<std::uint64_t, kFeatures>;

fvec &operator+=(fvec &a, const fvec &b);

// The constants of section 2 (docs/planners/b2.md). T1 and T2 are set by the bend-point rule from
// Stage A's bw.copy cases (bench/bends.hpp, docs/fit.md section 2); fcp_prior refuses to write θ0
// until these defaults are the rule's values. H, S_conf and S_page are fixed.
struct feature_params {
    std::uint64_t l2_bytes = 64 * 1024;         // T1
    std::uint64_t dram_bytes = 8 * 1024 * 1024; // T2
    std::uint64_t far_elems = 4096;             // H
    std::uint64_t conflict_stride = 256;        // S_conf
    std::uint64_t page_stride = 2048;           // S_page
    friend bool operator==(const feature_params &, const feature_params &) = default;
};

// An op as the features see it: the canonical op with every buffer and table id and every offset
// zeroed, whether its DST and SRC are the same slot (core/exec.c then runs a DFT in place), and
// how many of its twiddle multiplications are by exactly 1, -1, i or -i (a DFT with TW_IN or
// TW_OUT; 0 for any other op).
struct op_shape {
    format::op op;
    bool same_slot = false;
    std::uint64_t trivial = 0;
    friend bool operator==(const op_shape &, const op_shape &) = default;
};

// o with its ids and offsets zeroed, and same_slot as core/exec.c decides it; trivial is 0.
op_shape bare(const format::op &o);

// The shape of op i of p, its trivial count read from the twiddle table's values.
op_shape shape_of(const format::plan &p, std::size_t i);

// Every op of p, in order.
std::vector<op_shape> shapes_of(const format::plan &p);

// The bytes one op touches, as the memory features compare them with T1 and T2: 16 per position
// of the spans of DST, SRC and AUX, and 20 per position of an indexed DST or SRC (4 of index).
std::uint64_t footprint_of(const op_shape &s);

// The features of one op.
fvec features_of(const op_shape &s, const feature_params &params);

// The sum over the ops.
fvec features_of(std::span<const op_shape> shapes, const feature_params &params);

// The coefficients, one per feature, each >= 0 and finite.
using theta = std::array<double, kFeatures>;

// sum_f theta[f] * phi[f], in feature order: equal vectors give equal costs, bit for bit.
double cost(const theta &t, const fvec &phi);

// Throws std::invalid_argument unless every coefficient is finite and >= 0.
void check_theta(const theta &t);

} // namespace fcp::planner::model
