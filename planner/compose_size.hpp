// What a tree's plan uses, worked out from the tree alone, and the choice of lowering that rests
// on it (docs/lowerings/composition.md). Planner-internal: lower() and lowerable() use it, and the
// tests hold it against the plans.
//
// compose_size.cpp shares no code with the emitter in compose.cpp. The sizes follow the same rules
// (which buffer a step writes, which maps an op reads through), written a second time, so that a
// mistake in either shows up as a difference.
#pragma once

#include "builder.hpp"
#include "fcp/plan.hpp"
#include "fcp/planner/bluestein.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/rader.hpp"
#include "fcp/planner/tree.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace fcp::planner {

// The quantities format v1 caps (docs/format.md sections 2 and 5), each 2^64 - 1 if it passes
// that.
struct plan_size {
    std::uint64_t ops = 0;
    std::uint64_t tables = 0;
    std::uint64_t buffers = 0;    // IN and OUT included
    std::uint64_t work_elems = 0; // the work area: the sum of the SCRATCH lengths
    std::uint64_t work = 0;       // W(P) of rule W1
    std::uint64_t blob_bytes = 0;
    friend bool operator==(const plan_size &, const plan_size &) = default;
};

// The largest plan v1 holds. A test lowers one to put a small tree on either side of it.
struct plan_caps {
    plan_size max{
        4096, 64, 16, std::uint64_t{1} << 28, std::uint64_t{1} << 34, std::uint64_t{1} << 31};
};

// The first cap s passes, in the order ops, buffers, tables, work_elems, work, blob_bytes.
std::optional<v1_limit> first_over(const plan_size &s, const plan_caps &caps = {});

// The sizes of a plan that exists.
plan_size size_of(const format::plan &p);

// The exact sizes of the plan the general emitter writes for t (emit_general), whether or not v1
// holds it. t is well formed, and every good_thomas node in it has the variant scratch.
plan_size general_size(const tree &t, bool in_place);

// The entry point that names t, with its arguments (placement and direction aside).
struct entry_point {
    enum class function : std::uint8_t {
        direct,
        stockham,
        good_thomas,
        good_thomas_ct,
        rader,
        bluestein
    };
    function f = function::direct;
    std::vector<unsigned> radices; // stockham; good_thomas_ct: p, q
    split_order order = split_order::dit;
    bool generic_pass = false;
    std::uint64_t n1 = 0; // good_thomas, good_thomas_ct
    std::uint64_t n2 = 0; // good_thomas
    gt_variant variant = gt_variant::scratch;
    rader_options rader;
    bluestein_options bluestein;
};

// Empty when t is no entry point's tree, or is one that the entry point refuses in both placements
// (a twiddled GENERIC pass in stockham). t is well formed; a recorded K does not matter.
std::optional<entry_point> named(const tree &t);

// The exact sizes of the entry point's own plan for t = its tree, for the two that can pass a cap:
// stockham and rader. Empty for the others: a direct DFT, a codelet and Good-Thomas are far
// below every cap, and bluestein_tree refuses what bluestein refuses, so a Bluestein tree with a
// name has a plan.
std::optional<plan_size> entry_size(const entry_point &e, const tree &t, bool in_place);

// How lower(t, ..., in_place) goes about it: an entry point, else the general emitter, else a
// refusal.
struct lowering_choice {
    std::optional<entry_point> entry;
    std::optional<v1_limit> refused; // set: no lowering; entry is empty
    std::string why;                 // for the message, when refused
};

// Throws std::invalid_argument as compose.hpp says; `who` is the function to name.
lowering_choice choose_lowering(const char *who, const tree &t, bool in_place);

// compose.cpp: the general emitter's plan for t, which asks nothing up front. Only the builder's
// caps and fcp_load can refuse its plan, so a test can hold lowerable() against it.
format::plan emit_general(const tree &t, bool inverse, bool in_place,
                          const builder_limits &limits = {});

// compose.cpp: t emitted by the general emitter in a context of composition.md section 2, as a plan
// of its own. A node runs this way in the context a parent gives it: V = B*m transforms of length
// t.n, element j of vector beta read at position j*V + beta of IN, output k of vector
// beta = c + B*a written at position (k + t.n*a)*B + c of OUT. Format v1 has no root batch count,
// so the plan's n is the context's extent, t.n*B*m (docs/lowerings/composition.md section 10).
//   - src_map, when given, is the src's map: position i of IN is element (*src_map)[i]. It has
//     t.n*B*m entries, each below that. dst_map, the same for OUT, is a permutation.
//   - The plan is out of place. With B = m = 1 and no maps it is emit_general(t, inverse, false),
//     byte for byte; an IN_PLACE root is emit_general's alone.
//   - Its ops are those the emitter writes for t at that place in any parent, up to buffer and
//     table ids and offsets: shapes_in(t, c) of planner/node_ops.hpp, with c's mapped sides those
//     given a map. A Rader node's second transform with the kernel folded in has no plan of its
//     own: it runs in its Rader node's.
// Throws std::invalid_argument for a malformed tree, B or m of 0, or a map that is not as above;
// unlowerable for a context past 2^28 elements or a plan past one of format v1's caps, as the
// builder finds it.
format::plan emit_in_context(const tree &t, std::uint64_t B, std::uint64_t m,
                             const std::vector<std::uint32_t> *src_map,
                             const std::vector<std::uint32_t> *dst_map, bool inverse,
                             const builder_limits &limits = {});

// ---- The maps of the general emitter's nodes ---------------------------------------------------
// compose.cpp's, as functions of a position (composition.md section 2): position pos of the place
// a node hands its child is position f(pos) of the node's own place.

// A Good-Thomas node of length n with these factors in order, on V vectors: its first factor's
// input map (good-thomas.md section 7).
std::function<std::uint64_t(std::uint64_t)>
gt_gather(std::uint64_t n, std::vector<std::uint64_t> factors, std::uint64_t V);
// The same node in context (B, m): its last factor's output map.
std::function<std::uint64_t(std::uint64_t)>
gt_scatter(std::uint64_t n, std::vector<std::uint64_t> factors, std::uint64_t B);
// A Rader node of prime length q on V vectors: the input map of its first transform (rader.md),
// whose positions from (q - 1)*V on hold x_0.
std::function<std::uint64_t(std::uint64_t)> rader_gather(std::uint64_t q, std::uint64_t V);

// ---- Pieces (docs/planners/b3m.md section 6) ---------------------------------------------------

// One piece of the general emitter's output, as B3m times it on its own: what one call of
// planner/node_ops.hpp emits, for a node of length n in context (B, m).
enum class piece_op : std::uint8_t {
    leaf,         // the leaf `leaf` of length n
    codelet_dit,  // the codelet of pass (r, l, after) with TW_IN; edge: it writes the node's dst
    cmul_dit,     // the CMUL before pass (r, l, after)
    codelet_dif,  // the codelet of pass (r, l, after) with TW_OUT; edge: it reads the node's src
    cmul_dif,     // the CMUL after pass (r, l, after)
    kernel_pass,  // pass 1 of radix r of the fused second transform of a Rader node (q, M), whose
                  // context is (M, B, 1), `after` = M / r
    rader,        // a Rader node (q = n, M, padded, fused) without its two transforms
    bluestein,    // a Bluestein node (n, M) without its two transforms
    adapter_copy, // an adapter's COPY
    m1_pass,      // pass (r, l, after) of an M1 tree of length n at the root
};

enum class m1_op : std::uint8_t { plain, twiddled, generic };

struct piece_spec {
    piece_op op = piece_op::leaf;
    std::uint64_t n = 1; // the node's length
    std::uint64_t B = 1;
    std::uint64_t m = 1;
    bool in_place = false; // the node is the root of an IN_PLACE plan
    candidate leaf = candidate::direct;
    unsigned r = 0;
    std::uint64_t l = 1;
    std::uint64_t after = 1;
    bool edge = false;
    std::uint64_t q = 0; // kernel_pass: the length of the Rader node (rader: n is q)
    std::uint64_t M = 0; // rader, kernel_pass, bluestein: the convolution's length
    bool padded = false; // rader
    bool fused = false;  // rader
    adapter_kind adapter = adapter_kind::to_scratch;
    split_order order = split_order::dit; // m1_pass
    m1_op m1 = m1_op::plain;              // m1_pass
    bool on_out = false;                  // m1_pass: it reads and writes OUT
};

// Whether a piece reads its node's src, and writes its node's dst: the places a map can be on.
bool piece_reads_src(const piece_spec &p);
bool piece_writes_dst(const piece_spec &p);

struct piece_plan {
    format::plan plan;
    std::size_t zeros = 0; // the ZERO ops put before the piece's own (b3m.md section 6)
};

// The piece's plan (docs/prereg-deviations.md entry 9; docs/planners/b3m.md section 6): its ops
// as the general emitter writes them at that place, with their tables, reading its node's src as
// IN and writing its node's dst as OUT, or OUT alone (IN_PLACE) for a piece that reads and writes
// one place. Its header n is the larger of the two extents.
//   - src_map, for a piece that reads the src, is the src's map: the place's position i is
//     element (*src_map)[i] of IN, n*B*m entries, shifted down by their least. dst_map, for one
//     that writes the dst, is a permutation of [0, n*B*m).
//   - Before its ops: a ZERO of each interval of a buffer that an op reads before the ops have
//     written it (rule I1's hulls), then of each interval of OUT the ops leave unwritten (F1).
//   - One place: a pass's CMUL, an M1 pass on OUT, and with in_place a leaf, Rader or Bluestein
//     node are IN_PLACE plans on OUT, and take no map.
// Throws std::invalid_argument for a malformed piece or map, unlowerable for one past format v1's
// caps.
piece_plan emit_piece(const piece_spec &p, const std::vector<std::uint32_t> *src_map,
                      const std::vector<std::uint32_t> *dst_map, bool inverse);

} // namespace fcp::planner
