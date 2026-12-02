// The plans the exit sweep runs for one N (exit_cases.hpp says which case runs which N):
// representatives(), a fixed list over every family that applies, for every N, and
// every_plan_to_64(), every call of every entry point and the composer's enumeration, for N <= 64.
//
// Nothing here checks a plan; each goes to a sink as a request, with the tree it must be the plan
// of, whose accuracy depth gives its bound. No two requests of an N are the same (exit_test.cpp
// fails a repeat): the tree, the mode and the note together say which plan it is.
#pragma once

#include "composed_trees.hpp"
#include "exit_cases.hpp"

#include "compose_size.hpp"
#include "fcp/plan.hpp"
#include "fcp/planner.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace fcp::exit_sweep {

using planner::tree;

struct request {
    family f = stockham;
    tree t; // K recorded
    bool inverse = false;
    bool in_place = false;
    std::function<format::plan()> make;
    std::string note = {};     // what the tree does not say: see stockham_note()
    std::string baseline = {}; // the registry entry that planned it and reported t, if one did
};
using sink = std::function<void(const request &)>;
using mode_maker = std::function<format::plan(bool inverse, bool in_place)>;

enum class modes : std::uint8_t { all, in_place_only, out_of_place_only };

// One request per direction and placement.
inline void in_modes(family f, const tree &t, const sink &out, const mode_maker &make,
                     modes which = modes::all)
{
    for (const bool inverse : {false, true}) {
        for (const bool in_place : {false, true}) {
            if (which != modes::all && in_place != (which == modes::in_place_only)) {
                continue;
            }
            out({f, t, inverse, in_place, [&] { return make(inverse, in_place); }});
        }
    }
}

// The same, lowering the tree.
inline void lowered(family f, const tree &t, const sink &out, modes which = modes::all)
{
    const tree k = planner::with_kernel_depths(t);
    in_modes(
        f, k, out,
        [&](bool inverse, bool in_place) { return planner::lower(k, inverse, in_place); }, which);
}

inline planner::split_order order_of(planner::twiddles tw)
{
    return tw == planner::twiddles::dif ? planner::split_order::dif : planner::split_order::dit;
}

// ---- The families -------------------------------------------------------------------------------

// What stockham() is asked for and its tree does not say: DIF for a single pass, which has the same
// tree as DIT, and M1's copy ending.
inline std::string stockham_note(const std::vector<unsigned> &order, planner::twiddles tw,
                                 bool copy)
{
    return std::string(order.size() == 1 && tw == planner::twiddles::dif ? " asked as dif" : "") +
           (copy ? " copy ending" : "");
}

// M1's exit test: the planner's own plan, and every variant of each distinct radix order of three.
inline void stockham_plans(std::uint64_t n, const sink &out)
{
    using planner::odd_last;
    using planner::twiddles;
    if (!planner::is_smooth7(n)) {
        return;
    }
    in_modes(
        stockham,
        planner::stockham_tree(n, planner::greedy_desc(n), planner::split_order::dit, false),
        [&](request r) {
            r.note = " by plan()";
            out(r);
        },
        [&](bool inverse, bool in_place) { return planner::plan(n, inverse, in_place); });
    if (n == 1) {
        return;
    }
    std::set<std::vector<unsigned>> orders;
    for (const auto &order :
         {planner::greedy_desc(n), planner::greedy_asc(n), planner::primes_asc(n)}) {
        if (!orders.insert(order).second) {
            continue;
        }
        for (const twiddles tw : {twiddles::dit, twiddles::dif}) {
            const tree t = planner::stockham_tree(n, order, order_of(tw), false);
            for (const odd_last odd : {odd_last::in_place, odd_last::copy}) {
                const bool copy = odd == odd_last::copy;
                if (copy && order.size() % 2 == 0) {
                    continue; // the ending only differs for an odd number of passes
                }
                in_modes(
                    stockham, t,
                    [&](request r) {
                        r.note = stockham_note(order, tw, copy);
                        out(r);
                    },
                    [&](bool inverse, bool in_place) {
                        return planner::stockham(n, order, {inverse, in_place, tw, odd, false});
                    },
                    copy ? modes::in_place_only : modes::all);
            }
        }
    }
}

// DIT and DIF over the planner's pass list for a composite N that is not 7-smooth, with a plain
// block for a pass above 64. The DIF half is the composer's other twiddle path, which no planner of
// trees writes yet.
inline void split_plans(std::uint64_t n, const sink &out)
{
    if (planner::is_smooth7(n) || planner::is_prime(n)) {
        return;
    }
    const std::vector<std::uint64_t> radices = test::radices_of(planner::dit_passes(n));
    for (const planner::split_order order :
         {planner::split_order::dit, planner::split_order::dif}) {
        lowered(split, test::split_of(radices, order, test::base), out);
    }
}

// The splits n = a * b, a and b >= 2 and coprime, by ascending a.
inline std::vector<std::pair<std::uint64_t, std::uint64_t>> coprime_splits(std::uint64_t n)
{
    std::vector<std::pair<std::uint64_t, std::uint64_t>> out;
    for (std::uint64_t a = 2; a < n; ++a) {
        if (n % a == 0 && std::gcd(a, n / a) == 1) {
            out.emplace_back(a, n / a);
        }
    }
    return out;
}

// Every plan good_thomas() has for one split with both factors <= 64. Direct has no IN_PLACE form.
inline void good_thomas_plans(family f, std::uint64_t a, std::uint64_t b,
                              planner::gt_variant variant, const sink &out)
{
    in_modes(
        f, planner::good_thomas_tree(a, b, variant), out,
        [&](bool inverse, bool in_place) {
            return planner::good_thomas(a, b, variant, inverse, in_place);
        },
        variant == planner::gt_variant::direct ? modes::out_of_place_only : modes::all);
}

// The first coprime split, whose larger factor is often above 64 and then a block of its own; the
// direct and the rotated form of the first split they take; and all the prime powers in one node.
inline void gt_plans(std::uint64_t n, const sink &out)
{
    const auto splits = coprime_splits(n);
    if (splits.empty()) {
        return;
    }
    lowered(gt,
            planner::gt_node(planner::gt_variant::scratch,
                             {test::base(splits[0].first), test::base(splits[0].second)}),
            out);
    const auto flat = std::find_if(splits.begin(), splits.end(),
                                   [](const auto &s) { return s.first <= 64 && s.second <= 64; });
    if (flat != splits.end()) {
        good_thomas_plans(gt_variants, flat->first, flat->second, planner::gt_variant::direct, out);
        good_thomas_plans(gt_variants, flat->first, flat->second, planner::gt_variant::rotated,
                          out);
    }
    const std::vector<std::uint64_t> powers = test::prime_powers(n);
    if (powers.size() > 2) {
        lowered(gt_powers, test::gt_of(powers, test::base), out);
    }
}

// rader() for each of these options, with and without the fused kernel; equal trees once.
inline void rader_plans(family f, std::uint64_t p, const std::vector<planner::rader_options> &opts,
                        const sink &out)
{
    std::set<std::string> seen;
    for (planner::rader_options opt : opts) {
        for (const bool fuse : {false, true}) {
            opt.fuse = fuse;
            const tree t = planner::rader_tree(p, opt);
            if (!seen.insert(planner::to_text(t)).second) {
                continue;
            }
            in_modes(f, t, out, [&](bool inverse, bool in_place) {
                planner::rader_options o = opt;
                o.inverse = inverse;
                o.in_place = in_place;
                return planner::rader(p, o);
            });
        }
    }
}

// Both forms: (a) with nested blocks of either form, and (b) at these M.
inline std::vector<planner::rader_options> rader_forms(const std::vector<std::uint64_t> &ms)
{
    std::vector<planner::rader_options> out;
    for (const planner::rader_form child : {planner::rader_form::a, planner::rader_form::b}) {
        planner::rader_options opt;
        opt.child = child;
        out.push_back(opt);
    }
    for (const std::uint64_t m : ms) {
        planner::rader_options opt;
        opt.form = planner::rader_form::b;
        opt.m = m;
        out.push_back(opt);
    }
    return out;
}

// bluestein() at each M, for each way its transforms can run there when `inners`.
inline void bluestein_plans(family f, std::uint64_t n, const std::vector<std::uint64_t> &ms,
                            bool inners, const sink &out)
{
    for (const std::uint64_t m : ms) {
        for (const planner::bluestein_inner inner :
             {planner::bluestein_inner::automatic, planner::bluestein_inner::stockham}) {
            if (inner == planner::bluestein_inner::stockham && (!inners || m < 2 || m > 64)) {
                continue; // what automatic does there, or no transform at all
            }
            planner::bluestein_options opt;
            opt.m = m;
            opt.inner = inner;
            in_modes(f, planner::bluestein_tree(n, opt), out, [&](bool inverse, bool in_place) {
                planner::bluestein_options o = opt;
                o.inverse = inverse;
                o.in_place = in_place;
                return planner::bluestein(n, o);
            });
        }
    }
}

// The smallest M, asked for as a planner does (0), and the power of two where it is another.
inline std::vector<std::uint64_t> ends_of(std::uint64_t lo)
{
    const std::vector<std::uint64_t> all = test::smooth_m(lo);
    return all.size() == 1 ? std::vector<std::uint64_t>{0}
                           : std::vector<std::uint64_t>{0, all.back()};
}

// What no family above runs beyond 64: a Bluestein block as a pass, and both adapters.
inline void composed_plans(std::uint64_t n, const sink &out)
{
    if (n != 4095) {
        return;
    }
    const auto chirp = [](std::uint64_t r) {
        const std::uint64_t m = test::smooth_m(2 * r - 1).front();
        return planner::bluestein_node(r, m, test::base(m), test::base(m));
    };
    lowered(composed, test::split_of({45, 91}, planner::split_order::dit, chirp), out);
    lowered(composed, planner::adapter_node(planner::adapter_kind::to_scratch, test::base(n)), out);
    lowered(composed, planner::adapter_node(planner::adapter_kind::in_place_by_copy, test::base(n)),
            out, modes::in_place_only);
}

// ---- What one N runs ----------------------------------------------------------------------------

struct part {
    family f;
    void (*run)(std::uint64_t n, const sink &out);
};

// The representatives of every N. The families of a part are the ones its requests name.
inline constexpr std::array<part, 7> kRepresentativeParts = {{
    {stockham, stockham_plans},
    {direct,
     [](std::uint64_t n, const sink &out) {
         if (n <= 64) {
             in_modes(direct, planner::direct_node(n), out, [&](bool inverse, bool in_place) {
                 return planner::direct(n, inverse, in_place);
             });
         }
     }},
    {split, split_plans},
    {gt, gt_plans},
    {rader,
     [](std::uint64_t n, const sink &out) {
         if (n > 2 && planner::is_prime(n)) {
             rader_plans(rader, n, rader_forms(ends_of(2 * n - 3)), out);
         }
     }},
    {bluestein,
     [](std::uint64_t n, const sink &out) {
         bluestein_plans(bluestein, n, ends_of(2 * n - 1), false, out);
     }},
    {composed, composed_plans},
}};

// Every ordered factorisation of n into fixed radices.
inline std::vector<std::vector<unsigned>> factorisations(std::uint64_t n)
{
    if (n == 1) {
        return {{}};
    }
    std::vector<std::vector<unsigned>> out;
    for (const unsigned r : {2u, 3u, 4u, 5u, 7u, 8u, 16u}) {
        if (n % r == 0) {
            for (std::vector<unsigned> rest : factorisations(n / r)) {
                rest.insert(rest.begin(), r);
                out.push_back(std::move(rest));
            }
        }
    }
    return out;
}

// Every plan stockham() writes: every radix order, DIT and DIF, every placement and odd-k ending,
// and the GENERIC variant of the twiddle-free pass, in both directions.
inline void every_stockham_plan(std::uint64_t n, const sink &out)
{
    if (n < 2 || !planner::is_smooth7(n)) {
        return;
    }
    for (const std::vector<unsigned> &order : factorisations(n)) {
        for (unsigned bits = 0; bits < 32; ++bits) {
            planner::stockham_options opt;
            opt.inverse = (bits & 1) != 0;
            opt.in_place = (bits & 2) != 0;
            opt.tw = (bits & 4) != 0 ? planner::twiddles::dif : planner::twiddles::dit;
            const bool copy = (bits & 8) != 0;
            opt.odd = copy ? planner::odd_last::copy : planner::odd_last::in_place;
            opt.generic_pass = (bits & 16) != 0;
            if (copy && (!opt.in_place || order.size() % 2 == 0)) {
                continue; // the same plan as without the copy ending
            }
            out({every_stockham,
                 planner::stockham_tree(n, order, order_of(opt.tw), opt.generic_pass), opt.inverse,
                 opt.in_place, [&] { return planner::stockham(n, order, opt); },
                 stockham_note(order, opt.tw, copy)});
        }
    }
}

// Every plan of each N <= 64 that an entry point writes, the direct DFT left to its representative,
// and the composer's enumeration without the trees that entry points name.
inline constexpr std::array<part, 5> kEveryPlanParts = {{
    {every_stockham, every_stockham_plan},
    {every_gt,
     [](std::uint64_t n, const sink &out) {
         for (const auto &[a, b] : coprime_splits(n)) {
             for (const planner::gt_variant v :
                  {planner::gt_variant::scratch, planner::gt_variant::direct,
                   planner::gt_variant::rotated}) {
                 good_thomas_plans(every_gt, a, b, v, out);
             }
         }
     }},
    {every_rader,
     [](std::uint64_t n, const sink &out) {
         if (n > 2 && planner::is_prime(n)) {
             rader_plans(every_rader, n, rader_forms(test::smooth_m(2 * n - 3)), out);
         }
     }},
    {every_bluestein,
     [](std::uint64_t n, const sink &out) {
         bluestein_plans(every_bluestein, n, test::smooth_m(2 * n - 1), true, out);
     }},
    {every_composed,
     [](std::uint64_t n, const sink &out) {
         for (const tree &t : n < 2 ? std::vector<tree>{} : test::enumeration(n)) {
             if (planner::named(t)) {
                 continue;
             }
             const bool by_copy = t.kind == planner::candidate::adapter &&
                                  t.adapter == planner::adapter_kind::in_place_by_copy;
             lowered(every_composed, t, out, by_copy ? modes::in_place_only : modes::all);
         }
     }},
}};

} // namespace fcp::exit_sweep
