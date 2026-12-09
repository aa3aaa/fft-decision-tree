// The plans B2 searches, counted, enumerated by rank and drawn uniformly (plan_space.hpp,
// docs/planners/plan-space.md).
#include "plan_space.hpp"

#include "builder.hpp"
#include "candidates.hpp"

#include <algorithm>
#include <array>
#include <numeric>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fcp::planner::space {

namespace {

constexpr std::uint64_t kLengthLimit = std::uint64_t{1} << 20; // B2's domain (b2.hpp)

// The candidate kinds in rank order; an adapter takes its child's.
constexpr std::array<candidate, 7> kKinds = {
    candidate::codelet,     candidate::direct,         candidate::cooley_tukey,
    candidate::good_thomas, candidate::rader_unpadded, candidate::rader_padded,
    candidate::bluestein,
};

bool fixed(std::uint64_t n)
{
    return n <= 16 && is_fixed_radix(static_cast<unsigned>(n));
}

std::uint64_t slot_key(const slot &s)
{
    return (s.n << 8) | (static_cast<std::uint64_t>(s.pos) << 3) | (s.src_mapped ? 4u : 0u) |
           (s.dst_mapped ? 2u : 0u) | (s.in_place ? 1u : 0u);
}

slot at_pos(std::uint64_t n, position pos, bool src, bool dst)
{
    return {n, pos, src, dst, false};
}

void check_length(std::uint64_t n)
{
    if (n == 0 || n > kLengthLimit) {
        throw std::invalid_argument("fcp::planner::space: n = " + std::to_string(n) +
                                    " is not in [1, 2^20]");
    }
}

[[noreturn]] void refuse(const tree &t, const std::string &why)
{
    std::string text;
    try {
        text = to_text(t);
    } catch (const std::invalid_argument &) {
        text = "a tree to_text refuses";
    }
    throw std::invalid_argument("fcp::planner::space: not a plan B2 searches (" + why +
                                "): " + text);
}

tree without_depth(tree t)
{
    t.kernel_depth.reset();
    for (tree &c : t.children) {
        c = without_depth(std::move(c));
    }
    return t;
}

// The default leaf of a pass of radix r, if it has one.
std::optional<tree> default_pass(std::uint64_t r)
{
    if (fixed(r)) {
        return codelet_node(r);
    }
    if (r <= kRadixMax) {
        return direct_node(r);
    }
    return std::nullopt;
}

// The tree each pass of a canonical cooley_tukey node runs (tree.hpp), leaves written out.
std::vector<tree> per_pass(const tree &t)
{
    const std::size_t k = t.radices.size();
    std::vector<tree> out;
    if (t.children.size() == k) {
        out = t.children;
    } else if (t.children.size() <= 1) {
        // One child is the twiddle-free pass's; every other pass runs its default leaf.
        const std::size_t free_pass = t.order == split_order::dit ? 0 : k - 1;
        for (std::size_t i = 0; i < k; ++i) {
            if (t.children.size() == 1 && i == free_pass) {
                out.push_back(t.children[0]);
                continue;
            }
            std::optional<tree> d = default_pass(t.radices[i]);
            if (!d) {
                refuse(t,
                       "a pass of radix " + std::to_string(t.radices[i]) + " has no default leaf");
            }
            out.push_back(std::move(*d));
        }
    } else {
        refuse(t, "a split's children are none, one or one per pass");
    }
    std::vector<unsigned> radices = t.radices;
    if (without_depth(stockham_passes_node(std::move(radices), t.order, out)) != without_depth(t)) {
        refuse(t, "a split not in its canonical form");
    }
    return out;
}

} // namespace

// A count and the blocks it sums, one per candidate in rank order (the d of divisors(), or the M
// of convolution_lengths()), so that taking a rank apart only compares and subtracts.
struct sum_of {
    natural sum;
    std::vector<natural> blk;
};

struct plan_space::impl {
    std::unordered_map<std::uint64_t, std::vector<std::uint64_t>> divs;
    std::unordered_map<std::uint64_t, natural> totals;
    std::unordered_map<std::uint64_t, sum_of> cts, rests, gts, gt_rests, convs, fuseds;

    // The d with d | v and 1 < d <= v, ascending (B2's order: dp::divisors).
    const std::vector<std::uint64_t> &divisors(std::uint64_t v)
    {
        if (const auto it = divs.find(v); it != divs.end()) {
            return it->second;
        }
        std::vector<std::uint64_t> d = proper_divisors(v);
        std::reverse(d.begin(), d.end());
        if (v > 1) {
            d.push_back(v);
        }
        return divs.emplace(v, std::move(d)).first->second;
    }

    // ---- Counts ---------------------------------------------------------------------------------

    // The trees of kind k, not adapters, at length n in position pos with these maps.
    natural own(std::uint64_t n, position pos, candidate k, bool src, bool dst)
    {
        switch (k) {
        case candidate::codelet:
            return natural(fixed(n) ? 1u : 0u);
        case candidate::direct:
            return natural((n >= 1 && n <= kRadixMax) ? 1u : 0u);
        case candidate::cooley_tukey:
            return pos == position::pass ? natural() : ct(n, src, dst).sum;
        case candidate::good_thomas:
            return pos == position::factor ? natural() : gt(n).sum;
        case candidate::rader_unpadded:
        case candidate::rader_padded:
        case candidate::bluestein:
            return conv(k, n).sum;
        case candidate::adapter:
            break;
        }
        throw std::logic_error("fcp::planner::space: own() of an adapter");
    }

    // The trees of kind k at s, adapters around a tree of kind k included.
    natural kind_total(const slot &s, candidate k)
    {
        natural v = own(s.n, s.pos, k, s.src_mapped, s.dst_mapped);
        if (s.src_mapped || s.in_place) {
            v += own(s.n, s.pos, k, false, s.dst_mapped);
        }
        if (s.dst_mapped || s.in_place) {
            v += own(s.n, s.pos, k, s.src_mapped, false);
        }
        return v;
    }

    // The trees of the kinds before k at s.
    natural before(const slot &s, candidate k)
    {
        natural v;
        for (const candidate j : kKinds) {
            if (j == k) {
                return v;
            }
            v += kind_total(s, j);
        }
        throw std::invalid_argument("fcp::planner::space: the adapter is not a stratum");
    }

    const natural &total(const slot &s)
    {
        const std::uint64_t key = slot_key(s);
        if (const auto it = totals.find(key); it != totals.end()) {
            return it->second;
        }
        natural v;
        for (const candidate k : kKinds) {
            v += kind_total(s, k);
        }
        return totals.emplace(key, std::move(v)).first->second;
    }

    // Splits of n: per first radix a (divisors(n) but n), the DIT block, which the DIF block
    // equals. Pass 1 reads src, the last pass writes dst.
    const sum_of &ct(std::uint64_t n, bool src, bool dst)
    {
        const std::uint64_t key = (n << 2) | (src ? 2u : 0u) | (dst ? 1u : 0u);
        if (const auto it = cts.find(key); it != cts.end()) {
            return it->second;
        }
        sum_of e;
        for (const std::uint64_t a : divisors(n)) {
            if (a == n) {
                break;
            }
            e.blk.push_back(total(at_pos(a, position::pass, src, false)) * rest(n / a, dst).sum);
            e.sum += e.blk.back();
            e.sum += e.blk.back();
        }
        return cts.emplace(key, std::move(e)).first->second;
    }

    // The passes after the first, b their product, the last writing dst: per next radix p
    // (divisors(b)), p = b being the last pass.
    const sum_of &rest(std::uint64_t b, bool dst)
    {
        const std::uint64_t key = (b << 1) | (dst ? 1u : 0u);
        if (const auto it = rests.find(key); it != rests.end()) {
            return it->second;
        }
        sum_of e;
        for (const std::uint64_t p : divisors(b)) {
            e.blk.push_back(p == b ? total(at_pos(b, position::pass, false, dst))
                                   : total(at_pos(p, position::pass, false, false)) *
                                         rest(b / p, dst).sum);
            e.sum += e.blk.back();
        }
        return rests.emplace(key, std::move(e)).first->second;
    }

    // Flat Good-Thomas nodes of n (variant scratch), per first factor a (divisors(n) but n; 0
    // where a is not coprime to n / a). Factor 1 reads through the input map and the last writes
    // through the output map, whatever the node's own maps.
    const sum_of &gt(std::uint64_t n)
    {
        if (const auto it = gts.find(n); it != gts.end()) {
            return it->second;
        }
        sum_of e;
        for (const std::uint64_t a : divisors(n)) {
            if (a == n) {
                break;
            }
            e.blk.push_back(std::gcd(a, n / a) == 1
                                ? total(at_pos(a, position::factor, true, false)) *
                                      gt_rest(n / a).sum
                                : natural());
            e.sum += e.blk.back();
        }
        return gts.emplace(n, std::move(e)).first->second;
    }

    // The factors after the first, b their product: per next factor a (divisors(b)), a = b being
    // the last.
    const sum_of &gt_rest(std::uint64_t b)
    {
        if (const auto it = gt_rests.find(b); it != gt_rests.end()) {
            return it->second;
        }
        sum_of e;
        for (const std::uint64_t a : divisors(b)) {
            if (a == b) {
                e.blk.push_back(total(at_pos(b, position::factor, false, true)));
            } else if (std::gcd(a, b / a) == 1) {
                e.blk.push_back(total(at_pos(a, position::factor, false, false)) *
                                gt_rest(b / a).sum);
            } else {
                e.blk.emplace_back();
            }
            e.sum += e.blk.back();
        }
        return gt_rests.emplace(b, std::move(e)).first->second;
    }

    // Convolutions of n of kind k, per M (convolution_lengths): Rader's first transform reads
    // through a map in form (a).
    const sum_of &conv(candidate k, std::uint64_t n)
    {
        const std::uint64_t key =
            (n << 2) |
            (k == candidate::rader_unpadded ? 0u : (k == candidate::rader_padded ? 1u : 2u));
        if (const auto it = convs.find(key); it != convs.end()) {
            return it->second;
        }
        sum_of e;
        for (const std::uint64_t M : convolution_lengths(k, n)) {
            e.blk.push_back(total(at_pos(M, position::any, k == candidate::rader_unpadded, false)) *
                            second_count(k, M));
            e.sum += e.blk.back();
        }
        return convs.emplace(key, std::move(e)).first->second;
    }

    // A convolution's second transform: any tree, then for Rader a fused one.
    natural second_count(candidate k, std::uint64_t M)
    {
        natural v = total(at_pos(M, position::any, false, false));
        if (k != candidate::bluestein) {
            v += fused(M).sum;
        }
        return v;
    }

    // Fused second transforms of length M, per pass-1 radix a (divisors(M) but M; 0 where a has
    // no codelet): DIT splits whose pass 1 is that codelet.
    const sum_of &fused(std::uint64_t M)
    {
        if (const auto it = fuseds.find(M); it != fuseds.end()) {
            return it->second;
        }
        sum_of e;
        for (const std::uint64_t a : divisors(M)) {
            if (a == M) {
                break;
            }
            e.blk.push_back(fixed(a) ? rest(M / a, false).sum : natural());
            e.sum += e.blk.back();
        }
        return fuseds.emplace(M, std::move(e)).first->second;
    }

    // Where x is in v; the caller refuses the tree when it is not there.
    static std::optional<std::size_t> index_of(const std::vector<std::uint64_t> &v, std::uint64_t x)
    {
        const auto it = std::find(v.begin(), v.end(), x);
        return it == v.end() ? std::nullopt : std::optional<std::size_t>(it - v.begin());
    }

    static natural sum_before(const sum_of &e, std::size_t i)
    {
        natural v;
        for (std::size_t j = 0; j < i; ++j) {
            v += e.blk[j];
        }
        return v;
    }

    // ---- Trees by rank --------------------------------------------------------------------------

    tree build(const slot &s, natural r)
    {
        for (const candidate k : kKinds) {
            natural o = own(s.n, s.pos, k, s.src_mapped, s.dst_mapped);
            if (r < o) {
                return own_tree(k, s.n, s.src_mapped, s.dst_mapped, std::move(r));
            }
            r -= o;
            if (s.src_mapped || s.in_place) {
                o = own(s.n, s.pos, k, false, s.dst_mapped);
                if (r < o) {
                    return adapter_node(adapter_kind::to_scratch,
                                        own_tree(k, s.n, false, s.dst_mapped, std::move(r)));
                }
                r -= o;
            }
            if (s.dst_mapped || s.in_place) {
                o = own(s.n, s.pos, k, s.src_mapped, false);
                if (r < o) {
                    return adapter_node(adapter_kind::in_place_by_copy,
                                        own_tree(k, s.n, s.src_mapped, false, std::move(r)));
                }
                r -= o;
            }
        }
        throw std::out_of_range("fcp::planner::space: a rank beyond the count of n = " +
                                std::to_string(s.n));
    }

    tree own_tree(candidate k, std::uint64_t n, bool src, bool dst, natural r)
    {
        switch (k) {
        case candidate::codelet:
            return codelet_node(n);
        case candidate::direct:
            return direct_node(n);
        case candidate::cooley_tukey: {
            const sum_of &e = ct(n, src, dst);
            const std::vector<std::uint64_t> &d = divisors(n);
            for (std::size_t i = 0; i < e.blk.size(); ++i) {
                for (const split_order order : {split_order::dit, split_order::dif}) {
                    if (r < e.blk[i]) {
                        const std::uint64_t a = d[i];
                        const slot first = at_pos(a, position::pass, src, false);
                        quotient qr = divide(r, rest(n / a, dst).sum);
                        std::vector<unsigned> radices{static_cast<unsigned>(a)};
                        std::vector<tree> trees{build(first, std::move(qr.q))};
                        rest_trees(n / a, dst, std::move(qr.r), radices, trees);
                        return stockham_passes_node(std::move(radices), order, std::move(trees));
                    }
                    r -= e.blk[i];
                }
            }
            break;
        }
        case candidate::good_thomas: {
            const sum_of &e = gt(n);
            const std::vector<std::uint64_t> &d = divisors(n);
            for (std::size_t i = 0; i < e.blk.size(); ++i) {
                if (r < e.blk[i]) {
                    const std::uint64_t a = d[i];
                    const slot first = at_pos(a, position::factor, true, false);
                    quotient qr = divide(r, gt_rest(n / a).sum);
                    std::vector<tree> factors{build(first, std::move(qr.q))};
                    gt_rest_trees(n / a, std::move(qr.r), factors);
                    return gt_node(gt_variant::scratch, std::move(factors));
                }
                r -= e.blk[i];
            }
            break;
        }
        case candidate::rader_unpadded:
        case candidate::rader_padded:
        case candidate::bluestein: {
            const sum_of &e = conv(k, n);
            const std::vector<std::uint64_t> lengths = convolution_lengths(k, n);
            for (std::size_t i = 0; i < e.blk.size(); ++i) {
                if (r < e.blk[i]) {
                    const std::uint64_t M = lengths[i];
                    const slot first =
                        at_pos(M, position::any, k == candidate::rader_unpadded, false);
                    const slot second = at_pos(M, position::any, false, false);
                    quotient qr = divide(r, second_count(k, M));
                    tree t1 = build(first, std::move(qr.q));
                    const natural &unfused = total(second);
                    const bool fuse = !(qr.r < unfused);
                    tree t2 = fuse ? fused_tree(M, qr.r - unfused) : build(second, std::move(qr.r));
                    if (k == candidate::rader_unpadded) {
                        return rader_a_node(n, std::move(t1), std::move(t2), std::nullopt, fuse);
                    }
                    if (k == candidate::rader_padded) {
                        return rader_b_node(n, M, std::move(t1), std::move(t2), std::nullopt, fuse);
                    }
                    return bluestein_node(n, M, std::move(t1), std::move(t2));
                }
                r -= e.blk[i];
            }
            break;
        }
        case candidate::adapter:
            break;
        }
        throw std::logic_error("fcp::planner::space: no tree of kind " +
                               std::to_string(static_cast<int>(k)) +
                               " at this rank, n = " + std::to_string(n));
    }

    void rest_trees(std::uint64_t b, bool dst, natural r, std::vector<unsigned> &radices,
                    std::vector<tree> &trees)
    {
        const sum_of &e = rest(b, dst);
        const std::vector<std::uint64_t> &d = divisors(b);
        for (std::size_t i = 0; i < e.blk.size(); ++i) {
            if (r < e.blk[i]) {
                const std::uint64_t p = d[i];
                radices.push_back(static_cast<unsigned>(p));
                if (p == b) {
                    trees.push_back(build(at_pos(b, position::pass, false, dst), std::move(r)));
                    return;
                }
                quotient qr = divide(r, rest(b / p, dst).sum);
                trees.push_back(build(at_pos(p, position::pass, false, false), std::move(qr.q)));
                rest_trees(b / p, dst, std::move(qr.r), radices, trees);
                return;
            }
            r -= e.blk[i];
        }
        throw std::logic_error("fcp::planner::space: a rank beyond the passes of " +
                               std::to_string(b));
    }

    void gt_rest_trees(std::uint64_t b, natural r, std::vector<tree> &factors)
    {
        const sum_of &e = gt_rest(b);
        const std::vector<std::uint64_t> &d = divisors(b);
        for (std::size_t i = 0; i < e.blk.size(); ++i) {
            if (r < e.blk[i]) {
                const std::uint64_t a = d[i];
                if (a == b) {
                    factors.push_back(
                        build(at_pos(b, position::factor, false, true), std::move(r)));
                    return;
                }
                quotient qr = divide(r, gt_rest(b / a).sum);
                factors.push_back(
                    build(at_pos(a, position::factor, false, false), std::move(qr.q)));
                gt_rest_trees(b / a, std::move(qr.r), factors);
                return;
            }
            r -= e.blk[i];
        }
        throw std::logic_error("fcp::planner::space: a rank beyond the factors of " +
                               std::to_string(b));
    }

    tree fused_tree(std::uint64_t M, natural r)
    {
        const sum_of &e = fused(M);
        const std::vector<std::uint64_t> &d = divisors(M);
        for (std::size_t i = 0; i < e.blk.size(); ++i) {
            if (r < e.blk[i]) {
                const std::uint64_t a = d[i];
                std::vector<unsigned> radices{static_cast<unsigned>(a)};
                std::vector<tree> trees{codelet_node(a)};
                rest_trees(M / a, false, std::move(r), radices, trees);
                return stockham_passes_node(std::move(radices), split_order::dit, std::move(trees));
            }
            r -= e.blk[i];
        }
        throw std::logic_error("fcp::planner::space: a rank beyond the fused transforms of " +
                               std::to_string(M));
    }

    // ---- Ranks of trees -------------------------------------------------------------------------

    natural rank(const tree &t, const slot &s)
    {
        if (t.n != s.n) {
            refuse(t, "length " + std::to_string(t.n) + " where " + std::to_string(s.n) +
                          " is planned");
        }
        if (t.kind != candidate::adapter) {
            return before(s, t.kind) + own_rank(t, t.kind, s.n, s.pos, s.src_mapped, s.dst_mapped);
        }
        if (!stray_field(t).empty() || t.children.size() != 1) {
            refuse(t, "an adapter has one child and no other field");
        }
        const tree &c = t.children[0];
        if (c.kind == candidate::adapter || c.n != t.n) {
            refuse(t, "an adapter wraps a tree of its length that is not an adapter");
        }
        const candidate k = c.kind;
        natural base = before(s, k) + own(s.n, s.pos, k, s.src_mapped, s.dst_mapped);
        if (t.adapter == adapter_kind::to_scratch) {
            if (!s.src_mapped && !s.in_place) {
                refuse(t, "to_scratch where src is not mapped and the plan not in place");
            }
            return base + own_rank(c, k, s.n, s.pos, false, s.dst_mapped);
        }
        if (!s.dst_mapped && !s.in_place) {
            refuse(t, "in_place_by_copy where dst is not mapped and the plan not in place");
        }
        if (s.src_mapped || s.in_place) {
            base += own(s.n, s.pos, k, false, s.dst_mapped);
        }
        return base + own_rank(c, k, s.n, s.pos, s.src_mapped, false);
    }

    natural own_rank(const tree &t, candidate k, std::uint64_t n, position pos, bool src, bool dst)
    {
        if (t.n != n || !stray_field(t).empty()) {
            refuse(t, "a node with a wrong length or a field its kind does not use");
        }
        switch (k) {
        case candidate::codelet:
            if (!fixed(n) || !t.children.empty()) {
                refuse(t, "a codelet of a radix without one");
            }
            return {};
        case candidate::direct:
            if (n == 0 || n > kRadixMax || !t.children.empty()) {
                refuse(t, "a direct DFT above 64");
            }
            return {};
        case candidate::cooley_tukey: {
            if (pos == position::pass) {
                refuse(t, "a split as a split's pass");
            }
            if (t.radices.size() < 2) {
                refuse(t, "a split of fewer than two passes");
            }
            std::uint64_t prod = 1;
            for (const unsigned r : t.radices) {
                if (r < 2 || prod > n / r) {
                    refuse(t, "radices that do not multiply to n");
                }
                prod *= r;
            }
            if (prod != n) {
                refuse(t, "radices that do not multiply to n");
            }
            const std::vector<tree> trees = per_pass(t);
            const std::uint64_t a = t.radices[0];
            const sum_of &e = ct(n, src, dst);
            const std::optional<std::size_t> i = index_of(divisors(n), a);
            if (!i || a == n) {
                refuse(t, "a first radix that is not a factor of n");
            }
            natural off = sum_before(e, *i);
            off += off;
            if (t.order == split_order::dif) {
                off += e.blk[*i];
            }
            return off +
                   rank(trees[0], at_pos(a, position::pass, src, false)) * rest(n / a, dst).sum +
                   rest_rank(std::span(t.radices).subspan(1), std::span(trees).subspan(1), n / a,
                             dst);
        }
        case candidate::good_thomas: {
            if (pos == position::factor) {
                refuse(t, "a Good-Thomas node as a Good-Thomas factor");
            }
            if (t.variant != gt_variant::scratch || t.children.size() < 2) {
                refuse(t, "a Good-Thomas node other than a flat one of variant scratch");
            }
            const std::uint64_t a = t.children[0].n;
            if (a < 2 || a >= n || n % a != 0 || std::gcd(a, n / a) != 1) {
                refuse(t, "a first factor that is not a coprime factor of n");
            }
            const std::optional<std::size_t> i = index_of(divisors(n), a);
            return sum_before(gt(n), *i) +
                   rank(t.children[0], at_pos(a, position::factor, true, false)) *
                       gt_rest(n / a).sum +
                   gt_rest_rank(std::span(t.children).subspan(1), n / a);
        }
        case candidate::rader_unpadded:
        case candidate::rader_padded:
        case candidate::bluestein: {
            if (t.children.size() != 2) {
                refuse(t, "a convolution without two transforms");
            }
            const std::optional<std::size_t> i = index_of(convolution_lengths(k, n), t.m);
            if (!i) {
                refuse(t, "a convolution length docs/plan.md section 3 does not offer");
            }
            const std::uint64_t M = t.m;
            const slot first = at_pos(M, position::any, k == candidate::rader_unpadded, false);
            const slot second = at_pos(M, position::any, false, false);
            const natural r2 =
                t.fuse ? total(second) + fused_rank(t.children[1], M) : rank(t.children[1], second);
            return sum_before(conv(k, n), *i) + rank(t.children[0], first) * second_count(k, M) +
                   r2;
        }
        case candidate::adapter:
            break;
        }
        refuse(t, "an adapter around an adapter");
    }

    natural rest_rank(std::span<const unsigned> radices, std::span<const tree> trees,
                      std::uint64_t b, bool dst)
    {
        const std::uint64_t p = radices[0];
        const std::optional<std::size_t> i = index_of(divisors(b), p);
        if (!i) {
            refuse(trees[0], "a pass whose radix does not divide what is left");
        }
        const natural off = sum_before(rest(b, dst), *i);
        if (radices.size() == 1) {
            if (p != b) {
                refuse(trees[0], "a last pass that leaves a factor");
            }
            return off + rank(trees[0], at_pos(b, position::pass, false, dst));
        }
        if (p == b) {
            refuse(trees[0], "passes after the product is reached");
        }
        return off +
               rank(trees[0], at_pos(p, position::pass, false, false)) * rest(b / p, dst).sum +
               rest_rank(radices.subspan(1), trees.subspan(1), b / p, dst);
    }

    natural gt_rest_rank(std::span<const tree> factors, std::uint64_t b)
    {
        const std::uint64_t a = factors[0].n;
        const std::optional<std::size_t> i = index_of(divisors(b), a);
        if (!i) {
            refuse(factors[0], "a factor that does not divide what is left");
        }
        const natural off = sum_before(gt_rest(b), *i);
        if (factors.size() == 1) {
            if (a != b) {
                refuse(factors[0], "a last factor that leaves a factor");
            }
            return off + rank(factors[0], at_pos(b, position::factor, false, true));
        }
        if (a == b || std::gcd(a, b / a) != 1) {
            refuse(factors[0], "factors that are not coprime");
        }
        return off +
               rank(factors[0], at_pos(a, position::factor, false, false)) * gt_rest(b / a).sum +
               gt_rest_rank(factors.subspan(1), b / a);
    }

    natural fused_rank(const tree &t, std::uint64_t M)
    {
        if (t.kind != candidate::cooley_tukey || t.order != split_order::dit || t.n != M ||
            t.radices.size() < 2 || !stray_field(t).empty()) {
            refuse(t, "a fused transform that is not a DIT split of its length");
        }
        const std::vector<tree> trees = per_pass(t);
        const std::uint64_t a = t.radices[0];
        const std::optional<std::size_t> i = index_of(divisors(M), a);
        if (!i || a == M || !fixed(a) || without_depth(trees[0]) != codelet_node(a)) {
            refuse(t, "a fused transform whose pass 1 is not a codelet");
        }
        return sum_before(fused(M), *i) + rest_rank(std::span(t.radices).subspan(1),
                                                    std::span(trees).subspan(1), M / a, false);
    }
};

plan_space::plan_space() : m_(std::make_unique<impl>()) {}

plan_space::~plan_space() = default;

natural plan_space::count(std::uint64_t n, bool in_place)
{
    check_length(n);
    return m_->total({n, position::any, false, false, in_place});
}

natural plan_space::count(std::uint64_t n, bool in_place, candidate k)
{
    check_length(n);
    if (k == candidate::adapter) {
        throw std::invalid_argument("fcp::planner::space: the adapter is not a stratum");
    }
    return m_->kind_total({n, position::any, false, false, in_place}, k);
}

natural plan_space::first_rank(std::uint64_t n, bool in_place, candidate k)
{
    check_length(n);
    return m_->before({n, position::any, false, false, in_place}, k);
}

tree plan_space::at(std::uint64_t n, bool in_place, const natural &r)
{
    check_length(n);
    return at({n, position::any, false, false, in_place}, r);
}

natural plan_space::rank(const tree &t, bool in_place)
{
    check_length(t.n);
    return rank(t, {t.n, position::any, false, false, in_place});
}

natural plan_space::count(const slot &s)
{
    return m_->total(s);
}

tree plan_space::at(const slot &s, const natural &r)
{
    if (!(r < m_->total(s))) {
        throw std::out_of_range("fcp::planner::space: rank " + r.decimal() +
                                " of n = " + std::to_string(s.n) + ", which has " +
                                m_->total(s).decimal() + " trees there");
    }
    return m_->build(s, r);
}

natural plan_space::rank(const tree &t, const slot &s)
{
    return m_->rank(t, s);
}

natural plan_space::own_count(std::uint64_t n, position pos, candidate k, bool src, bool dst)
{
    if (n == 0) {
        throw std::invalid_argument("fcp::planner::space: own_count of n = 0");
    }
    if (k == candidate::adapter) {
        throw std::invalid_argument("fcp::planner::space: own_count of the adapter");
    }
    return m_->own(n, pos, k, src, dst);
}

tree plan_space::own_at(candidate k, std::uint64_t n, bool src, bool dst, const natural &r)
{
    // own_tree takes no position: a split is never asked for at a pass, nor Good-Thomas at a
    // factor, since their counts there are 0.
    if (!(r < own_count(n, position::any, k, src, dst))) {
        throw std::out_of_range("fcp::planner::space: own_at beyond the trees of that kind");
    }
    return m_->own_tree(k, n, src, dst, r);
}

natural plan_space::rest_count(std::uint64_t b, bool dst)
{
    if (b == 0) {
        throw std::invalid_argument("fcp::planner::space: a product of 0");
    }
    return m_->rest(b, dst).sum;
}

void plan_space::rest_at(std::uint64_t b, bool dst, const natural &r,
                         std::vector<unsigned> &radices, std::vector<tree> &passes)
{
    if (!(r < rest_count(b, dst))) {
        throw std::out_of_range("fcp::planner::space: rest_at beyond the passes of b");
    }
    m_->rest_trees(b, dst, r, radices, passes);
}

natural plan_space::gt_rest_count(std::uint64_t b)
{
    if (b == 0) {
        throw std::invalid_argument("fcp::planner::space: a product of 0");
    }
    return m_->gt_rest(b).sum;
}

void plan_space::gt_rest_at(std::uint64_t b, const natural &r, std::vector<tree> &factors)
{
    if (!(r < gt_rest_count(b))) {
        throw std::out_of_range("fcp::planner::space: gt_rest_at beyond the factors of b");
    }
    m_->gt_rest_trees(b, r, factors);
}

natural plan_space::fused_count(std::uint64_t M)
{
    if (M == 0) {
        throw std::invalid_argument("fcp::planner::space: a product of 0");
    }
    return m_->fused(M).sum;
}

tree plan_space::fused_at(std::uint64_t M, const natural &r)
{
    if (!(r < fused_count(M))) {
        throw std::out_of_range("fcp::planner::space: fused_at beyond the fused transforms of M");
    }
    return m_->fused_tree(M, r);
}

natural uniform_below(const natural &c, const std::function<std::uint64_t()> &next)
{
    if (c.is_zero()) {
        throw std::invalid_argument("fcp::planner::space::uniform_below: no rank below 0");
    }
    const std::size_t k = std::max<std::size_t>(1, (c - natural(1)).words().size());
    std::vector<std::uint64_t> top(k + 1, 0);
    top[k] = 1;
    const natural span_end = natural::from_words(std::move(top)); // 2^(64k)
    const natural limit = span_end - divide(span_end, c).r;
    for (;;) {
        std::vector<std::uint64_t> w(k);
        for (std::uint64_t &x : w) {
            x = next();
        }
        const natural x = natural::from_words(std::move(w));
        if (x < limit) {
            return divide(x, c).r;
        }
    }
}

} // namespace fcp::planner::space
