#include "piece_plans.hpp"

#include "features.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>

namespace fcp::planner::model {

std::vector<std::uint32_t> map_of(const map_path &path, std::uint64_t extent)
{
    if (path.empty()) {
        throw std::invalid_argument("fcp::planner::model::map_of: an empty path is no map");
    }
    std::vector<std::function<std::uint64_t(std::uint64_t)>> f;
    for (const map_step &s : path) {
        switch (s.k) {
        case map_step::kind::gt_in:
            f.push_back(gt_gather(s.n, s.factors, s.v));
            break;
        case map_step::kind::gt_out:
            f.push_back(gt_scatter(s.n, s.factors, s.v));
            break;
        case map_step::kind::rader_in:
            f.push_back(rader_gather(s.n, s.v));
            break;
        }
    }
    std::vector<std::uint32_t> out(extent);
    for (std::uint64_t i = 0; i < extent; ++i) {
        std::uint64_t pos = i;
        for (std::size_t j = f.size(); j-- > 0;) {
            pos = f[j](pos);
        }
        if (pos > std::numeric_limits<std::uint32_t>::max()) {
            throw std::invalid_argument("fcp::planner::model::map_of: an entry past 2^32");
        }
        out[i] = static_cast<std::uint32_t>(pos);
    }
    return out;
}

piece_spec spec_of(const piece_ref &p)
{
    piece_spec s;
    s.n = p.c.n;
    s.B = p.c.B;
    s.m = p.c.m;
    s.in_place = p.c.in_place;
    s.r = p.r;
    s.l = p.l;
    s.after = p.after;
    s.edge = p.edge;
    switch (p.kind) {
    case piece_kind::leaf:
        s.op = piece_op::leaf;
        s.leaf = p.leaf;
        return s;
    case piece_kind::codelet_dit:
        s.op = piece_op::codelet_dit;
        return s;
    case piece_kind::cmul_dit:
        s.op = piece_op::cmul_dit;
        return s;
    case piece_kind::codelet_dif:
        s.op = piece_op::codelet_dif;
        return s;
    case piece_kind::cmul_dif:
        s.op = piece_op::cmul_dif;
        return s;
    case piece_kind::kernel_pass: // context (M, V, 1); q from the DP
        s.op = piece_op::kernel_pass;
        s.q = p.q;
        s.M = p.c.n;
        return s;
    case piece_kind::rader:
        s.op = piece_op::rader;
        s.M = p.M;
        s.padded = p.padded;
        s.fused = p.fused;
        return s;
    case piece_kind::bluestein:
        s.op = piece_op::bluestein;
        s.M = p.M;
        return s;
    case piece_kind::adapter_copy:
        s.op = piece_op::adapter_copy;
        s.adapter = p.adapter;
        return s;
    case piece_kind::m1_pass:
        s.op = piece_op::m1_pass;
        s.order = p.order;
        s.m1 = p.m1 == m1_kind::plain      ? m1_op::plain
               : p.m1 == m1_kind::twiddled ? m1_op::twiddled
                                           : m1_op::generic;
        s.on_out = p.on_out;
        return s;
    case piece_kind::other:
        break;
    }
    throw std::invalid_argument("fcp::planner::model::spec_of: piece_kind::other is no piece");
}

piece_plan plan_of(const piece_ref &p, bool inverse)
{
    const piece_spec s = spec_of(p);
    std::optional<std::vector<std::uint32_t>> src;
    std::optional<std::vector<std::uint32_t>> dst;
    constexpr std::uint64_t cap = std::uint64_t{1} << 28;
    const bool fits = s.n <= cap && s.B <= cap / s.n && s.m <= cap / (s.n * s.B);
    const bool reads = p.c.src_mapped && piece_reads_src(s);
    const bool writes = p.c.dst_mapped && piece_writes_dst(s);
    if ((reads && p.src_map.empty()) || (writes && p.dst_map.empty())) {
        throw std::invalid_argument(
            "fcp::planner::model::plan_of: a mapped side the piece carries no map for");
    }
    if (fits && reads) {
        src = map_of(p.src_map, s.n * s.B * s.m);
    }
    if (fits && writes) {
        dst = map_of(p.dst_map, s.n * s.B * s.m);
    }
    return emit_piece(s, src ? &*src : nullptr, dst ? &*dst : nullptr, inverse);
}

bool same_shapes(const piece_plan &p, const shape_list &s)
{
    const std::vector<op_shape> all = shapes_of(p.plan);
    if (all.size() != p.zeros + s.size()) {
        return false;
    }
    return std::equal(s.begin(), s.end(), all.begin() + static_cast<std::ptrdiff_t>(p.zeros));
}

} // namespace fcp::planner::model
