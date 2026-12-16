// B2's DP (b2.hpp; docs/planners/b2.md sections 4 and 5).
//
// The state is a node's context (node_ops.hpp). For each context the DP keeps the best tree of each
// category below, found lazily: a parent asks for the best of the categories a position allows.
// Every cost is an exact integer (cost_t), so the DP's sum over a tree is the plan's dot product
// and a tie is a true tie, which the fixed order of the loops breaks: the categories in the order
// of the enum, then the lower radix or factor, the codelet before a tree with a CMUL, DIT before
// DIF, the smaller M, unfused before fused.
//
// The costs come from a dp_costs (dp_costs.hpp): θ·φ for B2, B2⁻ and B1′-fit, measured times for
// B3m (b3m.hpp), whose rules (dp_rules) also change its convolution lengths, rader()'s trees and
// the root's ties.
#include "b2.hpp"
#include "b2_top.hpp"

#include "builder.hpp"
#include "candidates.hpp"
#include "compose_size.hpp"
#include "dp_costs.hpp"
#include "node_ops.hpp"

#include "fcp/planner/compose.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/goodthomas.hpp"
#include "fcp/planner/rader.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fcp::planner::model {

using namespace fcp::format;

fixed_theta to_fixed(const theta &t)
{
    check_theta(t);
    fixed_theta f;
    double top = 0.0;
    for (const double v : t) {
        top = std::max(top, v);
    }
    if (top == 0.0) {
        return f;
    }
    f.exp = std::ilogb(top) - 51; // top * 2^-exp is in [2^51, 2^52)
    for (std::size_t i = 0; i < kFeatures; ++i) {
        f.q[i] = static_cast<std::uint64_t>(std::llround(std::ldexp(t[i], -f.exp)));
    }
    return f;
}

cost_t cost(const fixed_theta &t, const fvec &phi)
{
    cost_t c = 0;
    for (std::size_t f = 0; f < kFeatures; ++f) {
        c += cost_t{t.q[f]} * phi[f];
    }
    return c;
}

double predicted(const fixed_theta &t, cost_t c)
{
    return std::ldexp(static_cast<double>(c), t.exp);
}

namespace {

constexpr cost_t kInf = ~cost_t{0};
constexpr std::uint64_t kLengthLimit = std::uint64_t{1} << 20;

cost_t plus(cost_t a, cost_t b)
{
    return (a == kInf || b == kInf) ? kInf : a + b;
}

bool fixed(std::uint64_t n)
{
    return n <= 16 && is_fixed_radix(static_cast<unsigned>(n));
}

// The trees of a context, by category, in the order ties are broken. Which a position takes
// (docs/planners/b2.md section 4): a split's pass is no split (a pass split again is a longer
// split), a Good-Thomas factor no Good-Thomas node (its factors are the node's), and an adapter
// wraps what its position takes.
enum cat : std::uint8_t {
    leaf_default, // codelet n; direct n for an n <= 64 without a codelet; direct 1
    leaf_other,   // direct n for an n with a codelet (GENERIC)
    split,        // a split (cooley_tukey)
    gt,           // a flat Good-Thomas node of variant scratch
    conv,         // Rader (a), (b), Bluestein
    adapter,      // to_scratch or in_place_by_copy around any tree but an adapter
    adapter_pass, // the same around a tree a pass takes
    adapter_gt,   // the same around a tree a Good-Thomas factor takes
    fused,        // a Rader node's second transform with the kernel folded into pass 1
    split_np,     // a split other than the DIT split of two default passes (a named Good-Thomas
                  // tree's second factor, kept out at the root)
    kCats
};
using catmask = std::uint16_t;
constexpr catmask bit(cat k)
{
    return static_cast<catmask>(1u << k);
}
constexpr catmask kLeaves = bit(leaf_default) | bit(leaf_other);
constexpr catmask kAnyTree = kLeaves | bit(split) | bit(gt) | bit(conv) | bit(adapter);
constexpr catmask kPass = kLeaves | bit(gt) | bit(conv) | bit(adapter_pass);
constexpr catmask kFactor = kLeaves | bit(split) | bit(conv) | bit(adapter_gt);

catmask without(catmask m, catmask out)
{
    return static_cast<catmask>(m & ~out);
}

// A twiddled pass of radix r that is not its codelet.
catmask not_codelet(std::uint64_t r)
{
    return fixed(r) ? without(kPass, bit(leaf_default)) : kPass;
}

// What an adapter of category k wraps.
catmask adapter_child(cat k)
{
    return k == adapter ? without(kAnyTree, bit(adapter))
                        : without(k == adapter_pass ? kPass : kFactor, bit(k));
}

// ---- Keys -----------------------------------------------------------------------------------

struct key {
    std::uint64_t x = 0, y = 0, z = 0;
    friend bool operator==(const key &, const key &) = default;
};

struct key_hash {
    std::size_t operator()(const key &k) const noexcept
    {
        std::uint64_t h = 0x9E3779B97F4A7C15ull;
        for (const std::uint64_t v : {k.x, k.y, k.z}) {
            h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
            h ^= h >> 31;
            h *= 0xBF58476D1CE4E5B9ull;
        }
        return static_cast<std::size_t>(h ^ (h >> 29));
    }
};

template <class V> using memo = std::unordered_map<key, V, key_hash>;

// The costs of the pieces, open addressing in one array: a lookup touches one place, where a node
// of std::unordered_map is another. Key (x, y) with x != 0; x = 0 marks a free slot. It is a cache:
// at kMaxSlots it is emptied rather than grown, so it holds at most 256 MiB, and a piece it no
// longer holds is costed again, to the same value.
class piece_memo {
  public:
    piece_memo() : slots_(std::size_t{1} << 16) {}

    const cost_t *find(std::uint64_t x, std::uint64_t y) const
    {
        for (std::size_t i = start(x, y);; i = (i + 1) & mask()) {
            const slot &s = slots_[i];
            if (s.x == x && s.y == y) {
                return &s.v;
            }
            if (s.x == 0) {
                return nullptr;
            }
        }
    }

    void insert(std::uint64_t x, std::uint64_t y, cost_t v)
    {
        if (4 * (used_ + 1) > 3 * slots_.size()) {
            if (slots_.size() < kMaxSlots) {
                grow();
            } else {
                std::fill(slots_.begin(), slots_.end(), slot{});
                used_ = 0;
            }
        }
        place(x, y, v);
        ++used_;
    }

  private:
    struct slot {
        std::uint64_t x = 0, y = 0;
        cost_t v = 0;
    };
    static constexpr std::size_t kMaxSlots = std::size_t{1} << 23; // of 32 bytes

    std::size_t mask() const
    {
        return slots_.size() - 1;
    }
    std::size_t start(std::uint64_t x, std::uint64_t y) const
    {
        return key_hash{}(key{x, y, 0}) & mask();
    }
    void place(std::uint64_t x, std::uint64_t y, cost_t v)
    {
        std::size_t i = start(x, y);
        while (slots_[i].x != 0) {
            i = (i + 1) & mask();
        }
        slots_[i] = {x, y, v};
    }
    void grow()
    {
        std::vector<slot> old(2 * slots_.size());
        old.swap(slots_);
        for (const slot &s : old) {
            if (s.x != 0) {
                place(s.x, s.y, s.v);
            }
        }
    }

    std::vector<slot> slots_;
    std::size_t used_ = 0;
};

std::uint64_t flags_of(const context &c)
{
    return (c.src_mapped ? 1u : 0u) | (c.dst_mapped ? 2u : 0u) | (c.in_place ? 4u : 0u);
}

key ctx_key(const context &c, std::uint64_t tag = 0)
{
    return {c.n, c.B | (c.m << 32), flags_of(c) | (tag << 8)};
}

context canonical(std::uint64_t n)
{
    context c;
    c.n = n;
    return c;
}

// ---- Piece references (dp_costs.hpp) --------------------------------------------------------

piece_ref leaf_ref(const context &c, candidate kind)
{
    piece_ref p;
    p.kind = piece_kind::leaf;
    p.c = c;
    p.leaf = kind;
    return p;
}

piece_ref pass_ref(piece_kind k, const context &c, std::uint64_t r, std::uint64_t l,
                   std::uint64_t after, bool edge)
{
    piece_ref p;
    p.kind = k;
    p.c = c;
    p.r = static_cast<unsigned>(r);
    p.l = l;
    p.after = after;
    p.edge = edge;
    return p;
}

piece_ref conv_ref(piece_kind k, const context &c, std::uint64_t M, bool padded, bool fused)
{
    piece_ref p;
    p.kind = k;
    p.c = c;
    p.q = c.n;
    p.M = M;
    p.padded = padded;
    p.fused = fused;
    return p;
}

piece_ref adapter_ref(const context &c, adapter_kind kind)
{
    piece_ref p;
    p.kind = piece_kind::adapter_copy;
    p.c = c;
    p.adapter = kind;
    return p;
}

piece_ref m1_ref(const context &root, std::uint64_t r, std::uint64_t l, std::uint64_t m,
                 split_order order, m1_kind kind, bool on_out)
{
    piece_ref p;
    p.kind = piece_kind::m1_pass;
    p.c = root;
    p.r = static_cast<unsigned>(r);
    p.l = l;
    p.after = m;
    p.order = order;
    p.m1 = kind;
    p.on_out = on_out;
    return p;
}

// ---- Choices --------------------------------------------------------------------------------

// A best of one category at one context, as a parent refers to it.
struct ref {
    context c;
    cat k = leaf_default;
};

// One pass of a split, then the rest of its passes.
struct step {
    std::uint64_t r = 0;
    bool codelet = false; // the pass is its codelet with the twiddles folded in; else `child`
    ref child;
    bool rest_nonnamed = false; // the rest is the best one that an M1 entry point does not name
};

enum class rest_variant : std::uint8_t { any, nonnamed, without_default_pass, multi, last };

// How the best of a category at a context is made.
struct choice {
    candidate kind = candidate::direct;
    split_order order = split_order::dit;
    adapter_kind adapter = adapter_kind::to_scratch;
    bool fuse = false;
    std::uint64_t first = 0; // a split's or a Good-Thomas node's first radix or factor; a
                             // convolution's M
    bool first_codelet = false;
    ref a, b; // the first pass or factor, or a convolution's two transforms; an adapter's child
    rest_variant rest = rest_variant::any;
    step next; // the rest's first step, for without_default_pass
};

// Indices into dp::paths_, for dp_rules::map_paths.
constexpr std::int32_t kNoMap = -1;     // an unmapped side
constexpr std::int32_t kUnreached = -2; // a context child() has not reached yet

// The best of each category at one context. Choices are not kept: build() makes the category's
// choice again from the costs below it, and checks that it gives this cost.
struct node {
    std::array<cost_t, kCats> cost{};
    std::uint16_t done = 0; // bit k: cost[k] is known
    // With map_paths: the maps of the context's src and dst as the DP first reached it.
    std::int32_t src_path = kUnreached, dst_path = kUnreached;
};

// The map a child call composes on its parent's place, on either side (compose.cpp); none where
// the child has its parent's place as it is, or a transient.
struct map_link {
    const map_step *src = nullptr;
    const map_step *dst = nullptr;
};

// A Good-Thomas node's map at context c, factors `before` and then f.
map_step gt_step(map_step::kind k, const context &c, const std::vector<std::uint64_t> &before,
                 std::uint64_t f)
{
    map_step s;
    s.k = k;
    s.n = c.n;
    s.v = k == map_step::kind::gt_out ? c.B : c.B * c.m;
    s.factors = before;
    s.factors.push_back(f);
    return s;
}

// The passes of a split after its first (DIT) or from a pass on (DIF): the best, and the best that
// an M1 entry point does not name (twiddled passes all codelets, the free pass a leaf).
struct rest_entry {
    cost_t any = kInf, nonnamed = kInf;
    step any_step, nonnamed_step;
};

// The factors of a Good-Thomas node from one on: the best with one factor or more, and with two or
// more.
struct gt_entry {
    cost_t any = kInf, multi = kInf;
    step any_step, multi_step; // step.r: the factor; step.child: its tree
};

std::size_t index_of(const std::vector<std::uint64_t> &divs, std::uint64_t b)
{
    return static_cast<std::size_t>(std::lower_bound(divs.begin(), divs.end(), b) - divs.begin());
}

// The rests of one node's splits, by the index of b in divisors(n): the passes b from l = n / b on.
// They live while the node's split is costed or built, not longer.
struct split_tables {
    explicit split_tables(const std::vector<std::uint64_t> &d)
        : divs(d), dit(d.size()), dif(d.size()), dit_done(d.size(), 0), dif_done(d.size(), 0)
    {
    }
    const std::vector<std::uint64_t> &divs;
    std::vector<rest_entry> dit, dif;
    std::vector<std::uint8_t> dit_done, dif_done;
};

// The same for one Good-Thomas node: its factors b after before = n / b.
struct gt_tables {
    explicit gt_tables(const std::vector<std::uint64_t> &d)
        : divs(d), rest(d.size()), done(d.size(), 0)
    {
    }
    const std::vector<std::uint64_t> &divs;
    std::vector<gt_entry> rest;
    std::vector<std::uint8_t> done;
};

template <class Step> void offer(cost_t &best, Step &at, cost_t v, const Step &s)
{
    if (v < best) {
        best = v;
        at = s;
    }
}

// ---- The DP ---------------------------------------------------------------------------------

class dp {
    friend class bounds; // the top-plans bounds below, which cost partial trees by these pieces

  public:
    dp(dp_costs &costs, const dp_rules &r) : costs_(&costs), o_(r.options), rules_(r) {}

    // The best tree at the root and its cost; kInf (tree empty) when no candidate has a cost.
    dp_tree root(std::uint64_t n, bool in_place);
    // The best tree with each top-level choice at the root (dp_root_choices).
    std::vector<root_choice> root_choices(std::uint64_t n, bool in_place);

  private:
    // The cost of piece p, whose ops `emit` appends, or kInf when they do not fit format v1.
    template <class Emit> cost_t own(const piece_ref &p, Emit &&emit) const
    {
        shape_list s;
        try {
            emit(s);
        } catch (const unlowerable &) {
            return kInf;
        }
        if (!rules_.map_paths || p.kind == piece_kind::other) {
            return costs_->piece(p, s);
        }
        return costs_->piece(with_maps(p), s);
    }
    // The same for what only B2 costs (piece_kind::other).
    template <class Emit> cost_t own(Emit &&emit) const
    {
        return own(piece_ref{}, std::forward<Emit>(emit));
    }

    // A piece's cost, kept under (kind, edge, r, u, v, w): the arguments its ops depend on, in
    // x = kind (bits 0 to 2) | edge (bit 3) | r (bits 4 to 27) | w (bits 28 to 55) and
    // y = u | v << 32. r, u, v and w are counts of elements: one of 2^28 or more has no plan (the
    // piece's emitter throws), and such a piece is not kept.
    template <class Emit>
    cost_t piece(const piece_ref &p, unsigned kind, std::uint64_t r, bool edge, std::uint64_t u,
                 std::uint64_t v, std::uint64_t w, Emit &&emit)
    {
        constexpr std::uint64_t lim = std::uint64_t{1} << 24;
        constexpr std::uint64_t elems = std::uint64_t{1} << 28;
        if (r >= lim || u >= elems || v >= elems || w >= elems) {
            return own(p, std::forward<Emit>(emit));
        }
        const std::uint64_t x = kind | (std::uint64_t{edge} << 3) | (r << 4) | (w << 28);
        const std::uint64_t y = u | (v << 32);
        if (const cost_t *hit = pieces_.find(x, y)) {
            return *hit;
        }
        const cost_t c = own(p, std::forward<Emit>(emit));
        pieces_.insert(x, y, c);
        return c;
    }

    const std::vector<std::uint64_t> &divisors(std::uint64_t v);

    // A reference into nodes_ stays valid through later insertions (std::unordered_map keeps its
    // elements in place), so a caller may hold one while it costs what lies below.
    node &at(const context &c)
    {
        auto [it, fresh] = nodes_.try_emplace(ctx_key(c));
        if (fresh) {
            it->second.cost.fill(kInf);
        }
        return it->second;
    }
    cost_t cat_cost(const context &c, cat k);
    cost_t fill(node &e, const context &c, cat k);
    cost_t category(const context &c, cat k, choice &how);

    // With map_paths: while it lives, the pieces the DP costs are c's, with c's maps.
    class map_scope {
      public:
        map_scope(dp &d, const context &c) : d_(d), src_(d.cur_src_), dst_(d.cur_dst_)
        {
            if (d.rules_.map_paths) {
                const node &e = d.at(c);
                d.cur_src_ = std::max(e.src_path, kNoMap);
                d.cur_dst_ = std::max(e.dst_path, kNoMap);
            }
        }
        ~map_scope()
        {
            d_.cur_src_ = src_;
            d_.cur_dst_ = dst_;
        }
        map_scope(const map_scope &) = delete;
        map_scope &operator=(const map_scope &) = delete;

      private:
        dp &d_;
        std::int32_t src_;
        std::int32_t dst_;
    };
    cost_t child(const context &c, catmask mask, ref &out, const map_link &link = {});
    // With map_paths: the path of a side of a context child() first reaches, from its parent's.
    std::int32_t reach(std::int32_t parent, const map_step *s, bool mapped);
    map_path path_of(std::int32_t i) const;
    // p with the maps of the context being costed, and for kernel_pass its Rader node's q.
    piece_ref with_maps(const piece_ref &p) const;
    cost_t eval(const ref &r, const context &c);

    cost_t leaf(const context &c, bool dflt);
    // each, when given, gets the best of each top-level choice (root_choices): a split's
    // non-named best for each order and first radix, a convolution's for each kind and M, an
    // adapter's for each kind.
    cost_t split_best(const context &c, split_tables &T, bool excl_named, bool excl_pair,
                      choice &how, cost_t *nonnamed = nullptr, choice *nonnamed_how = nullptr,
                      std::vector<std::pair<cost_t, choice>> *each = nullptr);
    cost_t gt_best(const context &c, gt_tables &G, bool excl_named, choice &how);
    cost_t conv_best(const context &c, choice &how,
                     std::vector<std::pair<cost_t, choice>> *each = nullptr);
    cost_t adapter_best(const context &c, cat k, choice &how,
                        std::vector<std::pair<cost_t, choice>> *each = nullptr);
    cost_t fused_best(const context &c, split_tables &T, choice &how);
    const rest_entry &dit_rest(split_tables &T, std::uint64_t b, const context &c);
    const rest_entry &dif_rest(split_tables &T, std::uint64_t b, const context &c);
    // chain: the factors before b, on the DP's call stack (map_paths: the last factor's map).
    const gt_entry &gt_rest(gt_tables &G, std::uint64_t b, const context &c,
                            std::vector<std::uint64_t> &chain);
    // The DIT rest b without the one default pass b (the pair a named Good-Thomas tree takes).
    cost_t dit_rest_without_default(split_tables &T, std::uint64_t b, const context &c, step &s);

    cost_t codelet_dit_cost(std::uint64_t r, std::uint64_t l, std::uint64_t after, const context &c,
                            bool edge);
    cost_t cmul_dit_cost(std::uint64_t r, std::uint64_t l, std::uint64_t after, const context &c);
    cost_t codelet_dif_cost(std::uint64_t r, std::uint64_t l, std::uint64_t after, const context &c,
                            bool edge);
    cost_t cmul_dif_cost(std::uint64_t r, std::uint64_t l, std::uint64_t after, const context &c);
    cost_t twiddled_tree_dit(std::uint64_t r, std::uint64_t l, std::uint64_t after,
                             const context &c, bool last, ref &t);
    cost_t twiddled_tree_dif(std::uint64_t r, std::uint64_t l, std::uint64_t after,
                             const context &c, bool first, ref &t);

    // The root's named candidates (docs/planners/b2.md section 5). each, when given, gets M1's
    // best tree for each order and first radix.
    cost_t m1_best(std::uint64_t n, bool in_place, tree &t,
                   std::vector<root_choice> *each = nullptr);
    // Each ordered list of Good-Thomas factors at the root, the factors' trees the DP's best, as
    // gt_best(c, G, true, how) takes them.
    void gt_lists(const context &c, std::vector<root_choice> &out);
    std::vector<tree> named_gt_trees(std::uint64_t n);
    std::vector<tree> named_rader_trees(std::uint64_t n);
    // The general emitter's ops of a tree rader() writes, but its COPYs: a lower bound on the cost
    // of its plan (docs/planners/b2.md section 5).
    cost_t rader_floor(const tree &t, bool in_place) const;
    cost_t lowered_cost(const tree &t, bool in_place) const;

    // The convolution lengths a convolution of kind takes at n.
    std::vector<std::uint64_t> conv_lengths(candidate kind, std::uint64_t n) const
    {
        return rules_.b3m_lengths ? b3m_lengths(kind, n) : convolution_lengths(kind, n);
    }

    tree build(const ref &r);
    tree build_conv(const context &c, const choice &how);
    tree build_split(const context &c, const choice &how, split_tables &T);
    tree build_gt(const context &c, const choice &how, gt_tables &G);

    dp_costs *costs_;
    b2_options o_;
    dp_rules rules_;
    memo<node> nodes_;
    piece_memo pieces_;
    memo<cost_t> evals_; // B2⁻: a canonical choice costed in another context
    memo<tree> trees_;   // B2⁻: the trees of canonical choices
    std::unordered_map<std::uint64_t, std::vector<std::uint64_t>> divisors_;

    // map_paths (docs/planners/b3m.md section 6). A path is an index into paths_, whose entries
    // each compose one step on their parent's; kNoMap is no map.
    struct path_node {
        map_step step;
        std::int32_t parent = kNoMap;
    };
    std::vector<path_node> paths_;
    std::int32_t cur_src_ = kNoMap; // the maps of the context being costed
    std::int32_t cur_dst_ = kNoMap;
    std::uint64_t folded_q_ = 0; // the Rader node whose fused second transform is being costed
};

const std::vector<std::uint64_t> &dp::divisors(std::uint64_t v)
{
    if (const auto it = divisors_.find(v); it != divisors_.end()) {
        return it->second;
    }
    std::vector<std::uint64_t> d = proper_divisors(v); // the largest first
    std::reverse(d.begin(), d.end());
    if (v > 1) {
        d.push_back(v);
    }
    return divisors_.emplace(v, std::move(d)).first->second;
}

std::int32_t dp::reach(std::int32_t parent, const map_step *s, bool mapped)
{
    if (!mapped) {
        if (s != nullptr) {
            throw std::logic_error("fcp::planner::model::b2: a map on a child's unmapped side");
        }
        return kNoMap;
    }
    if (s == nullptr) {
        if (parent < 0) {
            throw std::logic_error("fcp::planner::model::b2: a mapped child of an unmapped place");
        }
        return parent;
    }
    paths_.push_back({*s, parent});
    return static_cast<std::int32_t>(paths_.size() - 1);
}

map_path dp::path_of(std::int32_t i) const
{
    map_path out;
    for (; i >= 0; i = paths_[static_cast<std::size_t>(i)].parent) {
        out.push_back(paths_[static_cast<std::size_t>(i)].step);
    }
    std::reverse(out.begin(), out.end());
    return out;
}

piece_ref dp::with_maps(const piece_ref &p) const
{
    piece_ref q = p;
    q.src_map = path_of(cur_src_);
    q.dst_map = path_of(cur_dst_);
    if (q.src_map.empty() == p.c.src_mapped || q.dst_map.empty() == p.c.dst_mapped) {
        throw std::logic_error(
            "fcp::planner::model::b2: the maps of a piece of kind " +
            std::to_string(static_cast<int>(p.kind)) + " are not those of its " + "context (n " +
            std::to_string(p.c.n) + ", B " + std::to_string(p.c.B) + ", m " +
            std::to_string(p.c.m) + ", mapped " + std::to_string(int{p.c.src_mapped}) +
            std::to_string(int{p.c.dst_mapped}) + "; paths " + std::to_string(q.src_map.size()) +
            " " + std::to_string(q.dst_map.size()) + ")");
    }
    if (p.kind == piece_kind::kernel_pass) {
        q.q = folded_q_;
    }
    return q;
}

// The best of category k at c, and its choice (how): the same each time it is asked.
cost_t dp::category(const context &c, cat k, choice &how)
{
    const map_scope maps(*this, c);
    switch (k) {
    case leaf_default:
        return leaf(c, true);
    case leaf_other:
        return leaf(c, false);
    case split:
    case split_np: {
        split_tables T(divisors(c.n));
        return split_best(c, T, false, k == split_np, how);
    }
    case gt: {
        gt_tables G(divisors(c.n));
        return gt_best(c, G, false, how);
    }
    case conv:
        return conv_best(c, how);
    case adapter:
    case adapter_pass:
    case adapter_gt:
        return adapter_best(c, k, how);
    case fused: {
        split_tables T(divisors(c.n));
        return fused_best(c, T, how);
    }
    case kCats:
        break;
    }
    throw std::logic_error("fcp::planner::model::b2: no category kCats");
}

cost_t dp::fill(node &e, const context &c, cat k)
{
    choice how;
    const cost_t v = category(c, k, how);
    e.cost[k] = v;
    e.done = static_cast<std::uint16_t>(e.done | bit(k));
    return v;
}

cost_t dp::cat_cost(const context &c, cat k)
{
    node &e = at(c);
    return (e.done & bit(k)) != 0 ? e.cost[k] : fill(e, c, k);
}

cost_t dp::child(const context &c, catmask mask, ref &out, const map_link &link)
{
    const bool reduced = o_.state == dp_state::length;
    const context where = reduced ? canonical(c.n) : c;
    node &e = at(where);
    if (rules_.map_paths && e.src_path == kUnreached) {
        e.src_path = reach(cur_src_, link.src, where.src_mapped);
        e.dst_path = reach(cur_dst_, link.dst, where.dst_mapped);
    }
    cost_t best = kInf;
    std::optional<cat> pick;
    for (std::uint8_t i = 0; i < kCats; ++i) {
        const cat k = static_cast<cat>(i);
        if ((mask & bit(k)) == 0) {
            continue;
        }
        const cost_t v = (e.done & bit(k)) != 0 ? e.cost[k] : fill(e, where, k);
        if (v < best) {
            best = v;
            pick = k;
        }
    }
    if (!pick) {
        return kInf;
    }
    out = {where, *pick};
    return reduced ? eval(out, c) : best;
}

// B2⁻: the canonical choice r, costed where it runs.
cost_t dp::eval(const ref &r, const context &c)
{
    if (c == r.c) {
        return cat_cost(r.c, r.k);
    }
    const key k = ctx_key(c, static_cast<std::uint64_t>(r.k) + 1);
    if (const auto it = evals_.find(k); it != evals_.end()) {
        return it->second;
    }
    const tree t = build(r);
    const cost_t v = own([&](shape_list &s) {
        shape_list part = shapes_in(t, c, r.k == fused);
        s.insert(s.end(), part.begin(), part.end());
    });
    evals_.emplace(k, v);
    return v;
}

cost_t dp::leaf(const context &c, bool dflt)
{
    const std::uint64_t n = c.n;
    candidate kind = candidate::direct;
    if (dflt) {
        if (fixed(n)) {
            kind = candidate::codelet;
        } else if (n > kRadixMax) {
            return kInf;
        }
    } else if (!fixed(n)) {
        return kInf;
    }
    return own(leaf_ref(c, kind), [&](shape_list &s) { leaf_ops(kind, c, s); });
}

// ---- Pieces ---------------------------------------------------------------------------------
//
// Each piece's ops depend on the arguments its key holds, and on nothing else (node_ops.cpp).

cost_t dp::codelet_dit_cost(std::uint64_t r, std::uint64_t l, std::uint64_t after, const context &c,
                            bool edge)
{
    const std::uint64_t M = after * c.m;
    return piece(
        pass_ref(piece_kind::codelet_dit, c, r, l, after, edge), 1, r, edge, l, M, c.B,
        [&](shape_list &s) { codelet_dit(static_cast<unsigned>(r), l, after, c.B, c.m, edge, s); });
}

cost_t dp::cmul_dit_cost(std::uint64_t r, std::uint64_t l, std::uint64_t after, const context &c)
{
    const std::uint64_t M = after * c.m;
    return piece(pass_ref(piece_kind::cmul_dit, c, r, l, after, false), 2, r, false, l, M, c.B,
                 [&](shape_list &s) { cmul_dit(static_cast<unsigned>(r), l, after, c.B, c.m, s); });
}

cost_t dp::codelet_dif_cost(std::uint64_t r, std::uint64_t l, std::uint64_t after, const context &c,
                            bool edge)
{
    const std::uint64_t e = l * c.B;
    return piece(
        pass_ref(piece_kind::codelet_dif, c, r, l, after, edge), 3, r, edge, e, c.m, after,
        [&](shape_list &s) { codelet_dif(static_cast<unsigned>(r), l, after, c.B, c.m, edge, s); });
}

cost_t dp::cmul_dif_cost(std::uint64_t r, std::uint64_t l, std::uint64_t after, const context &c)
{
    const std::uint64_t e = l * c.B;
    return piece(pass_ref(piece_kind::cmul_dif, c, r, l, after, false), 4, r, false, e, c.m, after,
                 [&](shape_list &s) { cmul_dif(static_cast<unsigned>(r), l, after, c.B, c.m, s); });
}

// A twiddled pass that is a tree, not its codelet: the tree and its CMUL.
cost_t dp::twiddled_tree_dit(std::uint64_t r, std::uint64_t l, std::uint64_t after,
                             const context &c, bool last, ref &t)
{
    const cost_t tree_cost =
        child(pass_context(c, static_cast<unsigned>(r), l, after, false, last), not_codelet(r), t);
    return tree_cost == kInf ? kInf : plus(cmul_dit_cost(r, l, after, c), tree_cost);
}

cost_t dp::twiddled_tree_dif(std::uint64_t r, std::uint64_t l, std::uint64_t after,
                             const context &c, bool first, ref &t)
{
    const cost_t tree_cost =
        child(pass_context(c, static_cast<unsigned>(r), l, after, first, false), not_codelet(r), t);
    return tree_cost == kInf ? kInf : plus(tree_cost, cmul_dif_cost(r, l, after, c));
}

// ---- Splits ---------------------------------------------------------------------------------

// Passes b of a DIT split after l = n / b (l > 1: pass 1 is done), in node context c.
const rest_entry &dp::dit_rest(split_tables &T, std::uint64_t b, const context &c)
{
    const std::size_t i = index_of(T.divs, b);
    if (T.dit_done[i] != 0) {
        return T.dit[i];
    }
    const std::uint64_t l = c.n / b;
    rest_entry e;
    for (const std::uint64_t r : divisors(b)) {
        const bool last = r == b;
        const std::uint64_t after = b / r;
        cost_t next_any = 0;
        cost_t next_nonnamed = kInf;
        if (!last) {
            const rest_entry &next = dit_rest(T, after, c);
            next_any = next.any;
            next_nonnamed = next.nonnamed;
        }
        if (fixed(r)) {
            const cost_t p = codelet_dit_cost(r, l, after, c, last && c.dst_mapped);
            offer(e.any, e.any_step, plus(p, next_any), step{r, true, {}, false});
            offer(e.nonnamed, e.nonnamed_step, plus(p, next_nonnamed), step{r, true, {}, true});
        }
        ref t;
        const cost_t p = twiddled_tree_dit(r, l, after, c, last, t);
        offer(e.any, e.any_step, plus(p, next_any), step{r, false, t, false});
        offer(e.nonnamed, e.nonnamed_step, plus(p, next_any), step{r, false, t, false});
    }
    T.dit[i] = e;
    T.dit_done[i] = 1;
    return T.dit[i];
}

cost_t dp::dit_rest_without_default(split_tables &T, std::uint64_t b, const context &c, step &s)
{
    const std::uint64_t l = c.n / b;
    cost_t best = kInf;
    for (const std::uint64_t r : divisors(b)) {
        const bool last = r == b;
        const std::uint64_t after = b / r;
        if (!last) {
            const cost_t next = dit_rest(T, after, c).any;
            if (fixed(r)) {
                offer(best, s, plus(codelet_dit_cost(r, l, after, c, false), next),
                      step{r, true, {}, false});
            }
            ref t;
            offer(best, s, plus(twiddled_tree_dit(r, l, after, c, false, t), next),
                  step{r, false, t, false});
            continue;
        }
        // The last pass alone, not its default (the codelet, or direct r for r without one).
        ref t;
        const cost_t tree_cost = child(pass_context(c, static_cast<unsigned>(r), l, 1, false, true),
                                       without(kPass, bit(leaf_default)), t);
        offer(best, s, tree_cost == kInf ? kInf : plus(cmul_dit_cost(r, l, 1, c), tree_cost),
              step{r, false, t, false});
    }
    return best;
}

// Passes b of a DIF split from l = n / b on (l > 1: pass 1 is done), in node context c.
const rest_entry &dp::dif_rest(split_tables &T, std::uint64_t b, const context &c)
{
    const std::size_t i = index_of(T.divs, b);
    if (T.dif_done[i] != 0) {
        return T.dif[i];
    }
    const std::uint64_t l = c.n / b;
    rest_entry e;
    for (const std::uint64_t r : divisors(b)) {
        if (r == b) { // the free pass, last
            const context pc = pass_context(c, static_cast<unsigned>(b), l, 1, false, true);
            ref t;
            offer(e.any, e.any_step, child(pc, kPass, t), step{b, false, t, false});
            ref u;
            offer(e.nonnamed, e.nonnamed_step, child(pc, without(kPass, kLeaves), u),
                  step{b, false, u, false});
            continue;
        }
        const std::uint64_t after = b / r;
        const rest_entry &next = dif_rest(T, after, c);
        const cost_t next_any = next.any;
        const cost_t next_nonnamed = next.nonnamed;
        if (fixed(r)) {
            const cost_t p = codelet_dif_cost(r, l, after, c, false);
            offer(e.any, e.any_step, plus(p, next_any), step{r, true, {}, false});
            offer(e.nonnamed, e.nonnamed_step, plus(p, next_nonnamed), step{r, true, {}, true});
        }
        ref t;
        const cost_t p = twiddled_tree_dif(r, l, after, c, false, t);
        offer(e.any, e.any_step, plus(p, next_any), step{r, false, t, false});
        offer(e.nonnamed, e.nonnamed_step, plus(p, next_any), step{r, false, t, false});
    }
    T.dif[i] = e;
    T.dif_done[i] = 1;
    return T.dif[i];
}

// The best split at c, its rests in T. excl_named: none that an M1 entry point names (the root);
// its best is also returned through nonnamed when asked. excl_pair: not the DIT split of two
// default passes.
cost_t dp::split_best(const context &c, split_tables &T, bool excl_named, bool excl_pair,
                      choice &how, cost_t *nonnamed, choice *nonnamed_how,
                      std::vector<std::pair<cost_t, choice>> *each)
{
    const std::uint64_t n = c.n;
    cost_t best = kInf;
    cost_t best_nn = kInf;
    choice nn_how;
    // The non-named best of this order and first radix.
    cost_t key_nn = kInf;
    choice key_how;
    const auto offer_nn = [&](cost_t v, const choice &h) {
        if (v < best_nn) {
            best_nn = v;
            nn_how = h;
        }
        if (v < key_nn) {
            key_nn = v;
            key_how = h;
        }
    };
    const auto end_key = [&] {
        if (each != nullptr && key_nn != kInf) {
            each->emplace_back(key_nn, key_how);
        }
        key_nn = kInf;
    };
    for (const std::uint64_t a : divisors(n)) {
        if (a == n) {
            break;
        }
        const std::uint64_t b = n / a;
        // DIT: pass 1 (a) is free, any tree.
        {
            const context pc = pass_context(c, static_cast<unsigned>(a), 1, b, true, false);
            const rest_entry &rest = dit_rest(T, b, c);
            choice h;
            h.kind = candidate::cooley_tukey;
            h.order = split_order::dit;
            h.first = a;
            if (excl_pair) {
                // Pass 1 not its default with any rest, or its default with a rest that is not the
                // default pass b alone.
                ref t;
                const cost_t v1 = plus(child(pc, without(kPass, bit(leaf_default)), t), rest.any);
                if (v1 < best) {
                    best = v1;
                    h.a = t;
                    h.rest = rest_variant::any;
                    how = h;
                }
                ref u;
                step s;
                const cost_t v2 =
                    plus(child(pc, bit(leaf_default), u), dit_rest_without_default(T, b, c, s));
                if (v2 < best) {
                    best = v2;
                    h.a = u;
                    h.rest = rest_variant::without_default_pass;
                    h.next = s;
                    how = h;
                }
            } else {
                ref t;
                const cost_t v = plus(child(pc, kPass, t), rest.any);
                if (v < best) {
                    best = v;
                    h.a = t;
                    h.rest = rest_variant::any;
                    how = h;
                }
            }
            if (excl_named) {
                ref t;
                const cost_t v1 = plus(child(pc, without(kPass, kLeaves), t), rest.any);
                h.a = t;
                h.rest = rest_variant::any;
                offer_nn(v1, h);
                ref u;
                const cost_t v2 = plus(child(pc, kLeaves, u), rest.nonnamed);
                h.a = u;
                h.rest = rest_variant::nonnamed;
                offer_nn(v2, h);
                end_key();
            }
        }
        // DIF: pass 1 (a) is twiddled and reads the node's src.
        {
            const rest_entry &rest = dif_rest(T, b, c);
            choice h;
            h.kind = candidate::cooley_tukey;
            h.order = split_order::dif;
            h.first = a;
            if (fixed(a)) {
                const cost_t p = codelet_dif_cost(a, 1, b, c, c.src_mapped);
                h.first_codelet = true;
                h.rest = rest_variant::any;
                if (const cost_t v = plus(p, rest.any); v < best) {
                    best = v;
                    how = h;
                }
                if (excl_named) {
                    h.rest = rest_variant::nonnamed;
                    offer_nn(plus(p, rest.nonnamed), h);
                }
            }
            ref t;
            const cost_t p = twiddled_tree_dif(a, 1, b, c, true, t);
            h.first_codelet = false;
            h.a = t;
            h.rest = rest_variant::any;
            if (const cost_t v = plus(p, rest.any); v < best) {
                best = v;
                how = h;
            }
            if (excl_named) {
                offer_nn(plus(p, rest.any), h);
                end_key();
            }
        }
    }
    if (excl_named && nonnamed != nullptr) {
        *nonnamed = best_nn;
        *nonnamed_how = nn_how;
    }
    return best;
}

// A Rader node's second transform with the kernel folded in: a DIT split whose pass 1 is the
// codelet of a fixed radix, taking the kernel as its TW_IN.
cost_t dp::fused_best(const context &c, split_tables &T, choice &how)
{
    const std::uint64_t n = c.n;
    cost_t best = kInf;
    for (const std::uint64_t a : divisors(n)) {
        if (a == n) {
            break;
        }
        if (!fixed(a)) {
            continue;
        }
        const cost_t p =
            own(pass_ref(piece_kind::kernel_pass, c, a, 1, n / a, false), [&](shape_list &s) {
                // as walk_split passes it
                codelet_kernel(static_cast<unsigned>(a), n / a, c.B, s);
            });
        const cost_t v = plus(p, dit_rest(T, n / a, c).any);
        if (v < best) {
            best = v;
            how = {};
            how.kind = candidate::cooley_tukey;
            how.order = split_order::dit;
            how.first = a;
            how.first_codelet = true;
            how.rest = rest_variant::any;
        }
    }
    return best;
}

// ---- Good-Thomas ----------------------------------------------------------------------------

// Factors b of a Good-Thomas node in context c, after those multiplying to before = n / b (> 1).
const gt_entry &dp::gt_rest(gt_tables &G, std::uint64_t b, const context &c,
                            std::vector<std::uint64_t> &chain)
{
    const std::size_t i = index_of(G.divs, b);
    if (G.done[i] != 0) {
        return G.rest[i];
    }
    const std::uint64_t before = c.n / b;
    gt_entry e;
    for (const std::uint64_t a : divisors(b)) {
        ref t;
        if (a == b) { // the last factor
            map_step out;
            map_link link;
            if (rules_.map_paths) {
                out = gt_step(map_step::kind::gt_out, c, chain, b);
                link.dst = &out;
            }
            const cost_t v = child(factor_context(c, b, before, 1, false, true), kFactor, t, link);
            offer(e.any, e.any_step, v, step{b, false, t, false});
            continue;
        }
        if (std::gcd(a, b / a) != 1) {
            continue;
        }
        const cost_t first = child(factor_context(c, a, before, b / a, false, false), kFactor, t);
        chain.push_back(a);
        const cost_t rest = gt_rest(G, b / a, c, chain).any;
        chain.pop_back();
        const cost_t v = plus(first, rest);
        offer(e.any, e.any_step, v, step{a, false, t, false});
        offer(e.multi, e.multi_step, v, step{a, false, t, false});
    }
    G.rest[i] = e;
    G.done[i] = 1;
    return G.rest[i];
}

// The best Good-Thomas node at c, its rests in G. excl_named: not a tree that good_thomas() or
// good_thomas_ct() names (the root): factor 1 the default leaf with factor 2 the default leaf, or
// (for factor 2 above 64) the DIT split of two default passes.
cost_t dp::gt_best(const context &c, gt_tables &G, bool excl_named, choice &how)
{
    const std::uint64_t n = c.n;
    cost_t best = kInf;
    for (const std::uint64_t a : divisors(n)) {
        if (a == n) {
            break;
        }
        const std::uint64_t b = n / a;
        if (std::gcd(a, b) != 1) {
            continue;
        }
        const context f1 = factor_context(c, a, 1, b, true, false);
        std::vector<std::uint64_t> chain{a};
        const gt_entry &rest = gt_rest(G, b, c, chain);
        // The factors after a are not on the stack here: as one, b (docs/planners/b3m.md).
        map_step in;
        map_step out;
        map_link to_f1;
        map_link to_f2;
        if (rules_.map_paths) {
            in = gt_step(map_step::kind::gt_in, c, {a}, b);
            out = gt_step(map_step::kind::gt_out, c, {a}, b);
            to_f1.src = &in;
            to_f2.dst = &out;
        }
        choice h;
        h.kind = candidate::good_thomas;
        h.first = a;
        if (!excl_named) {
            ref t;
            const cost_t v = plus(child(f1, kFactor, t, to_f1), rest.any);
            if (v < best) {
                best = v;
                h.a = t;
                h.rest = rest_variant::any;
                how = h;
            }
            continue;
        }
        // Three factors or more: any first factor.
        {
            ref t;
            const cost_t v = plus(child(f1, kFactor, t, to_f1), rest.multi);
            if (v < best) {
                best = v;
                h.a = t;
                h.rest = rest_variant::multi;
                how = h;
            }
        }
        // Two: factor 1 not its default leaf, with any factor 2; or the default leaf, with a
        // factor 2 that the entry points do not take.
        const context f2 = factor_context(c, b, a, 1, false, true);
        {
            ref t;
            ref u;
            const cost_t v = plus(child(f1, without(kFactor, bit(leaf_default)), t, to_f1),
                                  child(f2, kFactor, u, to_f2));
            if (v < best) {
                best = v;
                h.a = t;
                h.b = u;
                h.rest = rest_variant::last;
                how = h;
            }
        }
        {
            const catmask other = static_cast<catmask>(kFactor & ~bit(leaf_default) & ~bit(split)) |
                                  (b > kRadixMax ? bit(split_np) : bit(split));
            ref t;
            ref u;
            const cost_t v =
                plus(child(f1, bit(leaf_default), t, to_f1), child(f2, other, u, to_f2));
            if (v < best) {
                best = v;
                h.a = t;
                h.b = u;
                h.rest = rest_variant::last;
                how = h;
            }
        }
    }
    return best;
}

// ---- Convolutions and adapters --------------------------------------------------------------

cost_t dp::conv_best(const context &c, choice &how, std::vector<std::pair<cost_t, choice>> *each)
{
    const std::uint64_t n = c.n;
    cost_t best = kInf;
    // The best of this kind and M.
    cost_t key = kInf;
    choice key_how;
    const auto offer_conv = [&](cost_t v, const choice &h) {
        if (v < best) {
            best = v;
            how = h;
        }
        if (v < key) {
            key = v;
            key_how = h;
        }
    };
    for (const candidate kind :
         {candidate::rader_unpadded, candidate::rader_padded, candidate::bluestein}) {
        for (const std::uint64_t M : conv_lengths(kind, n)) {
            if (each != nullptr && key != kInf) {
                each->emplace_back(key, key_how);
            }
            key = kInf;
            const bool rader = kind != candidate::bluestein;
            const bool padded = kind == candidate::rader_padded;
            ref t1;
            ref t2;
            map_step in;
            map_link link;
            if (rules_.map_paths && kind == candidate::rader_unpadded) {
                in.k = map_step::kind::rader_in;
                in.n = n;
                in.v = c.B * c.m;
                link.src = &in;
            }
            const cost_t first = child(transform_context(c, M, kind == candidate::rader_unpadded),
                                       kAnyTree, t1, link);
            if (first == kInf) {
                continue;
            }
            const context second_ctx = transform_context(c, M, false);
            choice h;
            h.kind = kind;
            h.first = M;
            h.a = t1;
            if (!rader) {
                const cost_t second = child(second_ctx, kAnyTree, t2);
                const cost_t mine =
                    own(conv_ref(piece_kind::bluestein, c, M, false, false), [&](shape_list &s) {
                        bluestein_pre(M, c, s);
                        bluestein_mid(M, c, s);
                        bluestein_post(M, c, s);
                    });
                h.b = t2;
                offer_conv(plus(plus(mine, first), second), h);
                continue;
            }
            for (const bool fuse : {false, true}) {
                const std::uint64_t q0 = folded_q_;
                folded_q_ = n;
                const cost_t second =
                    fuse ? child(second_ctx, bit(fused), t2) : child(second_ctx, kAnyTree, t2);
                folded_q_ = q0;
                const cost_t mine =
                    own(conv_ref(piece_kind::rader, c, M, padded, fuse), [&](shape_list &s) {
                        rader_pre(n, M, padded, c, s);
                        rader_mid(n, M, fuse, c, s);
                        rader_post(n, M, c, s);
                    });
                h.fuse = fuse;
                h.b = t2;
                offer_conv(plus(plus(mine, first), second), h);
            }
        }
    }
    if (each != nullptr && key != kInf) {
        each->emplace_back(key, key_how);
    }
    return best;
}

cost_t dp::adapter_best(const context &c, cat k, choice &how,
                        std::vector<std::pair<cost_t, choice>> *each)
{
    const catmask inside = adapter_child(k);
    cost_t best = kInf;
    const auto offer_adapter = [&](cost_t v, adapter_kind a, const ref &t) {
        choice h;
        h.kind = candidate::adapter;
        h.adapter = a;
        h.a = t;
        if (each != nullptr && v != kInf) {
            each->emplace_back(v, h);
        }
        if (v < best) {
            best = v;
            how = h;
        }
    };
    if (c.src_mapped || c.in_place) {
        context inner = c;
        inner.src_mapped = false;
        inner.in_place = false;
        ref t;
        offer_adapter(
            plus(own(adapter_ref(c, adapter_kind::to_scratch),
                     [&](shape_list &s) { adapter_copy(adapter_kind::to_scratch, c, s); }),
                 child(inner, inside, t)),
            adapter_kind::to_scratch, t);
    }
    if (c.dst_mapped || c.in_place) {
        context inner = c;
        inner.dst_mapped = false;
        inner.in_place = false;
        ref t;
        // The child first, as before: its cost decides t.
        const cost_t inner_cost = child(inner, inside, t);
        offer_adapter(plus(inner_cost, own(adapter_ref(c, adapter_kind::in_place_by_copy),
                                           [&](shape_list &s) {
                                               adapter_copy(adapter_kind::in_place_by_copy, c, s);
                                           })),
                      adapter_kind::in_place_by_copy, t);
    }
    return best;
}

// ---- The root's named candidates ------------------------------------------------------------

cost_t dp::lowered_cost(const tree &t, bool in_place) const
{
    return costs_->whole(t, rules_.inverse, in_place);
}

// The trees stockham() writes (k >= 2), costed by M1's plan: pass i is m1_pass, and under IN_PLACE
// an odd k ends with its last pass in place on OUT.
cost_t dp::m1_best(std::uint64_t n, bool in_place, tree &t, std::vector<root_choice> *each)
{
    struct m1_step {
        cost_t cost = kInf;
        std::uint64_t r = 0;
        bool generic = false;
    };
    // [order][l][parity of the next pass's index]: the passes from l on.
    std::unordered_map<std::uint64_t, m1_step> memo_m1;
    const context rc = root_context(n, in_place);
    const auto pass_cost = [&](std::uint64_t r, std::uint64_t l, split_order order, m1_kind kind,
                               bool on_out) {
        return own(m1_ref(rc, r, l, n / (l * r), order, kind, on_out), [&](shape_list &s) {
            m1_pass(static_cast<unsigned>(r), l, n / (l * r), order, kind, on_out, s);
        });
    };
    // The passes after l: DIT, all twiddled codelets; DIF, twiddled codelets then a free leaf.
    std::function<const m1_step &(split_order, std::uint64_t, bool)> rest =
        [&](split_order order, std::uint64_t l, bool odd) -> const m1_step & {
        const std::uint64_t k =
            l | (std::uint64_t{odd} << 40) | (std::uint64_t{order == split_order::dif} << 41);
        if (const auto it = memo_m1.find(k); it != memo_m1.end()) {
            return it->second;
        }
        m1_step best;
        const std::uint64_t b = n / l;
        for (const std::uint64_t r : divisors(b)) {
            const bool last = r == b;
            if (order == split_order::dif && last) {
                if (b > kRadixMax) {
                    continue;
                }
                for (const bool generic : {false, true}) {
                    if (generic && !fixed(b)) {
                        continue;
                    }
                    const m1_kind kind = fixed(b) && !generic ? m1_kind::plain : m1_kind::generic;
                    const cost_t v = pass_cost(b, l, order, kind, in_place && odd);
                    if (v < best.cost) {
                        best = {v, b, generic};
                    }
                }
                continue;
            }
            if (!fixed(r)) {
                continue;
            }
            const cost_t p = pass_cost(r, l, order, m1_kind::twiddled, in_place && last && odd);
            const cost_t v = last ? p : plus(p, rest(order, l * r, !odd).cost);
            if (v < best.cost) {
                best = {v, r, false};
            }
        }
        return memo_m1.emplace(k, best).first->second;
    };
    // The tree of the best passes after pass 1 of radix a.
    const auto make = [&](std::uint64_t a, split_order order, bool generic) {
        std::vector<unsigned> radices{static_cast<unsigned>(a)};
        for (std::uint64_t l = a; l < n;) {
            const m1_step &s = rest(order, l, radices.size() % 2 == 0);
            radices.push_back(static_cast<unsigned>(s.r));
            if (order == split_order::dif) {
                generic = s.generic;
            }
            l *= s.r;
        }
        return stockham_tree(n, radices, order, generic);
    };
    cost_t best = kInf;
    // The best of one order and first radix, kept as the best so far when it is below it.
    const auto end_key = [&](std::uint64_t a, split_order order, cost_t v, bool generic) {
        if (v == kInf) {
            return;
        }
        if (each != nullptr) {
            each->push_back({{}, make(a, order, generic), v});
            each->back().key = key_of(each->back().chosen);
        }
        if (v < best) {
            best = v;
            t = make(a, order, generic);
        }
    };
    for (const std::uint64_t a : divisors(n)) {
        if (a == n) {
            break;
        }
        // DIT: pass 1 a free leaf (the codelet, or GENERIC), then twiddled codelets.
        if (a <= kRadixMax) {
            cost_t key = kInf;
            bool key_generic = false;
            for (const bool generic : {false, true}) {
                if (generic && !fixed(a)) {
                    continue;
                }
                const m1_kind kind = fixed(a) && !generic ? m1_kind::plain : m1_kind::generic;
                const cost_t v = plus(pass_cost(a, 1, split_order::dit, kind, false),
                                      rest(split_order::dit, a, false).cost);
                if (v < key) {
                    key = v;
                    key_generic = generic;
                }
            }
            end_key(a, split_order::dit, key, key_generic);
        }
        // DIF: pass 1 a twiddled codelet.
        if (fixed(a)) {
            end_key(a, split_order::dif,
                    plus(pass_cost(a, 1, split_order::dif, m1_kind::twiddled, false),
                         rest(split_order::dif, a, false).cost),
                    false);
        }
    }
    return best;
}

// The trees good_thomas() and good_thomas_ct() write (variant scratch).
std::vector<tree> dp::named_gt_trees(std::uint64_t n)
{
    std::vector<tree> named;
    for (const std::uint64_t a : divisors(n)) {
        if (a == n || a > kRadixMax) {
            break;
        }
        const std::uint64_t b = n / a;
        if (std::gcd(a, b) != 1) {
            continue;
        }
        try {
            if (b <= kRadixMax) {
                named.push_back(good_thomas_tree(a, b, gt_variant::scratch));
            } else {
                for (const std::uint64_t p : divisors(b)) {
                    if (p == b || p > kRadixMax) {
                        break;
                    }
                    if (b / p <= kRadixMax) {
                        named.push_back(good_thomas_ct_tree(a, p, b / p));
                    }
                }
            }
        } catch (const std::invalid_argument &) {
            // no entry point takes these factors
        }
    }
    return named;
}

// The trees rader() writes, each once.
std::vector<tree> dp::named_rader_trees(std::uint64_t n)
{
    std::vector<tree> seen;
    if (conv_lengths(candidate::rader_unpadded, n).empty()) {
        return seen;
    }
    std::vector<rader_options> opts;
    for (const bool fuse : {false, true}) {
        for (const rader_form child_form : {rader_form::a, rader_form::b}) {
            rader_options o;
            o.fuse = fuse;
            o.child = child_form;
            opts.push_back(o);
        }
    }
    for (const std::uint64_t M : conv_lengths(candidate::rader_padded, n)) {
        for (const bool fuse : {false, true}) {
            rader_options o;
            o.form = rader_form::b;
            o.m = M;
            o.fuse = fuse;
            opts.push_back(o);
        }
    }
    for (const rader_options &o : opts) {
        tree u;
        try {
            u = rader_tree(n, o);
        } catch (const std::exception &) {
            continue; // rader() has no plan for these options
        }
        if (std::find(seen.begin(), seen.end(), u) == seen.end()) {
            seen.push_back(std::move(u));
        }
    }
    return seen;
}

// The general emitter's plan for a tree rader() writes has every op of rader()'s plan and some
// COPYs more (docs/planners/b2.md section 5), so the cost of its ops other than COPY is a lower
// bound.
cost_t dp::rader_floor(const tree &t, bool in_place) const
{
    return own([&](shape_list &s) {
        for (const op_shape &x : general_shapes(t, in_place)) {
            if (x.op.opcode != kOpCopy) {
                s.push_back(x);
            }
        }
    });
}

dp_tree dp::root(std::uint64_t n, bool in_place)
{
    const context c = root_context(n, in_place);
    cost_t best = kInf;
    tree chosen;
    // Under root_ties_by_bytes, the plan bytes of the tree chosen so far, once a tie needs them;
    // empty when lower() refuses it, which loses every tie.
    bool have_bytes = false;
    std::optional<std::vector<std::uint8_t>> chosen_bytes;
    const auto bytes_of = [&](const tree &t) -> std::optional<std::vector<std::uint8_t>> {
        try {
            return format::serialize(lower(with_kernel_depths(t), rules_.inverse, in_place));
        } catch (const unlowerable &) {
            return std::nullopt;
        }
    };
    const auto take = [&](cost_t v, const auto &make) {
        if (v < best) {
            best = v;
            chosen = make();
            have_bytes = false;
            return;
        }
        if (v != best || v == kInf || !rules_.root_ties_by_bytes) {
            return;
        }
        tree t = make();
        if (!have_bytes) {
            chosen_bytes = bytes_of(chosen);
            have_bytes = true;
        }
        std::optional<std::vector<std::uint8_t>> b = bytes_of(t);
        if (b && (!chosen_bytes || *b < *chosen_bytes)) {
            chosen = std::move(t);
            chosen_bytes = std::move(b);
        }
    };
    for (const cat k : {leaf_default, leaf_other}) {
        const cost_t v = cat_cost(c, k);
        take(v, [&] { return build({c, k}); });
    }
    if (n > 1) {
        tree m1;
        take(m1_best(n, in_place, m1), [&] { return m1; });
        {
            split_tables T(divisors(n));
            choice split_how;
            choice nn_how;
            cost_t nn = kInf;
            split_best(c, T, true, false, split_how, &nn, &nn_how);
            take(nn, [&] { return build_split(c, nn_how, T); });
        }
        // good_thomas()'s and good_thomas_ct()'s trees, each costed by its plan.
        for (const tree &u : named_gt_trees(n)) {
            take(lowered_cost(u, in_place), [&] { return u; });
        }
        {
            gt_tables G(divisors(n));
            choice gt_how;
            const cost_t g = gt_best(c, G, true, gt_how);
            take(g, [&] { return build_gt(c, gt_how, G); });
        }
        take(cat_cost(c, conv), [&] { return build({c, conv}); });
        // rader()'s trees, each costed by its plan; under bound_rader_trees, not one whose bound
        // is not below the best so far.
        for (const tree &u : named_rader_trees(n)) {
            if (rules_.bound_rader_trees && rader_floor(u, in_place) >= best) {
                continue;
            }
            take(lowered_cost(u, in_place), [&] { return u; });
        }
    }
    take(cat_cost(c, adapter), [&] { return build({c, adapter}); });
    return {std::move(chosen), best};
}

void dp::gt_lists(const context &c, std::vector<root_choice> &out)
{
    const std::uint64_t n = c.n;
    std::vector<std::uint64_t> list;
    std::vector<ref> refs;
    // The lists whose factors from list.size() on have product b, after before = n / b.
    const std::function<void(std::uint64_t, cost_t)> extend = [&](std::uint64_t b, cost_t sum) {
        const std::uint64_t before = n / b;
        for (const std::uint64_t a : divisors(b)) {
            const bool last = a == b;
            if (!last && std::gcd(a, b / a) != 1) {
                continue;
            }
            ref t;
            map_step out_map;
            map_link link;
            if (last && rules_.map_paths) {
                out_map = gt_step(map_step::kind::gt_out, c, list, a);
                link.dst = &out_map;
            }
            const cost_t v = plus(
                sum, child(factor_context(c, a, before, b / a, false, last), kFactor, t, link));
            if (v == kInf) {
                continue;
            }
            list.push_back(a);
            refs.push_back(t);
            if (last) {
                std::vector<tree> factors;
                for (const ref &f : refs) {
                    factors.push_back(build(f));
                }
                root_choice rc;
                rc.key.kind = candidate::good_thomas;
                rc.key.factors = list;
                rc.chosen = gt_node(gt_variant::scratch, std::move(factors));
                rc.cost = v;
                out.push_back(std::move(rc));
            } else {
                extend(b / a, v);
            }
            list.pop_back();
            refs.pop_back();
        }
    };
    for (const std::uint64_t a : divisors(n)) {
        if (a == n) {
            break;
        }
        const std::uint64_t b = n / a;
        if (std::gcd(a, b) != 1) {
            continue;
        }
        const context f1 = factor_context(c, a, 1, b, true, false);
        // As gt_best: the factors after a as one, b.
        map_step in;
        map_step out_map;
        map_link to_f1;
        map_link to_f2;
        if (rules_.map_paths) {
            in = gt_step(map_step::kind::gt_in, c, {a}, b);
            out_map = gt_step(map_step::kind::gt_out, c, {a}, b);
            to_f1.src = &in;
            to_f2.dst = &out_map;
        }
        // Three factors or more: any first factor.
        {
            ref t;
            const cost_t v = child(f1, kFactor, t, to_f1);
            if (v != kInf) {
                list.push_back(a);
                refs.push_back(t);
                const std::uint64_t before = a;
                for (const std::uint64_t f : divisors(b)) {
                    if (f == b || std::gcd(f, b / f) != 1) {
                        continue;
                    }
                    ref u;
                    const cost_t w = plus(
                        v, child(factor_context(c, f, before, b / f, false, false), kFactor, u));
                    if (w == kInf) {
                        continue;
                    }
                    list.push_back(f);
                    refs.push_back(u);
                    extend(b / f, w);
                    list.pop_back();
                    refs.pop_back();
                }
                list.pop_back();
                refs.pop_back();
            }
        }
        // Two, as gt_best keeps them out of what good_thomas() and good_thomas_ct() name: factor 1
        // not its default leaf, with any factor 2; or the default leaf, with a factor 2 that the
        // entry points do not take.
        const context f2 = factor_context(c, b, a, 1, false, true);
        const catmask other = static_cast<catmask>(kFactor & ~bit(leaf_default) & ~bit(split)) |
                              (b > kRadixMax ? bit(split_np) : bit(split));
        root_choice rc;
        rc.key.kind = candidate::good_thomas;
        rc.key.factors = {a, b};
        cost_t best = kInf;
        for (const bool dflt : {false, true}) {
            ref t;
            ref u;
            const cost_t v =
                dflt ? plus(child(f1, bit(leaf_default), t, to_f1), child(f2, other, u, to_f2))
                     : plus(child(f1, without(kFactor, bit(leaf_default)), t, to_f1),
                            child(f2, kFactor, u, to_f2));
            if (v < best) {
                best = v;
                std::vector<tree> factors;
                factors.push_back(build(t));
                factors.push_back(build(u));
                rc.chosen = gt_node(gt_variant::scratch, std::move(factors));
            }
        }
        if (best != kInf) {
            rc.cost = best;
            out.push_back(std::move(rc));
        }
    }
}

std::vector<root_choice> dp::root_choices(std::uint64_t n, bool in_place)
{
    const context c = root_context(n, in_place);
    std::vector<root_choice> all;
    for (const cat k : {leaf_default, leaf_other}) {
        if (const cost_t v = cat_cost(c, k); v != kInf) {
            tree t = build({c, k});
            all.push_back({key_of(t), std::move(t), v});
        }
    }
    const auto take_choices = [&](const std::vector<std::pair<cost_t, choice>> &each,
                                  const auto &make) {
        for (const auto &[v, how] : each) {
            tree t = make(how);
            all.push_back({key_of(t), std::move(t), v});
        }
    };
    if (n > 1) {
        tree m1;
        m1_best(n, in_place, m1, &all);
        {
            split_tables T(divisors(n));
            choice split_how;
            choice nn_how;
            cost_t nn = kInf;
            std::vector<std::pair<cost_t, choice>> each;
            split_best(c, T, true, false, split_how, &nn, &nn_how, &each);
            take_choices(each, [&](const choice &how) { return build_split(c, how, T); });
        }
        for (const tree &u : named_gt_trees(n)) {
            if (const cost_t v = lowered_cost(u, in_place); v != kInf) {
                all.push_back({key_of(u), u, v});
            }
        }
        gt_lists(c, all);
        {
            choice how;
            std::vector<std::pair<cost_t, choice>> each;
            conv_best(c, how, &each);
            take_choices(each, [&](const choice &h) { return build_conv(c, h); });
        }
        for (const tree &u : named_rader_trees(n)) {
            if (const cost_t v = lowered_cost(u, in_place); v != kInf) {
                all.push_back({key_of(u), u, v});
            }
        }
    }
    {
        choice how;
        std::vector<std::pair<cost_t, choice>> each;
        adapter_best(c, adapter, how, &each);
        take_choices(each, [&](const choice &h) { return adapter_node(h.adapter, build(h.a)); });
    }
    // The best of each key, ties as the root's: by plan bytes under root_ties_by_bytes, else the
    // first in the root's order.
    std::map<root_key, root_choice> best;
    std::map<root_key, std::optional<std::vector<std::uint8_t>>> bytes;
    const auto bytes_of = [&](const tree &t) -> std::optional<std::vector<std::uint8_t>> {
        try {
            return format::serialize(lower(with_kernel_depths(t), rules_.inverse, in_place));
        } catch (const unlowerable &) {
            return std::nullopt;
        }
    };
    for (root_choice &rc : all) {
        auto [it, fresh] = best.try_emplace(rc.key, rc);
        if (fresh || rc.cost > it->second.cost) {
            continue;
        }
        if (rc.cost < it->second.cost) {
            it->second = std::move(rc);
            bytes.erase(it->first);
            continue;
        }
        if (!rules_.root_ties_by_bytes) {
            continue;
        }
        auto [bt, bfresh] = bytes.try_emplace(it->first);
        if (bfresh) {
            bt->second = bytes_of(it->second.chosen);
        }
        std::optional<std::vector<std::uint8_t>> mine = bytes_of(rc.chosen);
        if (mine && (!bt->second || *mine < *bt->second)) {
            it->second = std::move(rc);
            bt->second = std::move(mine);
        }
    }
    std::vector<root_choice> out;
    out.reserve(best.size());
    for (auto &[k, rc] : best) {
        out.push_back(std::move(rc));
    }
    return out;
}

// ---- Trees ----------------------------------------------------------------------------------

tree dp::build(const ref &r)
{
    const bool cache = o_.state == dp_state::length;
    const key k = ctx_key(r.c, static_cast<std::uint64_t>(r.k) + 1);
    if (cache) {
        if (const auto it = trees_.find(k); it != trees_.end()) {
            return it->second;
        }
    }
    const cost_t want = [&] {
        const node &e = at(r.c);
        return (e.done & bit(r.k)) != 0 ? e.cost[r.k] : kInf;
    }();
    if (want == kInf) {
        throw std::logic_error("fcp::planner::model::b2: a tree from a choice not made");
    }
    // The choice again, from the same costs below it, with r.c's maps.
    const map_scope maps(*this, r.c);
    choice how;
    cost_t got = want;
    tree t;
    switch (r.k) {
    case leaf_default:
        t = fixed(r.c.n) ? codelet_node(r.c.n) : direct_node(r.c.n);
        break;
    case leaf_other:
        t = direct_node(r.c.n);
        break;
    case split:
    case split_np:
    case fused: {
        split_tables T(divisors(r.c.n));
        got = r.k == fused ? fused_best(r.c, T, how)
                           : split_best(r.c, T, false, r.k == split_np, how);
        t = build_split(r.c, how, T);
        break;
    }
    case gt: {
        gt_tables G(divisors(r.c.n));
        got = gt_best(r.c, G, false, how);
        t = build_gt(r.c, how, G);
        break;
    }
    case conv:
        got = conv_best(r.c, how);
        t = build_conv(r.c, how);
        break;
    case adapter:
    case adapter_pass:
    case adapter_gt:
        got = adapter_best(r.c, r.k, how);
        t = adapter_node(how.adapter, build(how.a));
        break;
    case kCats:
        throw std::logic_error("fcp::planner::model::b2: no category kCats");
    }
    if (got != want) {
        throw std::logic_error("fcp::planner::model::b2: a choice made again costs otherwise");
    }
    if (cache) {
        trees_.emplace(k, t);
    }
    return t;
}

tree dp::build_conv(const context &c, const choice &how)
{
    if (how.kind == candidate::bluestein) {
        return bluestein_node(c.n, how.first, build(how.a), build(how.b));
    }
    if (how.kind == candidate::rader_unpadded) {
        return rader_a_node(c.n, build(how.a), build(how.b), std::nullopt, how.fuse);
    }
    return rader_b_node(c.n, how.first, build(how.a), build(how.b), std::nullopt, how.fuse);
}

tree dp::build_split(const context &c, const choice &how, split_tables &T)
{
    const bool dit = how.order == split_order::dit;
    std::vector<unsigned> radices{static_cast<unsigned>(how.first)};
    std::vector<tree> passes;
    passes.push_back(how.first_codelet ? codelet_node(how.first) : build(how.a));
    std::uint64_t b = c.n / how.first;
    bool nonnamed = how.rest == rest_variant::nonnamed;
    const auto take_step = [&](const step &s) {
        radices.push_back(static_cast<unsigned>(s.r));
        passes.push_back(s.codelet ? codelet_node(s.r) : build(s.child));
        nonnamed = s.rest_nonnamed;
        b /= s.r;
    };
    if (how.rest == rest_variant::without_default_pass) {
        take_step(how.next);
    }
    while (b > 1) {
        const rest_entry &e = dit ? dit_rest(T, b, c) : dif_rest(T, b, c);
        take_step(nonnamed ? e.nonnamed_step : e.any_step);
    }
    return stockham_passes_node(std::move(radices), how.order, std::move(passes));
}

tree dp::build_gt(const context &c, const choice &how, gt_tables &G)
{
    std::vector<tree> factors;
    factors.push_back(build(how.a));
    if (how.rest == rest_variant::last) {
        factors.push_back(build(how.b));
        return gt_node(gt_variant::scratch, std::move(factors));
    }
    std::uint64_t b = c.n / how.first;
    bool multi = how.rest == rest_variant::multi;
    std::vector<std::uint64_t> chain{how.first}; // gt_best filled G: the chain is not used
    while (b > 1) {
        const gt_entry &e = gt_rest(G, b, c, chain);
        const step &s = multi ? e.multi_step : e.any_step;
        factors.push_back(build(s.child));
        chain.push_back(s.r);
        b /= s.r;
        multi = false;
    }
    return gt_node(gt_variant::scratch, std::move(factors));
}

void check_length(std::uint64_t n)
{
    if (n == 0 || n > kLengthLimit) {
        throw std::invalid_argument("fcp::planner::model::b2: n = " + std::to_string(n) +
                                    " is not in [1, 2^20]");
    }
}

} // namespace

dp_tree b2_tree(std::uint64_t n, const fixed_theta &t, bool in_place, const b2_options &o)
{
    theta_costs costs(t, o.params);
    dp_rules rules;
    rules.options = o;
    dp_tree out = dp_minimum(n, in_place, costs, rules);
    if (out.cost == kInf) {
        throw std::logic_error("fcp::planner::model::b2: no candidate for n = " +
                               std::to_string(n));
    }
    return out;
}

dp_tree dp_minimum(std::uint64_t n, bool in_place, dp_costs &costs, const dp_rules &rules)
{
    check_length(n);
    dp d(costs, rules);
    return d.root(n, in_place);
}

std::vector<root_choice> dp_root_choices(std::uint64_t n, bool in_place, dp_costs &costs,
                                         const dp_rules &rules)
{
    check_length(n);
    dp d(costs, rules);
    return d.root_choices(n, in_place);
}

root_key key_of(const tree &t)
{
    root_key k;
    k.kind = t.kind;
    switch (t.kind) {
    case candidate::cooley_tukey:
        k.order = t.order;
        k.first = t.radices.empty() ? 0 : t.radices.front();
        break;
    case candidate::good_thomas:
        for (const tree &f : t.children) {
            k.factors.push_back(f.n);
        }
        break;
    case candidate::rader_unpadded:
    case candidate::rader_padded:
    case candidate::bluestein:
        k.first = t.m;
        break;
    case candidate::adapter:
        k.adapter = t.adapter;
        break;
    case candidate::codelet:
    case candidate::direct:
        break;
    }
    return k;
}

cost_t theta_costs::piece(const piece_ref &, const shape_list &s)
{
    return cost(theta_, features_of(s, params_));
}

cost_t theta_costs::whole(const tree &t, bool inverse, bool in_place)
{
    try {
        return cost(theta_, features_of(shapes_of(lower(t, inverse, in_place)), params_));
    } catch (const unlowerable &) {
        return kNoCost;
    }
}

std::vector<std::uint64_t> b3m_lengths(candidate kind, std::uint64_t n)
{
    std::vector<std::uint64_t> all = convolution_lengths(kind, n);
    if (kind == candidate::rader_unpadded || all.size() <= 4) {
        return all;
    }
    std::vector<std::uint64_t> out(all.begin(), all.begin() + 4);
    for (const std::uint64_t M : all) {
        if ((M & (M - 1)) == 0) {
            if (M > out.back()) {
                out.push_back(M);
            }
            break;
        }
    }
    return out;
}

b2_plan b2(std::uint64_t n, const theta &t, bool inverse, bool in_place, const b2_options &o)
{
    check_length(n);
    const fixed_theta q = to_fixed(t);
    dp_tree found = b2_tree(n, q, in_place, o);
    b2_plan out;
    out.chosen = with_kernel_depths(std::move(found.chosen));
    out.plan = lower(out.chosen, inverse, in_place); // throws unlowerable: no plan at n
    out.phi = features_of(shapes_of(out.plan), o.params);
    out.cost = found.cost;
    if (cost(q, out.phi) != found.cost) {
        throw std::logic_error(
            "fcp::planner::model::b2: the additivity check fails for n = " + std::to_string(n) +
            ": the DP's minimum is not the cost of " + to_text(out.chosen) + "'s plan");
    }
    return out;
}

theta b1prime_fit_theta(const theta &t)
{
    theta out = t;
    const auto info = features();
    for (std::size_t f = 0; f < kFeatures; ++f) {
        if (!info[f].b1prime_fit) {
            out[f] = 0.0;
        }
    }
    return out;
}

b2_plan b1prime_fit(std::uint64_t n, const theta &t, bool inverse, bool in_place,
                    const feature_params &params)
{
    const auto info = features();
    for (std::size_t f = 0; f < kFeatures; ++f) {
        if (!info[f].b1prime_fit && t[f] != 0.0) {
            throw std::invalid_argument("fcp::planner::model::b1prime_fit: coefficient " +
                                        std::string(info[f].name) +
                                        " is not one B1'-fit keeps, and it is not 0");
        }
    }
    b2_options o;
    o.params = params;
    return b2(n, t, inverse, in_place, o);
}

// ---- B2's order for the top-plans search (b2_top.hpp) ----------------------------------------
//
// docs/planners/top-plans.md section 4. A tree's plan is the entry point's that names it (named(),
// compose_size.hpp), or the general emitter's. The bound of a partial tree is the least of two:
//   - the general emitter's cost, least over every completion, from the same pieces as the DP's,
//     each place at its context; a place still open costs what the DP's best of its categories
//     costs there;
//   - at the root, the least cost of the named trees that may complete it: stockham()'s by M1's
//     passes (m1_best's DP, held to the passes chosen), good_thomas()'s, good_thomas_ct()'s and
//     rader()'s by lowering each once.
// A completion's plan is one of the two, so its cost is at least the least of them.

namespace {

using top::open;
using top::partial;

catmask mask_of(space::position pos)
{
    switch (pos) {
    case space::position::any:
        return kAnyTree;
    case space::position::pass:
        return kPass;
    case space::position::factor:
        return kFactor;
    }
    throw std::logic_error("fcp::planner::model::b2_ranking: a slot of no position");
}

// The DP's category of the trees of kind k: all three convolutions share one, which is at most
// each of them.
cat category_of(candidate k)
{
    switch (k) {
    case candidate::cooley_tukey:
        return split;
    case candidate::good_thomas:
        return gt;
    case candidate::rader_unpadded:
    case candidate::rader_padded:
    case candidate::bluestein:
        return conv;
    case candidate::codelet:
    case candidate::direct:
    case candidate::adapter:
        break;
    }
    throw std::logic_error("fcp::planner::model::b2_ranking: a leaf or an adapter left open");
}

// Piece kinds of dp::piece beyond the DP's own 1 to 4.
constexpr unsigned kKernelPiece = 5;
constexpr unsigned kM1DitPiece = 6;
constexpr unsigned kM1DifPiece = 7;

class bounds {
  public:
    bounds(const fixed_theta &t, const feature_params &params)
        : costs_(t, params), d_(costs_, rules(params))
    {
    }
    bounds(const bounds &) = delete; // d_ refers to costs_
    bounds &operator=(const bounds &) = delete;

    cost_t bound(const partial &p)
    {
        const std::uint64_t n = top::length_of(p);
        return std::min(general(p, root_context(n, false)), named_bound(p));
    }

    cost_t cost(const tree &t)
    {
        const std::optional<entry_point> e = named(t);
        if (e && e->f == entry_point::function::stockham && t.kind == candidate::cooley_tukey) {
            if (const cost_t v = m1_partial(top::whole(t)); v != kInf) {
                return v;
            }
        }
        if (e && e->f != entry_point::function::direct &&
            e->f != entry_point::function::bluestein &&
            !(e->f == entry_point::function::stockham && t.kind != candidate::cooley_tukey)) {
            const std::string key = to_text(t);
            if (const auto it = lowered_.find(key); it != lowered_.end()) {
                return it->second;
            }
            return lowered_.emplace(key, d_.lowered_cost(t, false)).first->second;
        }
        return general(top::whole(t), root_context(t.n, false));
    }

  private:
    static dp_rules rules(const feature_params &params)
    {
        dp_rules r;
        r.options.params = params;
        return r;
    }

    cost_t general(const partial &p, const context &c);
    cost_t general_split(const partial &p, const context &c, bool folded);
    cost_t general_gt(const partial &p, const context &c);
    cost_t general_conv(const partial &p, const context &c);
    cost_t twiddled(const partial &q, std::uint64_t r, std::uint64_t l, std::uint64_t after,
                    const context &c, bool dit, bool first, bool last);
    cost_t conv_own(candidate k, std::uint64_t M, bool fuse, const context &c);
    split_tables &splits(const context &c);
    gt_tables &gts(const context &c);

    cost_t named_bound(const partial &p);
    cost_t m1_pass_cost(std::uint64_t n, std::uint64_t r, std::uint64_t l, split_order order,
                        m1_kind kind);
    cost_t m1_leaf(std::uint64_t n, std::uint64_t r, std::uint64_t l, split_order order);
    cost_t m1_rest(std::uint64_t n, split_order order, std::uint64_t l);
    cost_t m1_partial(const partial &p);

    struct named_tree {
        tree t;
        cost_t cost = kInf;
    };
    const std::vector<named_tree> &named_list(std::uint64_t n);

    theta_costs costs_; // before d_, which keeps a pointer to it
    dp d_;
    memo<std::unique_ptr<split_tables>> splits_;
    memo<std::unique_ptr<gt_tables>> gts_;
    memo<cost_t> conv_own_;
    memo<cost_t> m1_rests_;
    std::unordered_map<std::uint64_t, cost_t> m1_all_;
    std::unordered_map<std::uint64_t, std::vector<named_tree>> named_;
    std::unordered_map<std::string, cost_t> lowered_;
};

// The least general cost over the completions of p, emitted in context c.
cost_t bounds::general(const partial &p, const context &c)
{
    ref r;
    switch (p.what) {
    case open::any:
        return d_.child(c, mask_of(p.s.pos), r);
    case open::kind:
        return d_.cat_cost(c, category_of(p.k));
    case open::rest:
    case open::gt_rest:
    case open::second:
        throw std::logic_error("fcp::planner::model::b2_ranking: a rest costed without its node");
    case open::none:
        break;
    }
    const tree &t = p.node;
    switch (t.kind) {
    case candidate::codelet:
        return d_.cat_cost(c, leaf_default);
    case candidate::direct:
        return d_.cat_cost(c, fixed(t.n) ? leaf_other : leaf_default);
    case candidate::cooley_tukey:
        return general_split(p, c, false);
    case candidate::good_thomas:
        return general_gt(p, c);
    case candidate::rader_unpadded:
    case candidate::rader_padded:
    case candidate::bluestein:
        return general_conv(p, c);
    case candidate::adapter: {
        context inner = c;
        (t.adapter == adapter_kind::to_scratch ? inner.src_mapped : inner.dst_mapped) = false;
        inner.in_place = false;
        const cost_t mine = d_.own([&](shape_list &s) { adapter_copy(t.adapter, c, s); });
        return plus(mine, general(p.kids.at(0), inner));
    }
    }
    throw std::logic_error("fcp::planner::model::b2_ranking: a node of no kind");
}

// A split's passes as split_best, dit_rest and dif_rest cost them; folded: the second transform of
// a Rader node with fuse, whose pass 1 takes the kernel (fused_best).
cost_t bounds::general_split(const partial &p, const context &c, bool folded)
{
    const std::uint64_t n = c.n;
    const bool dit = p.node.order == split_order::dit;
    cost_t v = 0;
    std::uint64_t l = 1;
    for (std::size_t i = 0; i < p.kids.size(); ++i) {
        const partial &q = p.kids[i];
        if (q.what == open::rest) {
            split_tables &T = splits(c);
            return plus(v, (dit ? d_.dit_rest(T, q.b, c) : d_.dif_rest(T, q.b, c)).any);
        }
        const std::uint64_t r = top::length_of(q);
        const std::uint64_t after = n / (l * r);
        const unsigned r32 = static_cast<unsigned>(r);
        cost_t w = kInf;
        if (dit && i == 0 && folded) {
            if (q.what != open::none || q.node.kind != candidate::codelet) {
                throw std::logic_error("fcp::planner::model::b2_ranking: a fused second transform "
                                       "whose pass 1 is no codelet");
            }
            w = d_.piece(piece_ref{}, kKernelPiece, r, false, after, c.B, 0,
                         [&](shape_list &s) { codelet_kernel(r32, after, c.B, s); });
        } else if (dit && i == 0) {
            w = general(q, pass_context(c, r32, 1, after, true, false));
        } else if (!dit && after == 1) {
            w = general(q, pass_context(c, r32, l, 1, false, true));
        } else {
            w = twiddled(q, r, l, after, c, dit, i == 0, after == 1);
        }
        v = plus(v, w);
        l *= r;
    }
    return v;
}

// A twiddled pass: its codelet with the twiddles folded in, or a tree and its CMUL.
cost_t bounds::twiddled(const partial &q, std::uint64_t r, std::uint64_t l, std::uint64_t after,
                        const context &c, bool dit, bool first, bool last)
{
    const auto folded = [&] {
        return dit ? d_.codelet_dit_cost(r, l, after, c, last && c.dst_mapped)
                   : d_.codelet_dif_cost(r, l, after, c, first && c.src_mapped);
    };
    if (q.what == open::none && q.node.kind == candidate::codelet) {
        return folded();
    }
    const unsigned r32 = static_cast<unsigned>(r);
    const context pc = dit ? pass_context(c, r32, l, after, false, last)
                           : pass_context(c, r32, l, after, first, false);
    const cost_t cmul = dit ? d_.cmul_dit_cost(r, l, after, c) : d_.cmul_dif_cost(r, l, after, c);
    if (q.what == open::any) {
        ref t;
        const cost_t tree_cost = d_.child(pc, not_codelet(r), t);
        const cost_t other = tree_cost == kInf ? kInf : plus(cmul, tree_cost);
        return fixed(r) ? std::min(folded(), other) : other;
    }
    const cost_t tree_cost = general(q, pc);
    return tree_cost == kInf ? kInf : plus(cmul, tree_cost);
}

cost_t bounds::general_gt(const partial &p, const context &c)
{
    const std::uint64_t n = c.n;
    cost_t v = 0;
    std::uint64_t before = 1;
    std::vector<std::uint64_t> chain;
    for (std::size_t i = 0; i < p.kids.size(); ++i) {
        const partial &q = p.kids[i];
        if (q.what == open::gt_rest) {
            return plus(v, d_.gt_rest(gts(c), q.b, c, chain).any);
        }
        const std::uint64_t ni = top::length_of(q);
        const std::uint64_t after = n / (before * ni);
        v = plus(v, general(q, factor_context(c, ni, before, after, i == 0, after == 1)));
        before *= ni;
        chain.push_back(ni);
    }
    return v;
}

cost_t bounds::general_conv(const partial &p, const context &c)
{
    const candidate k = p.node.kind;
    const partial &first = p.kids.at(0);
    const partial &second = p.kids.at(1);
    const std::uint64_t M = top::length_of(first);
    const cost_t v = general(first, transform_context(c, M, k == candidate::rader_unpadded));
    const context sc = transform_context(c, M, false);
    if (second.what == open::second) {
        ref r;
        cost_t s = plus(conv_own(k, M, false, c), d_.child(sc, kAnyTree, r));
        if (k != candidate::bluestein) {
            s = std::min(s, plus(conv_own(k, M, true, c), d_.child(sc, bit(fused), r)));
        }
        return plus(v, s);
    }
    const bool fuse = k != candidate::bluestein && p.node.fuse;
    const cost_t s = fuse ? general_split(second, sc, true) : general(second, sc);
    return plus(v, plus(conv_own(k, M, fuse, c), s));
}

// A convolution's own ops, as conv_best costs them.
cost_t bounds::conv_own(candidate k, std::uint64_t M, bool fuse, const context &c)
{
    const std::uint64_t form = k == candidate::rader_unpadded ? 0
                               : k == candidate::rader_padded ? 1
                                                              : 2;
    const key id{c.n | (M << 24) | (form << 48) | (std::uint64_t{fuse} << 50), c.B | (c.m << 32),
                 flags_of(c)};
    if (const auto it = conv_own_.find(id); it != conv_own_.end()) {
        return it->second;
    }
    const cost_t v = d_.own([&](shape_list &s) {
        if (k == candidate::bluestein) {
            bluestein_pre(M, c, s);
            bluestein_mid(M, c, s);
            bluestein_post(M, c, s);
        } else {
            rader_pre(c.n, M, k == candidate::rader_padded, c, s);
            rader_mid(c.n, M, fuse, c, s);
            rader_post(c.n, M, c, s);
        }
    });
    conv_own_.emplace(id, v);
    return v;
}

split_tables &bounds::splits(const context &c)
{
    auto [it, fresh] = splits_.try_emplace(ctx_key(c));
    if (fresh) {
        it->second = std::make_unique<split_tables>(d_.divisors(c.n));
    }
    return *it->second;
}

gt_tables &bounds::gts(const context &c)
{
    auto [it, fresh] = gts_.try_emplace(ctx_key(c));
    if (fresh) {
        it->second = std::make_unique<gt_tables>(d_.divisors(c.n));
    }
    return *it->second;
}

// ---- The root's named trees

cost_t bounds::named_bound(const partial &p)
{
    const std::uint64_t n = top::length_of(p);
    cost_t best = kInf;
    if (p.what == open::any || (p.what == open::kind && p.k == candidate::cooley_tukey)) {
        auto [it, fresh] = m1_all_.try_emplace(n, kInf);
        if (fresh) {
            tree unused;
            it->second = d_.m1_best(n, false, unused);
        }
        best = it->second;
    } else if (p.what == open::none && p.node.kind == candidate::cooley_tukey) {
        best = m1_partial(p);
    }
    for (const named_tree &e : named_list(n)) {
        if (e.cost < best && top::admits(p, e.t)) {
            best = e.cost;
        }
    }
    return best;
}

// Pass (l, r) of M1's plan of n out of place, as m1_best costs it.
cost_t bounds::m1_pass_cost(std::uint64_t n, std::uint64_t r, std::uint64_t l, split_order order,
                            m1_kind kind)
{
    const std::uint64_t m = n / (l * r);
    return d_.piece(piece_ref{}, order == split_order::dit ? kM1DitPiece : kM1DifPiece, r, false, l,
                    m, static_cast<std::uint64_t>(kind), [&](shape_list &s) {
                        m1_pass(static_cast<unsigned>(r), l, m, order, kind, false, s);
                    });
}

// A free pass of M1 (DIT's first, DIF's last): its codelet, or the GENERIC DFT.
cost_t bounds::m1_leaf(std::uint64_t n, std::uint64_t r, std::uint64_t l, split_order order)
{
    if (r > kRadixMax) {
        return kInf;
    }
    const cost_t generic = m1_pass_cost(n, r, l, order, m1_kind::generic);
    return fixed(r) ? std::min(m1_pass_cost(n, r, l, order, m1_kind::plain), generic) : generic;
}

// M1's passes of n from l on, the least: twiddled codelets, and under DIF a free leaf last.
cost_t bounds::m1_rest(std::uint64_t n, split_order order, std::uint64_t l)
{
    const key id{n, l, order == split_order::dif ? 1u : 0u};
    if (const auto it = m1_rests_.find(id); it != m1_rests_.end()) {
        return it->second;
    }
    const std::uint64_t b = n / l;
    cost_t best = kInf;
    for (const std::uint64_t r : d_.divisors(b)) {
        const bool last = r == b;
        if (order == split_order::dif && last) {
            best = std::min(best, m1_leaf(n, b, l, order));
            continue;
        }
        if (!fixed(r)) {
            continue;
        }
        const cost_t p = m1_pass_cost(n, r, l, order, m1_kind::twiddled);
        best = std::min(best, last ? p : plus(p, m1_rest(n, order, l * r)));
    }
    m1_rests_.emplace(id, best);
    return best;
}

// The least M1 cost over the completions of a split at the root, kInf when none is stockham()'s
// tree.
cost_t bounds::m1_partial(const partial &p)
{
    const std::uint64_t n = p.node.n;
    const split_order order = p.node.order;
    const bool dit = order == split_order::dit;
    cost_t v = 0;
    std::uint64_t l = 1;
    for (std::size_t i = 0; i < p.kids.size(); ++i) {
        const partial &q = p.kids[i];
        if (q.what == open::rest) {
            return plus(v, m1_rest(n, order, l));
        }
        const std::uint64_t r = top::length_of(q);
        const bool last = l * r == n;
        const bool chosen = q.what == open::none;
        const bool codelet = chosen && q.node.kind == candidate::codelet;
        cost_t w = kInf;
        if (dit ? i == 0 : last) {
            if (q.what == open::any) {
                w = m1_leaf(n, r, l, order);
            } else if (codelet) {
                w = m1_pass_cost(n, r, l, order, m1_kind::plain);
            } else if (chosen && q.node.kind == candidate::direct) {
                w = m1_pass_cost(n, r, l, order, m1_kind::generic);
            }
        } else if (fixed(r) && (q.what == open::any || codelet)) {
            w = m1_pass_cost(n, r, l, order, m1_kind::twiddled);
        }
        if (w == kInf) {
            return kInf;
        }
        v = plus(v, w);
        l *= r;
    }
    return v;
}

const std::vector<bounds::named_tree> &bounds::named_list(std::uint64_t n)
{
    if (const auto it = named_.find(n); it != named_.end()) {
        return it->second;
    }
    std::vector<named_tree> out;
    for (std::vector<tree> trees : {d_.named_gt_trees(n), d_.named_rader_trees(n)}) {
        for (tree &u : trees) {
            const cost_t v = d_.lowered_cost(u, false);
            if (v != kInf) {
                out.push_back({std::move(u), v});
            }
        }
    }
    return named_.emplace(n, std::move(out)).first->second;
}

} // namespace

struct b2_ranking::impl {
    impl(const fixed_theta &t, const feature_params &params) : b(t, params) {}
    bounds b;
};

b2_ranking::b2_ranking(const fixed_theta &t, const feature_params &params)
    : m_(std::make_unique<impl>(t, params))
{
}

b2_ranking::~b2_ranking() = default;

top::cost_t b2_ranking::bound(const top::partial &p)
{
    return m_->b.bound(p);
}

top::cost_t b2_ranking::cost(const tree &t)
{
    return m_->b.cost(t);
}

} // namespace fcp::planner::model
