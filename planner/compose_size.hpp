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

#include <cstdint>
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

} // namespace fcp::planner
