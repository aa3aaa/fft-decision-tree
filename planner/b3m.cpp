// B3m (b3m.hpp; docs/planners/b3m.md).
#include "b3m.hpp"

#include "fcp/planner/compose.hpp"
#include "fcp/planner/errors.hpp"

#include <map>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace fcp::planner::model {

namespace {

void put(std::string &k, std::uint64_t v, int bytes)
{
    for (int i = 0; i < bytes; ++i) {
        k.push_back(static_cast<char>((v >> (8 * i)) & 0xFF));
    }
}

void put_slot(std::string &k, const format::slot &s)
{
    put(k, s.kind, 1);
    put(k, s.target, 1);
    put(k, s.index, 1);
    put(k, s.off, 4);
    put(k, s.inner, 4);
    for (const std::uint32_t v : s.strides) {
        put(k, v, 4);
    }
}

// The DP's costs: each piece's time asked of the timer once per distinct list of op shapes, each
// root tree's once.
class b3m_costs final : public dp_costs {
  public:
    explicit b3m_costs(piece_timer &t) : timer_(t) {}

    cost_t piece(const piece_ref &p, const shape_list &s) override
    {
        if (p.kind == piece_kind::other) {
            throw std::logic_error("fcp::planner::model::b3m: asked to time what only B2 costs");
        }
        std::string k = shapes_key(s);
        if (const auto it = pieces_.find(k); it != pieces_.end()) {
            return it->second;
        }
        const std::optional<cost_t> t = timer_.piece(p, s);
        const cost_t v = t ? *t : kNoCost;
        if (v == kNoCost) {
            out_.push_back({p, {}, s.size()});
        }
        pieces_.emplace(std::move(k), v);
        return v;
    }

    cost_t whole(const tree &t, bool inverse, bool in_place) override
    {
        std::string k = to_text(t);
        if (const auto it = wholes_.find(k); it != wholes_.end()) {
            return it->second;
        }
        const std::optional<cost_t> got = timer_.whole(t, inverse, in_place);
        const cost_t v = got ? *got : kNoCost;
        if (v == kNoCost) {
            out_.push_back({piece_ref{}, k, 0});
        }
        wholes_.emplace(std::move(k), v);
        return v;
    }

    std::size_t pieces() const
    {
        return pieces_.size();
    }
    std::size_t wholes() const
    {
        return wholes_.size();
    }
    std::vector<no_time> &left_out()
    {
        return out_;
    }

  private:
    piece_timer &timer_;
    std::unordered_map<std::string, cost_t> pieces_;
    std::map<std::string, cost_t> wholes_;
    std::vector<no_time> out_;
};

} // namespace

std::string shapes_key(const shape_list &s)
{
    std::string k;
    k.reserve(s.size() * 128);
    for (const op_shape &x : s) {
        const format::op &o = x.op;
        put(k, o.opcode, 1);
        put(k, o.radix, 1);
        put(k, o.op_flags, 1);
        put(k, o.ndims, 1);
        for (const std::uint32_t c : o.counts) {
            put(k, c, 4);
        }
        put_slot(k, o.dst);
        put_slot(k, o.src);
        put_slot(k, o.aux);
        put(k, x.same_slot ? 1 : 0, 1);
        put(k, x.trivial, 8);
    }
    return k;
}

dp_rules b3m_rules(bool inverse)
{
    dp_rules r;
    r.b3m_lengths = true;
    r.bound_rader_trees = false;
    r.root_ties_by_bytes = true;
    r.inverse = inverse;
    return r;
}

b3m_result b3m(std::uint64_t n, bool inverse, bool in_place, piece_timer &timer)
{
    b3m_costs costs(timer);
    dp_tree found = dp_minimum(n, in_place, costs, b3m_rules(inverse));
    b3m_result out;
    out.time = found.cost;
    out.pieces = costs.pieces();
    out.wholes = costs.wholes();
    out.untimed = std::move(costs.left_out());
    if (found.cost == kNoCost) {
        out.none = "no candidate at the root has a time";
        return out;
    }
    out.chosen = with_kernel_depths(std::move(found.chosen));
    if (!lowerable(out.chosen, in_place)) {
        out.none = "lower() refuses the tree of least time, " + to_text(out.chosen);
        return out;
    }
    out.plan = lower(out.chosen, inverse, in_place);
    out.planned = true;
    return out;
}

} // namespace fcp::planner::model
