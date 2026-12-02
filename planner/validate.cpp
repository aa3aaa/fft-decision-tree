// The IR validator (fcp/planner/validate.hpp, which documents each check).
#include "fcp/planner/validate.hpp"

#include "builder.hpp"
#include "fcp/planner/numtheory.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <string>
#include <string_view>
#include <vector>

namespace fcp::planner {

using namespace fcp::format;

namespace {

constexpr std::uint64_t kLengthMax = std::numeric_limits<std::uint32_t>::max();

std::string str(std::uint64_t v)
{
    return std::to_string(v);
}

// A node's name in a message: its kind's word in the text form and its n.
std::string name_of(const tree &t)
{
    switch (t.kind) {
    case candidate::codelet:
        return "codelet " + str(t.n);
    case candidate::direct:
        return "direct " + str(t.n);
    case candidate::cooley_tukey:
        return "stockham " + str(t.n);
    case candidate::good_thomas:
        return "gt " + str(t.n);
    case candidate::rader_unpadded:
        return "rader " + str(t.n) + " a";
    case candidate::rader_padded:
        return "rader " + str(t.n) + " b";
    case candidate::bluestein:
        return "bluestein " + str(t.n);
    case candidate::adapter:
        return "adapter " + str(t.n);
    }
    return "a node of length " + str(t.n);
}

bool fixed(std::uint64_t r)
{
    return r <= kRadixMax && is_fixed_radix(static_cast<unsigned>(r));
}

// M's allowed set (docs/plan.md section 3): the 7-smooth lengths in [lo, next power of two].
bool smooth_in_range(std::uint64_t m, std::uint64_t lo)
{
    const std::uint64_t hi = next_pow2(lo);
    const std::vector<std::uint64_t> allowed = smooth7_in(lo, hi);
    return std::binary_search(allowed.begin(), allowed.end(), m);
}

// The children of a cooley_tukey node with more than one: one per pass, in pass order, and only
// when a twiddled pass is not the default (tree.hpp).
template <class Bad> void check_pass_children(const tree &t, std::size_t free_pass, const Bad &bad)
{
    const std::size_t k = t.radices.size();
    const std::string rule = "a split has at most one child, the twiddle-free pass's, or one per "
                             "pass, in pass order";
    if (t.children.size() != k) {
        bad(rule + ": " + str(t.children.size()) + " children for " + str(k) + " passes");
    }
    bool twiddled = false; // a twiddled pass is not the default
    for (std::size_t i = 0; i < k; ++i) {
        const tree &c = t.children[i];
        if (c.n != t.radices[i]) {
            bad(rule + ": child " + str(i + 1) + " has n = " + str(c.n) + ", but pass " +
                str(i + 1) + " has radix " + str(t.radices[i]));
        }
        twiddled = twiddled || (i != free_pass && !is_default_pass(c));
    }
    if (!twiddled) {
        bad(rule + ", and every twiddled pass is the default here: such a split writes only the "
                   "twiddle-free pass's child, if that is not the default");
    }
}

void check_node(const tree &t)
{
    const std::string name = name_of(t);
    auto bad = [&](const std::string &why) {
        throw ir_violation("fcp::planner::validate_tree: " + name + ": " + why);
    };
    const auto kind = static_cast<unsigned>(t.kind);
    if (kind < 1 || kind > 8) {
        bad("unknown kind " + str(kind));
    }
    const std::string_view stray = stray_field(t);
    if (!stray.empty()) {
        bad("field " + std::string(stray) + " is set, but it is not used by this kind");
    }
    if (t.n == 0) {
        bad("n = 0, and a transform has length at least 1");
    }
    if (t.n > kLengthMax || t.m > kLengthMax) {
        bad("a length above 2^32 - 1, which no length field of format v1 holds");
    }
    const std::size_t nc = t.children.size();

    switch (t.kind) {
    case candidate::codelet:
        if (!fixed(t.n)) {
            bad("a codelet has length 2, 3, 4, 5, 7, 8 or 16");
        }
        if (nc != 0) {
            bad("a leaf has no children");
        }
        break;
    case candidate::direct:
        if (t.n > kRadixMax) {
            bad("a direct DFT has length at most 64");
        }
        if (nc != 0) {
            bad("a leaf has no children");
        }
        break;
    case candidate::cooley_tukey: {
        if (t.order != split_order::dit && t.order != split_order::dif) {
            bad("split order " + str(static_cast<unsigned>(t.order)) + " is out of range");
        }
        const std::size_t k = t.radices.size();
        if (k < 2) {
            bad("a split needs at least two radices");
        }
        const std::size_t free_pass = t.order == split_order::dit ? 0 : k - 1;
        std::uint64_t product = 1;
        for (std::size_t i = 0; i < k; ++i) {
            const unsigned r = t.radices[i];
            const std::string pass = "radix " + str(r) + " on pass " + str(i + 1);
            if (r < 2) {
                bad(pass + " is below 2");
            }
            if (i != free_pass && r > kRadixMax && nc != k) {
                bad(pass + " is above 64, so that pass needs a child, and a split with one "
                           "child gives it to the twiddle-free pass");
            }
            product = product > kLengthMax ? product : product * r; // stays below 2^64
        }
        if (product != t.n) {
            bad("the radices multiply to " +
                (product > kLengthMax ? std::string("more than 2^32 - 1") : str(product)) +
                ", not n");
        }
        if (nc > 1) {
            check_pass_children(t, free_pass, bad);
            break;
        }
        const unsigned rf = t.radices[free_pass];
        const std::string where = "the twiddle-free pass (pass " + str(free_pass + 1) + ")";
        if (nc == 0) {
            if (rf > kRadixMax) {
                bad(where + " has radix " + str(rf) +
                    ", above 64, so it needs a child (a nested block)");
            }
            break;
        }
        const tree &c = t.children[0];
        if (c.n != rf) {
            bad("the child has n = " + str(c.n) + ", but " + where + " has radix " + str(rf));
        }
        if (c.kind == candidate::codelet) {
            bad("a codelet child is the pass's default: the pass takes no child");
        }
        if (c.kind == candidate::direct && !fixed(rf)) {
            bad("a direct child is the pass's default for radix " + str(rf) +
                ", which has no codelet: the pass takes no child");
        }
        break;
    }
    case candidate::good_thomas: {
        if (t.variant != gt_variant::scratch && t.variant != gt_variant::direct &&
            t.variant != gt_variant::rotated) {
            bad("variant " + str(static_cast<unsigned>(t.variant)) + " is out of range");
        }
        if (nc < 2) {
            bad("a coprime split needs at least two factors");
        }
        std::uint64_t product = 1;
        for (const tree &c : t.children) {
            if (c.n < 2) {
                bad("factor " + str(c.n) + " is below 2");
            }
            product = (product > kLengthMax || c.n > kLengthMax) ? kLengthMax + 1 : product * c.n;
        }
        if (product != t.n) {
            bad("the factors multiply to " +
                (product > kLengthMax ? std::string("more than 2^32 - 1") : str(product)) +
                ", not n");
        }
        for (std::size_t i = 0; i < nc; ++i) {
            for (std::size_t j = i + 1; j < nc; ++j) {
                if (std::gcd(t.children[i].n, t.children[j].n) != 1) {
                    bad("factors " + str(t.children[i].n) + " and " + str(t.children[j].n) +
                        " are not coprime");
                }
            }
        }
        break;
    }
    case candidate::rader_unpadded:
    case candidate::rader_padded:
    case candidate::bluestein: {
        if (t.kind == candidate::bluestein) {
            const std::uint64_t lo = 2 * t.n - 1;
            if (!smooth_in_range(t.m, lo)) {
                bad("M = " + str(t.m) + " is not a 7-smooth length in [" + str(lo) + ", " +
                    str(next_pow2(lo)) + "]");
            }
        } else {
            if (t.n < 3 || !is_prime(t.n)) {
                bad("p = " + str(t.n) + " is not an odd prime");
            }
            if (t.kind == candidate::rader_unpadded && t.m != t.n - 1) {
                bad("M = " + str(t.m) + ", but form (a) has M = p - 1 = " + str(t.n - 1));
            }
            const std::uint64_t lo = 2 * t.n - 3;
            if (t.kind == candidate::rader_padded && !smooth_in_range(t.m, lo)) {
                bad("M = " + str(t.m) + " is not a 7-smooth length in [" + str(lo) + ", " +
                    str(next_pow2(lo)) + "]");
            }
        }
        if (nc != 2) {
            bad("a convolution has exactly two children, its two transforms of length M");
        }
        for (const tree &c : t.children) {
            if (c.n != t.m) {
                bad("a transform of length " + str(c.n) + ", not M = " + str(t.m));
            }
        }
        if (t.fuse) {
            // Pass 1 is its codelet, written out or not. One child alone is pass 1's, under DIT.
            const tree &second = t.children[1];
            const bool foldable =
                second.kind == candidate::cooley_tukey && second.order == split_order::dit &&
                !second.radices.empty() && fixed(second.radices[0]) &&
                (second.children.empty() || second.children[0].kind == candidate::codelet);
            if (!foldable) {
                bad("fuse folds the kernel into the second transform's pass 1 (TW_IN), so that "
                    "transform must be a DIT split whose pass 1 is a fixed radix without a child "
                    "of its own");
            }
        }
        break;
    }
    case candidate::adapter:
        if (t.adapter != adapter_kind::to_scratch && t.adapter != adapter_kind::in_place_by_copy) {
            bad("adapter kind " + str(static_cast<unsigned>(t.adapter)) + " is out of range");
        }
        if (nc != 1) {
            bad("an adapter has exactly one child");
        }
        if (t.children[0].n != t.n) {
            bad("the child has n = " + str(t.children[0].n) + ", not " + str(t.n));
        }
        break;
    }
    for (const tree &c : t.children) {
        check_node(c);
    }
}

} // namespace

bool is_staged(const format::op &o)
{
    return o.opcode == kOpDft && ((o.op_flags & kDftGeneric) != 0 || o.dst.kind == kSlotIndexed ||
                                  o.src.kind == kSlotIndexed);
}

bool has_unit_stream(const format::op &o)
{
    if (o.ndims == 0 || is_staged(o)) {
        return true;
    }
    const bool src_unit = o.src.kind != kSlotNone && o.src.strides[0] == 1;
    const bool dst_unit = o.dst.kind != kSlotNone && o.dst.strides[0] == 1;
    return src_unit || dst_unit;
}

void check_unit_streams(const format::plan &p)
{
    for (std::size_t i = 0; i < p.ops.size(); ++i) {
        if (!has_unit_stream(p.ops[i])) {
            throw ir_violation("fcp::planner: op " + str(i) +
                               " has no unit stride along its innermost loop, and the executor "
                               "does not stage it");
        }
    }
}

void validate_tree(const tree &t)
{
    check_node(t);
}

void validate(const tree &t, const format::plan &p, bool inverse, bool in_place)
{
    validate_tree(t);
    auto bad = [](const std::string &why) { throw ir_violation("fcp::planner::validate: " + why); };
    if (p.n != t.n) {
        bad("the plan's header has n = " + str(p.n) + ", but the tree has n = " + str(t.n));
    }
    const std::uint32_t want = (inverse ? kFlagInverse : 0u) | (in_place ? kFlagInPlace : 0u);
    if (p.flags != want) {
        bad("the plan's header has flags " + str(p.flags) + ", but the request is " + str(want) +
            " (INVERSE " + (inverse ? "set" : "clear") + ", IN_PLACE " +
            (in_place ? "set" : "clear") + ")");
    }
    if (t.kind == candidate::adapter && t.adapter == adapter_kind::in_place_by_copy && !in_place) {
        bad("an in_place_by_copy adapter at the root is for an IN_PLACE plan, and the request is "
            "out of place");
    }
    check_unit_streams(p);
}

} // namespace fcp::planner
