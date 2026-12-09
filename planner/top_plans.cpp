// The plans of a length with the least cost (top_plans.hpp, docs/planners/top-plans.md).

#include "top_plans.hpp"

#include "b1prime_dp.hpp"
#include "builder.hpp"
#include "candidates.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/counts.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>

namespace fcp::planner::top {

namespace {

using space::natural;
using space::position;
using space::slot;

// The candidate kinds in rank order (docs/planners/plan-space.md section 3).
constexpr std::array<candidate, 7> kKinds = {
    candidate::codelet,     candidate::direct,         candidate::cooley_tukey,
    candidate::good_thomas, candidate::rader_unpadded, candidate::rader_padded,
    candidate::bluestein,
};

bool fixed(std::uint64_t n)
{
    return n <= 16 && is_fixed_radix(static_cast<unsigned>(n));
}

bool is_conv(candidate k)
{
    return k == candidate::rader_unpadded || k == candidate::rader_padded ||
           k == candidate::bluestein;
}

// The d with d | v and 1 < d <= v, ascending.
std::vector<std::uint64_t> divisors(std::uint64_t v)
{
    std::vector<std::uint64_t> d = proper_divisors(v);
    std::reverse(d.begin(), d.end());
    if (v > 1) {
        d.push_back(v);
    }
    return d;
}

slot at(std::uint64_t n, position pos, bool src, bool dst)
{
    return {n, pos, src, dst, false};
}

partial open_any(const slot &s)
{
    partial p;
    p.what = open::any;
    p.s = s;
    return p;
}

partial open_kind(const slot &s, candidate k)
{
    partial p;
    p.what = open::kind;
    p.s = s;
    p.k = k;
    return p;
}

partial open_rest(std::uint64_t b, bool dst)
{
    partial p;
    p.what = open::rest;
    p.b = b;
    p.dst = dst;
    return p;
}

partial open_gt_rest(std::uint64_t b)
{
    partial p;
    p.what = open::gt_rest;
    p.b = b;
    return p;
}

partial open_second(candidate k, std::uint64_t M)
{
    partial p;
    p.what = open::second;
    p.k = k;
    p.b = M;
    return p;
}

partial chosen(tree node, std::vector<partial> kids = {})
{
    partial p;
    p.node = std::move(node);
    p.kids = std::move(kids);
    return p;
}

partial leaf(candidate k, std::uint64_t n)
{
    return chosen(k == candidate::codelet ? codelet_node(n) : direct_node(n));
}

tree node_of(candidate k, std::uint64_t n)
{
    tree t;
    t.kind = k;
    t.n = n;
    return t;
}

// ---- Trees from partial trees ---------------------------------------------------------------

// The tree of p, an open place filled by fill(place, parent) when fill is given; a whole tree
// otherwise. rest, gt_rest and second are filled at their parent.
struct builder {
    space::plan_space *space = nullptr; // null: refuse an open place

    [[noreturn]] static void refuse()
    {
        throw std::logic_error("fcp::planner::top: a place is still open");
    }

    tree build(const partial &p) const
    {
        switch (p.what) {
        case open::none:
            break;
        case open::any:
            if (space == nullptr) {
                refuse();
            }
            return space->at(p.s, natural());
        case open::kind:
            if (space == nullptr) {
                refuse();
            }
            return space->own_at(p.k, p.s.n, p.s.src_mapped, p.s.dst_mapped, natural());
        case open::rest:
        case open::gt_rest:
        case open::second:
            throw std::logic_error("fcp::planner::top: a rest or a second transform without "
                                   "its node");
        }
        const tree &t = p.node;
        switch (t.kind) {
        case candidate::codelet:
        case candidate::direct:
            return t;
        case candidate::cooley_tukey: {
            std::vector<unsigned> radices = t.radices;
            std::vector<tree> passes;
            for (const partial &q : p.kids) {
                if (q.what == open::rest) {
                    if (space == nullptr) {
                        refuse();
                    }
                    space->rest_at(q.b, q.dst, natural(), radices, passes);
                } else {
                    passes.push_back(build(q));
                }
            }
            return stockham_passes_node(std::move(radices), t.order, std::move(passes));
        }
        case candidate::good_thomas: {
            std::vector<tree> factors;
            for (const partial &q : p.kids) {
                if (q.what == open::gt_rest) {
                    if (space == nullptr) {
                        refuse();
                    }
                    space->gt_rest_at(q.b, natural(), factors);
                } else {
                    factors.push_back(build(q));
                }
            }
            return gt_node(gt_variant::scratch, std::move(factors));
        }
        case candidate::rader_unpadded:
        case candidate::rader_padded:
        case candidate::bluestein: {
            tree first = build(p.kids.at(0));
            const partial &q = p.kids.at(1);
            tree second;
            bool fuse = t.fuse;
            if (q.what == open::second) {
                if (space == nullptr) {
                    refuse();
                }
                const slot unfused = at(q.b, position::any, false, false);
                fuse = space->count(unfused).is_zero();
                second = fuse ? space->fused_at(q.b, natural()) : space->at(unfused, natural());
            } else {
                second = build(q);
            }
            if (t.kind == candidate::rader_unpadded) {
                return rader_a_node(t.n, std::move(first), std::move(second), std::nullopt, fuse);
            }
            if (t.kind == candidate::rader_padded) {
                return rader_b_node(t.n, t.m, std::move(first), std::move(second), std::nullopt,
                                    fuse);
            }
            return bluestein_node(t.n, t.m, std::move(first), std::move(second));
        }
        case candidate::adapter:
            return adapter_node(t.adapter, build(p.kids.at(0)));
        }
        throw std::logic_error("fcp::planner::top: a node of no kind");
    }
};

// ---- One choice at the first open place ------------------------------------------------------

// The first open place in the order of rank significance (a node's children in order, a split's
// open rest and a Good-Thomas node's open factors last), as a path of kid indices from the root.
bool first_open(const partial &p, std::vector<std::size_t> &path)
{
    if (p.what != open::none) {
        return true;
    }
    for (std::size_t i = 0; i < p.kids.size(); ++i) {
        path.push_back(i);
        if (first_open(p.kids[i], path)) {
            return true;
        }
        path.pop_back();
    }
    return false;
}

// One way to fill an open place: the kids that replace it in its parent (its node, at the root),
// with a radix appended to a split parent, or the fusion of a convolution parent set.
struct choice {
    std::vector<partial> kids;
    std::optional<unsigned> radix;
    std::optional<bool> fuse;
};

// The trees of kind k (own) at s as one choice each, where they are a node with places still
// open, or a leaf.
partial own_option(candidate k, const slot &s)
{
    if (k == candidate::codelet || k == candidate::direct) {
        return leaf(k, s.n);
    }
    return open_kind(s, k);
}

std::vector<choice> options(space::plan_space &space, const partial &place)
{
    std::vector<choice> out;
    const auto one = [&](partial q) {
        choice c;
        c.kids.push_back(std::move(q));
        out.push_back(std::move(c));
    };
    switch (place.what) {
    case open::none:
        break;
    case open::any: {
        const slot &s = place.s;
        for (const candidate k : kKinds) {
            if (!space.own_count(s.n, s.pos, k, s.src_mapped, s.dst_mapped).is_zero()) {
                one(own_option(k, s));
            }
            if ((s.src_mapped || s.in_place) &&
                !space.own_count(s.n, s.pos, k, false, s.dst_mapped).is_zero()) {
                slot inner = s;
                inner.src_mapped = false;
                inner.in_place = false;
                tree a;
                a.kind = candidate::adapter;
                a.n = s.n;
                a.adapter = adapter_kind::to_scratch;
                one(chosen(a, {own_option(k, inner)}));
            }
            if ((s.dst_mapped || s.in_place) &&
                !space.own_count(s.n, s.pos, k, s.src_mapped, false).is_zero()) {
                slot inner = s;
                inner.dst_mapped = false;
                inner.in_place = false;
                tree a;
                a.kind = candidate::adapter;
                a.n = s.n;
                a.adapter = adapter_kind::in_place_by_copy;
                one(chosen(a, {own_option(k, inner)}));
            }
        }
        return out;
    }
    case open::kind: {
        const slot &s = place.s;
        const std::uint64_t n = s.n;
        if (place.k == candidate::cooley_tukey) {
            for (const std::uint64_t a : divisors(n)) {
                if (a == n) {
                    break;
                }
                const slot first = at(a, position::pass, s.src_mapped, false);
                if (space.count(first).is_zero() ||
                    space.rest_count(n / a, s.dst_mapped).is_zero()) {
                    continue;
                }
                for (const split_order order : {split_order::dit, split_order::dif}) {
                    tree t = node_of(candidate::cooley_tukey, n);
                    t.order = order;
                    t.radices = {static_cast<unsigned>(a)};
                    one(chosen(t, {open_any(first), open_rest(n / a, s.dst_mapped)}));
                }
            }
        } else if (place.k == candidate::good_thomas) {
            for (const std::uint64_t a : divisors(n)) {
                if (a == n) {
                    break;
                }
                if (std::gcd(a, n / a) != 1) {
                    continue;
                }
                const slot first = at(a, position::factor, true, false);
                if (space.count(first).is_zero() || space.gt_rest_count(n / a).is_zero()) {
                    continue;
                }
                tree t = node_of(candidate::good_thomas, n);
                t.variant = gt_variant::scratch;
                one(chosen(t, {open_any(first), open_gt_rest(n / a)}));
            }
        } else if (is_conv(place.k)) {
            for (const std::uint64_t M : convolution_lengths(place.k, n)) {
                const slot first =
                    at(M, position::any, place.k == candidate::rader_unpadded, false);
                natural second = space.count(at(M, position::any, false, false));
                if (place.k != candidate::bluestein) {
                    second += space.fused_count(M);
                }
                if (space.count(first).is_zero() || second.is_zero()) {
                    continue;
                }
                tree t = node_of(place.k, n);
                t.m = M;
                one(chosen(t, {open_any(first), open_second(place.k, M)}));
            }
        } else {
            throw std::logic_error("fcp::planner::top: a leaf kind left open");
        }
        return out;
    }
    case open::rest: {
        const std::uint64_t b = place.b;
        for (const std::uint64_t p : divisors(b)) {
            choice c;
            c.radix = static_cast<unsigned>(p);
            if (p == b) {
                const slot last = at(b, position::pass, false, place.dst);
                if (space.count(last).is_zero()) {
                    continue;
                }
                c.kids.push_back(open_any(last));
            } else {
                const slot pass = at(p, position::pass, false, false);
                if (space.count(pass).is_zero() || space.rest_count(b / p, place.dst).is_zero()) {
                    continue;
                }
                c.kids.push_back(open_any(pass));
                c.kids.push_back(open_rest(b / p, place.dst));
            }
            out.push_back(std::move(c));
        }
        return out;
    }
    case open::gt_rest: {
        const std::uint64_t b = place.b;
        for (const std::uint64_t a : divisors(b)) {
            choice c;
            if (a == b) {
                const slot last = at(b, position::factor, false, true);
                if (space.count(last).is_zero()) {
                    continue;
                }
                c.kids.push_back(open_any(last));
            } else {
                if (std::gcd(a, b / a) != 1) {
                    continue;
                }
                const slot factor = at(a, position::factor, false, false);
                if (space.count(factor).is_zero() || space.gt_rest_count(b / a).is_zero()) {
                    continue;
                }
                c.kids.push_back(open_any(factor));
                c.kids.push_back(open_gt_rest(b / a));
            }
            out.push_back(std::move(c));
        }
        return out;
    }
    case open::second: {
        const std::uint64_t M = place.b;
        const slot unfused = at(M, position::any, false, false);
        if (!space.count(unfused).is_zero()) {
            choice c;
            c.kids.push_back(open_any(unfused));
            c.fuse = false;
            out.push_back(std::move(c));
        }
        if (place.k == candidate::bluestein) {
            return out;
        }
        for (const std::uint64_t a : divisors(M)) {
            if (a == M) {
                break;
            }
            if (!fixed(a) || space.rest_count(M / a, false).is_zero()) {
                continue;
            }
            tree t = node_of(candidate::cooley_tukey, M);
            t.order = split_order::dit;
            t.radices = {static_cast<unsigned>(a)};
            choice c;
            c.kids.push_back(chosen(t, {leaf(candidate::codelet, a), open_rest(M / a, false)}));
            c.fuse = true;
            out.push_back(std::move(c));
        }
        return out;
    }
    }
    throw std::logic_error("fcp::planner::top: options of a chosen node");
}

// Every partial tree p becomes with one choice at its first open place.
std::vector<partial> expand(space::plan_space &space, const partial &p)
{
    std::vector<std::size_t> path;
    if (!first_open(p, path)) {
        throw std::logic_error("fcp::planner::top: expand of a whole tree");
    }
    const partial *place = &p;
    for (const std::size_t i : path) {
        place = &place->kids[i];
    }
    std::vector<partial> out;
    for (choice &c : options(space, *place)) {
        partial q = p;
        if (path.empty()) {
            q = std::move(c.kids.at(0));
            out.push_back(std::move(q));
            continue;
        }
        partial *parent = &q;
        for (std::size_t j = 0; j + 1 < path.size(); ++j) {
            parent = &parent->kids[path[j]];
        }
        const std::size_t i = path.back();
        if (c.radix) {
            parent->node.radices.push_back(*c.radix);
        }
        if (c.fuse) {
            parent->node.fuse = *c.fuse;
        }
        parent->kids.erase(parent->kids.begin() + static_cast<std::ptrdiff_t>(i));
        parent->kids.insert(parent->kids.begin() + static_cast<std::ptrdiff_t>(i),
                            std::make_move_iterator(c.kids.begin()),
                            std::make_move_iterator(c.kids.end()));
        out.push_back(std::move(q));
    }
    return out;
}

// ---- The search -----------------------------------------------------------------------------

// FNV-1a, 64 bits: a plan's bytes are compared in full when it matches.
std::uint64_t fnv1a(const std::vector<std::uint8_t> &bytes)
{
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (const std::uint8_t x : bytes) {
        h ^= x;
        h *= 0x100000001b3ull;
    }
    return h;
}

std::vector<std::uint8_t> plan_bytes(const tree &t)
{
    return format::serialize(lower(t, false, false));
}

struct item {
    cost_t key = 0;
    natural rank;
    std::uint64_t seq = 0;
    bool whole = false;
    partial p;
    tree t; // whole
};

// The order of the queue, as a max-heap's "less": the least (key, rank, seq) on top.
struct later {
    bool operator()(const item &a, const item &b) const
    {
        if (a.key != b.key) {
            return a.key > b.key;
        }
        if (a.rank != b.rank) {
            return b.rank < a.rank;
        }
        return a.seq > b.seq;
    }
};

} // namespace

bool is_whole(const partial &p)
{
    if (p.what != open::none) {
        return false;
    }
    return std::all_of(p.kids.begin(), p.kids.end(), [](const partial &q) { return is_whole(q); });
}

tree to_tree(const partial &p)
{
    return builder{}.build(p);
}

std::vector<tree> passes_of(const tree &t)
{
    if (t.kind != candidate::cooley_tukey) {
        throw std::invalid_argument("fcp::planner::top: passes_of a node that is no split");
    }
    if (t.children.size() == t.radices.size()) {
        return t.children;
    }
    std::vector<tree> passes;
    for (const unsigned r : t.radices) {
        passes.push_back(fixed(r) ? codelet_node(r) : direct_node(r));
    }
    if (t.children.size() == 1) {
        passes[t.order == split_order::dit ? 0 : passes.size() - 1] = t.children[0];
    } else if (!t.children.empty()) {
        throw std::invalid_argument("fcp::planner::top: a split of " +
                                    std::to_string(t.radices.size()) + " passes and " +
                                    std::to_string(t.children.size()) + " children");
    }
    return passes;
}

partial whole(const tree &t)
{
    partial p;
    p.node = t;
    p.node.children.clear();
    for (const tree &k : t.kind == candidate::cooley_tukey ? passes_of(t) : t.children) {
        p.kids.push_back(whole(k));
    }
    return p;
}

bool admits(const partial &p, const tree &t)
{
    switch (p.what) {
    case open::any:
        return t.n == p.s.n;
    case open::kind:
        return t.n == p.s.n && t.kind == p.k;
    case open::rest:
    case open::gt_rest:
    case open::second:
        return true;
    case open::none:
        break;
    }
    const tree &u = p.node;
    if (u.kind != t.kind || u.n != t.n) {
        return false;
    }
    const auto kids_admit = [&](const std::vector<tree> &ts, open rest) {
        const bool open_end = !p.kids.empty() && p.kids.back().what == rest;
        const std::size_t chosen = p.kids.size() - (open_end ? 1 : 0);
        if (open_end ? ts.size() <= chosen : ts.size() != chosen) {
            return false;
        }
        for (std::size_t i = 0; i < chosen; ++i) {
            if (!admits(p.kids[i], ts[i])) {
                return false;
            }
        }
        return true;
    };
    switch (t.kind) {
    case candidate::codelet:
    case candidate::direct:
        return true;
    case candidate::cooley_tukey:
        return u.order == t.order && t.radices.size() >= u.radices.size() &&
               std::equal(u.radices.begin(), u.radices.end(), t.radices.begin()) &&
               kids_admit(passes_of(t), open::rest);
    case candidate::good_thomas:
        return kids_admit(t.children, open::gt_rest);
    case candidate::rader_unpadded:
    case candidate::rader_padded:
    case candidate::bluestein:
        if (t.children.size() != 2 || !admits(p.kids.at(0), t.children[0])) {
            return false;
        }
        if (p.kids.at(1).what == open::second) {
            return true;
        }
        return u.fuse == t.fuse && admits(p.kids[1], t.children[1]);
    case candidate::adapter:
        return u.adapter == t.adapter && t.children.size() == 1 &&
               admits(p.kids.at(0), t.children[0]);
    }
    return false;
}

std::uint64_t length_of(const partial &p)
{
    switch (p.what) {
    case open::none:
        return p.node.n;
    case open::any:
    case open::kind:
        return p.s.n;
    case open::rest:
    case open::gt_rest:
    case open::second:
        return p.b;
    }
    throw std::logic_error("fcp::planner::top: length_of");
}

std::vector<found> least(space::plan_space &space, std::uint64_t n, ranking &r, std::size_t count,
                         const std::function<bool(const tree &)> &exclude, const search_options &o,
                         search_stats *stats)
{
    search_stats local;
    search_stats &st = stats != nullptr ? *stats : local;
    st = {};
    std::vector<found> out;
    if (count == 0) {
        return out;
    }
    const builder fill{&space};
    std::vector<item> heap;
    std::uint64_t seq = 0;
    const auto offer = [&](partial q) {
        item it;
        it.seq = seq++;
        if (is_whole(q)) {
            it.t = to_tree(q);
            if (o.plans_only && !lowerable(it.t, false)) {
                ++st.no_plan;
                return;
            }
            it.key = r.cost(it.t);
            if (it.key == kNoPlan) {
                if (o.plans_only) {
                    // The ranking says no plan where lowerable says there is one.
                    throw std::logic_error("fcp::planner::top: no cost for " + to_text(it.t) +
                                           ", which has a plan");
                }
                ++st.no_plan;
                return;
            }
            it.whole = true;
            it.rank = space.rank(it.t, false);
        } else {
            it.key = r.bound(q);
            if (it.key == kNoPlan) {
                ++st.unbounded;
                return;
            }
            it.rank = space.rank(fill.build(q), false);
            it.p = std::move(q);
        }
        heap.push_back(std::move(it));
        std::push_heap(heap.begin(), heap.end(), later{});
        ++st.queued;
    };
    offer(open_any(at(n, position::any, false, false)));

    // The plans found, by the hash of their bytes: on a match the earlier plan is lowered again
    // and compared byte for byte.
    std::unordered_multimap<std::uint64_t, std::size_t> seen;
    while (!heap.empty() && out.size() < count) {
        std::pop_heap(heap.begin(), heap.end(), later{});
        item it = std::move(heap.back());
        heap.pop_back();
        if (++st.steps > o.max_steps) {
            throw std::runtime_error("fcp::planner::top: more than " + std::to_string(o.max_steps) +
                                     " steps at n = " + std::to_string(n));
        }
        if (!it.whole) {
            for (partial &q : expand(space, it.p)) {
                offer(std::move(q));
            }
            continue;
        }
        if (exclude && exclude(it.t)) {
            ++st.excluded;
            continue;
        }
        if (o.plans_only) {
            const std::vector<std::uint8_t> bytes = plan_bytes(it.t);
            const std::uint64_t h = fnv1a(bytes);
            bool same = false;
            const auto [lo, hi] = seen.equal_range(h);
            for (auto i = lo; i != hi && !same; ++i) {
                same = plan_bytes(out[i->second].chosen) == bytes;
            }
            if (same) {
                ++st.same_plan;
                continue;
            }
            seen.emplace(h, out.size());
        }
        out.push_back({std::move(it.t), it.key, std::move(it.rank)});
    }
    return out;
}

// ---- B1′'s op count -------------------------------------------------------------------------

namespace {

cost_t plus(cost_t a, cost_t b)
{
    return (a == kNoPlan || b == kNoPlan) ? kNoPlan : a + b;
}

cost_t times(std::uint64_t k, cost_t a)
{
    return a == kNoPlan ? kNoPlan : a * k;
}

} // namespace

// The least count over the trees a place takes, from the closed forms of docs/planners/b1prime.md
// section 2. A place's maps and in_place change no count, so a slot is (n, position) here.
struct b1prime_ranking::impl {
    count_rules rules = executed_rules();
    // Built for its check alone: a twiddled codelet costs its codelet and r CMULs in the objective,
    // which the closed forms below take as given (b1prime.md section 1). It throws otherwise.
    count_dp check{rules};
    std::unordered_map<std::uint64_t, cost_t> any_, kinds_, rests_, gt_rests_, fused_;

    cost_t count_of(const tree &t) const
    {
        return objective(tree_count(t, rules));
    }

    static std::uint64_t key(std::uint64_t a, std::uint64_t b)
    {
        return (a << 24) ^ b; // a <= 2^28, b < 2^24 where it matters (positions and kinds)
    }

    // The least over the trees of kind k at n (not adapters; an adapter costs its child).
    cost_t kind(std::uint64_t n, candidate k)
    {
        const std::uint64_t id = (n << 4) | static_cast<std::uint64_t>(k);
        if (const auto it = kinds_.find(id); it != kinds_.end()) {
            return it->second;
        }
        cost_t best = kNoPlan;
        switch (k) {
        case candidate::codelet:
            if (fixed(n)) {
                best = count_of(codelet_node(n));
            }
            break;
        case candidate::direct:
            if (n >= 1 && n <= kRadixMax) {
                best = count_of(direct_node(n));
            }
            break;
        case candidate::cooley_tukey:
            for (const std::uint64_t a : divisors(n)) {
                if (a == n) {
                    break;
                }
                best = std::min(best, plus(times(n / a, any(a, position::pass)), rest(n / a, n)));
            }
            break;
        case candidate::good_thomas:
            for (const std::uint64_t a : divisors(n)) {
                if (a == n) {
                    break;
                }
                if (std::gcd(a, n / a) == 1) {
                    best = std::min(
                        best, plus(times(n / a, any(a, position::factor)), gt_rest(n / a, n)));
                }
            }
            break;
        case candidate::rader_unpadded:
        case candidate::rader_padded:
        case candidate::bluestein:
            for (const std::uint64_t M : convolution_lengths(k, n)) {
                best = std::min(best,
                                plus(plus(any(M, position::any), second(k, M)), conv_own(k, n, M)));
            }
            break;
        case candidate::adapter:
            throw std::logic_error("fcp::planner::top: the kind of an adapter");
        }
        kinds_.emplace(id, best);
        return best;
    }

    // A convolution's own count: Rader M CMULs and p ADDBs, Bluestein 2n + M CMULs.
    static cost_t conv_own(candidate k, std::uint64_t n, std::uint64_t M)
    {
        return k == candidate::bluestein ? cost_t{6} * (2 * n + M) : cost_t{6} * M + cost_t{2} * n;
    }

    // Any tree at (n, pos): a pass takes no split, a factor no Good-Thomas node.
    cost_t any(std::uint64_t n, position pos)
    {
        const std::uint64_t id = (n << 2) | static_cast<std::uint64_t>(pos);
        if (const auto it = any_.find(id); it != any_.end()) {
            return it->second;
        }
        cost_t best = kNoPlan;
        for (const candidate k : kKinds) {
            if ((k == candidate::cooley_tukey && pos == position::pass) ||
                (k == candidate::good_thomas && pos == position::factor)) {
                continue;
            }
            best = std::min(best, kind(n, k));
        }
        any_.emplace(id, best);
        return best;
    }

    // The passes of a split of n after those chosen, b their product: each n/r times its tree,
    // and 6n for its twiddles.
    cost_t rest(std::uint64_t b, std::uint64_t n)
    {
        const std::uint64_t id = key(n, b);
        if (const auto it = rests_.find(id); it != rests_.end()) {
            return it->second;
        }
        cost_t best = kNoPlan;
        for (const std::uint64_t p : divisors(b)) {
            cost_t v = plus(times(n / p, any(p, position::pass)), cost_t{6} * n);
            if (p != b) {
                v = plus(v, rest(b / p, n));
            }
            best = std::min(best, v);
        }
        rests_.emplace(id, best);
        return best;
    }

    // The factors of a Good-Thomas node of n after those chosen, b their product.
    cost_t gt_rest(std::uint64_t b, std::uint64_t n)
    {
        const std::uint64_t id = key(n, b);
        if (const auto it = gt_rests_.find(id); it != gt_rests_.end()) {
            return it->second;
        }
        cost_t best = kNoPlan;
        for (const std::uint64_t a : divisors(b)) {
            if (a == b) {
                best = std::min(best, times(n / b, any(b, position::factor)));
            } else if (std::gcd(a, b / a) == 1) {
                best =
                    std::min(best, plus(times(n / a, any(a, position::factor)), gt_rest(b / a, n)));
            }
        }
        gt_rests_.emplace(id, best);
        return best;
    }

    // A fused second transform of M: a DIT split whose pass 1 is a codelet. It counts as the split
    // it is (b1prime.md section 1: the kernel replaces the CMULs Rader counts on its own).
    cost_t fused(std::uint64_t M)
    {
        if (const auto it = fused_.find(M); it != fused_.end()) {
            return it->second;
        }
        cost_t best = kNoPlan;
        for (const std::uint64_t a : divisors(M)) {
            if (a == M) {
                break;
            }
            if (fixed(a)) {
                best =
                    std::min(best, plus(times(M / a, kind(a, candidate::codelet)), rest(M / a, M)));
            }
        }
        fused_.emplace(M, best);
        return best;
    }

    cost_t second(candidate k, std::uint64_t M)
    {
        const cost_t unfused = any(M, position::any);
        return k == candidate::bluestein ? unfused : std::min(unfused, fused(M));
    }

    // The least count over the trees that complete p.
    cost_t value(const partial &p)
    {
        switch (p.what) {
        case open::any:
            return any(p.s.n, p.s.pos);
        case open::kind:
            return kind(p.s.n, p.k);
        case open::rest:
        case open::gt_rest:
        case open::second:
            throw std::logic_error("fcp::planner::top: a rest valued without its node");
        case open::none:
            break;
        }
        const tree &t = p.node;
        const std::uint64_t n = t.n;
        switch (t.kind) {
        case candidate::codelet:
        case candidate::direct:
            return count_of(t);
        case candidate::adapter:
            return value(p.kids.at(0));
        case candidate::cooley_tukey: {
            cost_t v = 0;
            std::size_t chosen_passes = 0;
            for (const partial &q : p.kids) {
                if (q.what == open::rest) {
                    v = plus(v, rest(q.b, n));
                } else {
                    v = plus(v, times(n / length_of(q), value(q)));
                    ++chosen_passes;
                }
            }
            return plus(v, cost_t{6} * n * (chosen_passes - 1));
        }
        case candidate::good_thomas: {
            cost_t v = 0;
            for (const partial &q : p.kids) {
                v = plus(v, q.what == open::gt_rest ? gt_rest(q.b, n)
                                                    : times(n / length_of(q), value(q)));
            }
            return v;
        }
        case candidate::rader_unpadded:
        case candidate::rader_padded:
        case candidate::bluestein: {
            const std::uint64_t M = length_of(p.kids.at(0));
            const partial &q = p.kids.at(1);
            const cost_t s = q.what == open::second ? second(t.kind, M) : value(q);
            return plus(plus(value(p.kids.at(0)), s), conv_own(t.kind, n, M));
        }
        }
        throw std::logic_error("fcp::planner::top: a node of no kind");
    }
};

b1prime_ranking::b1prime_ranking() : m_(std::make_unique<impl>()) {}

b1prime_ranking::~b1prime_ranking() = default;

cost_t b1prime_ranking::bound(const partial &p)
{
    return m_->value(p);
}

cost_t b1prime_ranking::cost(const tree &t)
{
    return m_->count_of(t);
}

} // namespace fcp::planner::top
