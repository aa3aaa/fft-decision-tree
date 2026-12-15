// Stage B's neighbours (neighbours.hpp, docs/planners/neighbours.md).

#include "neighbours.hpp"

#include "builder.hpp"

#include "fcp/planner/compose.hpp"

#include <cstdio>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fcp::planner::sample {

namespace {

// The candidate kinds 1 to 7 in plan_space's rank order.
constexpr candidate kKinds[] = {
    candidate::codelet,     candidate::direct,         candidate::cooley_tukey,
    candidate::good_thomas, candidate::rader_unpadded, candidate::rader_padded,
    candidate::bluestein,
};

[[noreturn]] void refuse(const std::string &why)
{
    throw std::invalid_argument("fcp::planner::sample: " + why);
}

void require_seed(int f)
{
    if (f < 1 || f > 3) {
        refuse("the fit seeds are 1 to 3, not " + std::to_string(f));
    }
}

tree without_depth(tree t)
{
    t.kernel_depth.reset();
    for (tree &c : t.children) {
        c = without_depth(std::move(c));
    }
    return t;
}

// The leaf a pass of radix r runs by default (tree.hpp).
tree default_leaf(unsigned r)
{
    if (is_fixed_radix(r)) {
        return codelet_node(r);
    }
    if (r <= kRadixMax) {
        return direct_node(r);
    }
    refuse("a pass of radix " + std::to_string(r) + " has no default leaf");
}

// The tree each pass of a split runs, leaves written out; t must be in its canonical form.
std::vector<tree> passes_of(const tree &t)
{
    const std::size_t k = t.radices.size();
    if (k < 2) {
        refuse("a split with fewer than two passes");
    }
    std::vector<tree> out;
    if (t.children.size() == k) {
        out = t.children;
    } else if (t.children.size() <= 1) {
        const std::size_t free_pass = t.order == split_order::dit ? 0 : k - 1;
        for (std::size_t i = 0; i < k; ++i) {
            out.push_back(t.children.size() == 1 && i == free_pass ? t.children[0]
                                                                   : default_leaf(t.radices[i]));
        }
    } else {
        refuse("a split's children are none, one or one per pass");
    }
    if (without_depth(stockham_passes_node(t.radices, t.order, out)) != without_depth(t)) {
        refuse("a split not in its canonical form: " + to_text(t));
    }
    return out;
}

void require_children(const tree &t, std::size_t least, std::size_t most)
{
    if (t.children.size() < least || t.children.size() > most) {
        refuse("a node without the children its kind takes: " + to_text(t));
    }
}

// The places below t, which sits at s; `fused` when t is a fused Rader node's second transform.
void walk(const tree &t, const space::slot &s, bool fused, std::vector<std::size_t> &path,
          std::vector<place> &out)
{
    const auto add = [&](std::size_t i, place::takes what, const space::slot &at, const tree &now,
                         bool now_fused) {
        path.push_back(i);
        out.push_back({path, what, at, now});
        walk(now, at, now_fused, path, out);
        path.pop_back();
    };
    switch (t.kind) {
    case candidate::codelet:
    case candidate::direct:
        require_children(t, 0, 0);
        return;
    case candidate::cooley_tukey: {
        const std::vector<tree> passes = passes_of(t);
        const std::size_t k = passes.size();
        for (std::size_t i = 0; i < k; ++i) {
            const space::slot at{t.radices[i], space::position::pass, i == 0 && s.src_mapped,
                                 i + 1 == k && s.dst_mapped, false};
            add(i, fused && i == 0 ? place::takes::fused_pass : place::takes::slot, at, passes[i],
                false);
        }
        return;
    }
    case candidate::good_thomas: {
        require_children(t, 2, t.children.size());
        const std::size_t k = t.children.size();
        for (std::size_t i = 0; i < k; ++i) {
            const space::slot at{t.children[i].n, space::position::factor, i == 0, i + 1 == k,
                                 false};
            add(i, place::takes::slot, at, t.children[i], false);
        }
        return;
    }
    case candidate::rader_unpadded:
    case candidate::rader_padded:
    case candidate::bluestein: {
        require_children(t, 2, 2);
        const bool form_a = t.kind == candidate::rader_unpadded;
        const bool fuse = t.kind != candidate::bluestein && t.fuse;
        add(0, place::takes::slot, {t.m, space::position::any, form_a, false, false}, t.children[0],
            false);
        add(1, fuse ? place::takes::fused : place::takes::slot,
            {t.m, space::position::any, false, false, false}, t.children[1], fuse);
        return;
    }
    case candidate::adapter: {
        require_children(t, 1, 1);
        const bool to_scratch = t.adapter == adapter_kind::to_scratch;
        const space::slot at{t.n, s.pos, to_scratch ? false : s.src_mapped,
                             to_scratch ? s.dst_mapped : false, false};
        add(0, place::takes::inner, at, t.children[0], false);
        return;
    }
    }
    refuse("a node of an unknown kind");
}

tree replaced_at(const tree &t, const place &p, std::size_t depth, const tree &u)
{
    const std::vector<std::size_t> &path = p.path;
    if (depth == path.size()) {
        if (without_depth(t) != without_depth(p.now) || u.n != p.at.n) {
            refuse("a place that is not one of this tree's, or a tree of another length there");
        }
        return u;
    }
    const std::size_t i = path[depth];
    if (t.kind == candidate::cooley_tukey) {
        std::vector<tree> passes = passes_of(t);
        if (i >= passes.size()) {
            refuse("a place that is not below this tree");
        }
        passes[i] = replaced_at(passes[i], p, depth + 1, u);
        return stockham_passes_node(t.radices, t.order, std::move(passes));
    }
    if (i >= t.children.size()) {
        refuse("a place that is not below this tree");
    }
    tree out = t;
    out.children[i] = replaced_at(t.children[i], p, depth + 1, u);
    return out;
}

std::string id_of(int f, std::size_t place)
{
    char buf[24];
    std::snprintf(buf, sizeof buf, "f%dn%02zu", f, place);
    return buf;
}

} // namespace

std::vector<place> places_of(const tree &t)
{
    std::vector<place> out;
    std::vector<std::size_t> path;
    walk(t, {t.n, space::position::any, false, false, false}, false, path, out);
    return out;
}

tree replaced(const tree &t, const place &p, const tree &u)
{
    return without_depth(replaced_at(t, p, 0, u));
}

space::natural count_at(space::plan_space &s, const place &p)
{
    switch (p.what) {
    case place::takes::slot:
        return s.count(p.at);
    case place::takes::fused:
        return s.fused_count(p.at.n);
    case place::takes::inner: {
        space::natural c;
        for (const candidate k : kKinds) {
            c += s.own_count(p.at.n, p.at.pos, k, p.at.src_mapped, p.at.dst_mapped);
        }
        return c;
    }
    case place::takes::fused_pass:
        return 1;
    }
    refuse("a place of an unknown kind");
}

tree tree_at(space::plan_space &s, const place &p, const space::natural &r)
{
    switch (p.what) {
    case place::takes::slot:
        return s.at(p.at, r);
    case place::takes::fused:
        return s.fused_at(p.at.n, r);
    case place::takes::inner: {
        space::natural left = r;
        for (const candidate k : kKinds) {
            const space::natural c =
                s.own_count(p.at.n, p.at.pos, k, p.at.src_mapped, p.at.dst_mapped);
            if (left < c) {
                return s.own_at(k, p.at.n, p.at.src_mapped, p.at.dst_mapped, left);
            }
            left -= c;
        }
        break;
    }
    case place::takes::fused_pass:
        if (r == space::natural(0)) {
            return without_depth(p.now);
        }
        break;
    }
    throw std::out_of_range("fcp::planner::sample: rank " + r.decimal() +
                            " beyond the trees of a place");
}

std::vector<neighbour> neighbours(space::plan_space &s, std::uint64_t n, int f,
                                  const std::vector<tree> &tops, const std::vector<tree> &taken,
                                  const std::function<std::uint64_t()> &next,
                                  neighbour_stats *stats, std::size_t count,
                                  std::uint64_t max_tries)
{
    require_seed(f);
    s.count(n, false); // std::invalid_argument for an n outside [1, 2^20]
    // The top plans with a place below the root, with their places.
    std::vector<std::size_t> from;
    std::vector<std::vector<place>> places;
    for (std::size_t j = 0; j < tops.size(); ++j) {
        if (tops[j].n != n) {
            refuse("a top plan of length " + std::to_string(tops[j].n) + ", not " +
                   std::to_string(n));
        }
        s.rank(tops[j], false); // a tree of the plan space, or std::invalid_argument
        std::vector<place> p = places_of(tops[j]);
        if (!p.empty()) {
            from.push_back(j);
            places.push_back(std::move(p));
        }
    }
    plan_set seen; // the top plans, taken, then the places'
    for (const tree &t : tops) {
        seen.add(t, plan_hash(t));
    }
    for (const tree &t : taken) {
        seen.add(t, plan_hash(t));
    }
    neighbour_stats st;
    std::vector<neighbour> out;
    const space::natural j_count(static_cast<std::uint64_t>(from.size()));
    while (out.size() < count && !from.empty()) {
        bool placed = false;
        for (std::uint64_t tries = 0; tries < max_tries && !placed; ++tries) {
            const std::size_t j = space::uniform_below(j_count, next).to_u64();
            const std::vector<place> &ps = places[j];
            const std::size_t i =
                space::uniform_below(space::natural(static_cast<std::uint64_t>(ps.size())), next)
                    .to_u64();
            const place &p = ps[i];
            const tree u = tree_at(s, p, space::uniform_below(count_at(s, p), next));
            ++st.draws;
            if (without_depth(u) == without_depth(p.now)) {
                // The tree that was there: the top plan itself, which has a plan and is in the
                // sample. A repeat, found without lowering anything.
                ++st.repeats;
                continue;
            }
            tree t = replaced(tops[from[j]], p, u);
            space::natural rank;
            try {
                rank = s.rank(t, false);
            } catch (const std::invalid_argument &e) {
                // An edit never leaves the space; this would be a fault of places_of.
                throw std::logic_error(std::string("fcp::planner::sample: a neighbour outside "
                                                   "the plan space: ") +
                                       e.what());
            }
            if (!lowerable(t, false)) {
                ++st.no_plan;
                continue;
            }
            std::size_t size = 0;
            const std::uint64_t h = plan_hash(t, &size);
            if (seen.find(t, h) != nullptr) {
                ++st.repeats;
                continue;
            }
            seen.add(t, h);
            neighbour nb;
            nb.plan = {id_of(f, out.size() + 1), std::move(rank), std::move(t), h, size};
            nb.from = from[j];
            nb.place = i;
            out.push_back(std::move(nb));
            placed = true;
        }
        if (!placed) {
            break;
        }
    }
    st.empty = count - out.size();
    if (stats != nullptr) {
        *stats = st;
    }
    return out;
}

} // namespace fcp::planner::sample
