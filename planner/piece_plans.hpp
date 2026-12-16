// B3m's pieces as plans (docs/prereg-deviations.md entry 9; docs/planners/b3m.md section 6): what
// the in-context timer runs for a piece the DP asks about. Planner-internal: the timing tools and
// the tests use it.
#pragma once

#include "compose_size.hpp"
#include "dp_costs.hpp"

#include <cstdint>
#include <vector>

namespace fcp::planner::model {

// The map a path puts on a place of `extent` positions (map_path): entry i is f_1(f_2(...f_k(i))),
// a position of the buffer the path's first node had there. Throws std::invalid_argument for an
// empty path, or an entry of 2^32 or more.
std::vector<std::uint32_t> map_of(const map_path &path, std::uint64_t extent);

// The piece p is, as compose.cpp's emit_piece takes it. Throws std::invalid_argument for
// piece_kind::other, which is no piece of the emitter's.
piece_spec spec_of(const piece_ref &p);

// The plan of piece p (emit_piece): through the maps p carries (dp_rules::map_paths) on a mapped
// side the piece reads or writes. Throws std::invalid_argument for a mapped side p carries no map
// for, and what emit_piece throws.
piece_plan plan_of(const piece_ref &p, bool inverse);

// Whether the piece's own ops (after the ZEROs) have the shapes s, as node_ops.hpp writes them:
// what a timer checks before it times a piece's plan for the DP.
bool same_shapes(const piece_plan &p, const shape_list &s);

} // namespace fcp::planner::model
