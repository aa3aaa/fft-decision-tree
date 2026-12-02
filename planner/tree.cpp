// The plan-tree IR: building trees, the canonical text form and the accuracy depth L
// (fcp/planner/tree.hpp, which documents each).
#include "fcp/planner/tree.hpp"

#include "builder.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace fcp::planner {

namespace {

constexpr unsigned kMaxNesting = 256; // from_text and to_text: a node at most this deep
constexpr std::uint64_t kU64Max = std::numeric_limits<std::uint64_t>::max();
constexpr std::uint64_t kUnsignedMax = std::numeric_limits<unsigned>::max();

std::uint64_t times(std::uint64_t a, std::uint64_t b, const char *who)
{
    if (b != 0 && a > kU64Max / b) {
        throw std::invalid_argument(std::string("fcp::planner::") + who +
                                    ": the length passes 2^64 - 1");
    }
    return a * b;
}

bool is_convolution(candidate k)
{
    return k == candidate::rader_unpadded || k == candidate::rader_padded ||
           k == candidate::bluestein;
}

// ---- Printing --------------------------------------------------------------------------------

void print(const tree &t, std::string &out, unsigned depth)
{
    auto refuse = [&](const std::string &why) {
        throw std::invalid_argument("fcp::planner::to_text: " + why);
    };
    if (depth > kMaxNesting) {
        refuse("the tree is nested deeper than 256, which from_text refuses");
    }
    const std::string_view stray = stray_field(t);
    if (!stray.empty()) {
        refuse("a node sets " + std::string(stray) + ", a field its kind does not use");
    }
    const std::string n = std::to_string(t.n);
    switch (t.kind) {
    case candidate::codelet:
        out += "codelet " + n;
        break;
    case candidate::direct:
        out += "direct " + n;
        break;
    case candidate::cooley_tukey: {
        if (t.order != split_order::dit && t.order != split_order::dif) {
            refuse("split order " + std::to_string(static_cast<unsigned>(t.order)) +
                   " is out of range");
        }
        out += "stockham " + n + (t.order == split_order::dit ? " dit [" : " dif [");
        for (std::size_t i = 0; i < t.radices.size(); ++i) {
            out += (i == 0 ? "" : " ") + std::to_string(t.radices[i]);
        }
        out += "]";
        break;
    }
    case candidate::good_thomas:
        out += "gt " + n;
        switch (t.variant) {
        case gt_variant::scratch:
            out += " scratch";
            break;
        case gt_variant::direct:
            out += " direct";
            break;
        case gt_variant::rotated:
            out += " rotated";
            break;
        default:
            refuse("variant " + std::to_string(static_cast<unsigned>(t.variant)) +
                   " is out of range");
        }
        break;
    case candidate::rader_unpadded:
    case candidate::rader_padded:
    case candidate::bluestein:
        if (t.kind == candidate::bluestein) {
            out += "bluestein " + n;
        } else {
            out += "rader " + n + (t.kind == candidate::rader_unpadded ? " a" : " b");
        }
        out += " M=" + std::to_string(t.m);
        if (t.kernel_depth) {
            out += " K=" + std::to_string(*t.kernel_depth);
        }
        if (t.fuse) {
            out += " fuse";
        }
        break;
    case candidate::adapter:
        out += "adapter " + n;
        switch (t.adapter) {
        case adapter_kind::to_scratch:
            out += " to_scratch";
            break;
        case adapter_kind::in_place_by_copy:
            out += " in_place_by_copy";
            break;
        default:
            refuse("adapter kind " + std::to_string(static_cast<unsigned>(t.adapter)) +
                   " is out of range");
        }
        break;
    default:
        refuse("unknown kind " + std::to_string(static_cast<unsigned>(t.kind)));
    }
    for (const tree &c : t.children) {
        out += " (";
        print(c, out, depth + 1);
        out += ")";
    }
}

// ---- Parsing ---------------------------------------------------------------------------------

class parser {
  public:
    explicit parser(std::string_view s) : s_(s) {}

    tree parse()
    {
        tree t = node(0);
        if (pos_ != s_.size()) {
            fail("text after the tree");
        }
        return t;
    }

  private:
    std::string_view s_;
    std::size_t pos_ = 0;

    [[noreturn]] void fail(const std::string &why) const
    {
        throw std::invalid_argument("fcp::planner::from_text: " + why + " at offset " +
                                    std::to_string(pos_));
    }

    bool eat(std::string_view lit)
    {
        if (s_.substr(pos_, lit.size()) == lit) {
            pos_ += lit.size();
            return true;
        }
        return false;
    }

    void expect(std::string_view lit)
    {
        if (!eat(lit)) {
            fail("expected \"" + std::string(lit) + "\"");
        }
    }

    // A run of [a-z_], possibly empty.
    std::string_view word()
    {
        const std::size_t begin = pos_;
        while (pos_ < s_.size() && ((s_[pos_] >= 'a' && s_[pos_] <= 'z') || s_[pos_] == '_')) {
            ++pos_;
        }
        return s_.substr(begin, pos_ - begin);
    }

    std::uint64_t number(std::uint64_t max)
    {
        auto digit = [&](std::size_t i) { return i < s_.size() && s_[i] >= '0' && s_[i] <= '9'; };
        if (!digit(pos_)) {
            fail("expected a number");
        }
        if (s_[pos_] == '0' && digit(pos_ + 1)) {
            fail("a number with a leading zero");
        }
        std::uint64_t v = 0;
        while (digit(pos_)) {
            const auto d = static_cast<std::uint64_t>(s_[pos_] - '0');
            if (v > (max - d) / 10) {
                fail("a number above " + std::to_string(max));
            }
            v = v * 10 + d;
            ++pos_;
        }
        return v;
    }

    tree node(unsigned depth)
    {
        if (depth > kMaxNesting) {
            fail("nesting deeper than 256");
        }
        tree t;
        const std::string_view kind = word();
        if (kind == "codelet") {
            t.kind = candidate::codelet;
        } else if (kind == "direct") {
            t.kind = candidate::direct;
        } else if (kind == "stockham") {
            t.kind = candidate::cooley_tukey;
        } else if (kind == "gt") {
            t.kind = candidate::good_thomas;
        } else if (kind == "rader") {
            t.kind = candidate::rader_unpadded; // the form below decides
        } else if (kind == "bluestein") {
            t.kind = candidate::bluestein;
        } else if (kind == "adapter") {
            t.kind = candidate::adapter;
        } else {
            fail("unknown node kind \"" + std::string(kind) + "\"");
        }
        expect(" ");
        t.n = number(kU64Max);
        if (t.kind == candidate::cooley_tukey) {
            expect(" ");
            const std::string_view order = word();
            if (order == "dit") {
                t.order = split_order::dit;
            } else if (order == "dif") {
                t.order = split_order::dif;
            } else {
                fail("expected dit or dif");
            }
            expect(" [");
            if (!eat("]")) {
                do {
                    t.radices.push_back(static_cast<unsigned>(number(kUnsignedMax)));
                } while (eat(" "));
                expect("]");
            }
        } else if (t.kind == candidate::good_thomas) {
            expect(" ");
            const std::string_view v = word();
            if (v == "scratch") {
                t.variant = gt_variant::scratch;
            } else if (v == "direct") {
                t.variant = gt_variant::direct;
            } else if (v == "rotated") {
                t.variant = gt_variant::rotated;
            } else {
                fail("expected scratch, direct or rotated");
            }
        } else if (is_convolution(t.kind)) {
            if (t.kind != candidate::bluestein) {
                expect(" ");
                const std::string_view form = word();
                if (form == "b") {
                    t.kind = candidate::rader_padded;
                } else if (form != "a") {
                    fail("expected the form a or b");
                }
            }
            expect(" M=");
            t.m = number(kU64Max);
            if (eat(" K=")) {
                t.kernel_depth = static_cast<unsigned>(number(kUnsignedMax));
            }
            if (t.kind != candidate::bluestein && eat(" fuse")) {
                t.fuse = true;
            }
        } else if (t.kind == candidate::adapter) {
            expect(" ");
            const std::string_view a = word();
            if (a == "to_scratch") {
                t.adapter = adapter_kind::to_scratch;
            } else if (a == "in_place_by_copy") {
                t.adapter = adapter_kind::in_place_by_copy;
            } else {
                fail("expected to_scratch or in_place_by_copy");
            }
        }
        while (eat(" (")) {
            t.children.push_back(node(depth + 1));
            expect(")");
        }
        return t;
    }
};

// ---- The accuracy depth ----------------------------------------------------------------------

std::uint64_t ceil_log2(std::uint64_t n)
{
    std::uint64_t L = 0;
    while (L < 64 && (std::uint64_t{1} << L) < n) {
        ++L;
    }
    return L;
}

std::uint64_t plus(std::uint64_t a, std::uint64_t b)
{
    if (a > kUnsignedMax || b > kUnsignedMax - a) {
        throw std::invalid_argument("fcp::planner::accuracy_depth: L passes 2^32 - 1");
    }
    return a + b;
}

std::uint64_t depth_of(const tree &t);

// extra(node) of tree.hpp's rule.
std::uint64_t extra_of(const tree &t)
{
    auto refuse = [&](const std::string &why) {
        throw std::invalid_argument("fcp::planner::accuracy_depth: " + why);
    };
    if (t.n == 0) {
        refuse("a node has n = 0");
    }
    switch (t.kind) {
    case candidate::codelet:
    case candidate::direct:
        return 0;
    case candidate::cooley_tukey:
    case candidate::good_thomas: {
        std::uint64_t e = 0;
        for (const tree &c : t.children) {
            const std::uint64_t x = extra_of(c);
            e = x > e ? x : e;
        }
        return e;
    }
    case candidate::rader_unpadded:
    case candidate::rader_padded:
    case candidate::bluestein:
        if (t.children.size() != 2) {
            refuse("a convolution of length " + std::to_string(t.n) +
                   " does not have its two transforms");
        }
        if (!t.kernel_depth) {
            refuse("the convolution of length " + std::to_string(t.n) +
                   " has no recorded kernel depth K");
        }
        return plus(plus(depth_of(t.children[0]), *t.kernel_depth), depth_of(t.children[1]));
    case candidate::adapter:
        if (t.children.size() != 1) {
            refuse("an adapter of length " + std::to_string(t.n) + " does not have one child");
        }
        return extra_of(t.children[0]);
    default:
        refuse("unknown kind " + std::to_string(static_cast<unsigned>(t.kind)));
    }
    return 0; // not reached: refuse throws
}

std::uint64_t depth_of(const tree &t)
{
    return plus(ceil_log2(t.n), extra_of(t));
}

} // namespace

bool is_default_pass(const tree &t)
{
    return t.kind == candidate::codelet || (t.kind == candidate::direct && t.n <= kRadixMax &&
                                            !is_fixed_radix(static_cast<unsigned>(t.n)));
}

std::string_view stray_field(const tree &t)
{
    const candidate k = t.kind;
    if (!t.radices.empty() && k != candidate::cooley_tukey) {
        return "radices";
    }
    if (t.order != split_order::dit && k != candidate::cooley_tukey) {
        return "order";
    }
    if (t.variant != gt_variant::scratch && k != candidate::good_thomas) {
        return "variant";
    }
    if (t.m != 0 && !is_convolution(k)) {
        return "m";
    }
    if (t.kernel_depth && !is_convolution(k)) {
        return "kernel_depth";
    }
    if (t.fuse && k != candidate::rader_unpadded && k != candidate::rader_padded) {
        return "fuse";
    }
    if (t.adapter != adapter_kind::to_scratch && k != candidate::adapter) {
        return "adapter";
    }
    return {};
}

// ---- Building trees --------------------------------------------------------------------------

tree codelet_node(std::uint64_t r)
{
    tree t;
    t.kind = candidate::codelet;
    t.n = r;
    return t;
}

tree direct_node(std::uint64_t n)
{
    tree t;
    t.kind = candidate::direct;
    t.n = n;
    return t;
}

tree stockham_node(std::vector<unsigned> radices, split_order order, std::optional<tree> pass_child)
{
    tree t;
    t.kind = candidate::cooley_tukey;
    for (unsigned r : radices) {
        t.n = times(t.n, r, "stockham_node");
    }
    t.radices = std::move(radices);
    t.order = order;
    if (pass_child) {
        t.children.push_back(std::move(*pass_child));
    }
    return t;
}

tree stockham_passes_node(std::vector<unsigned> radices, split_order order,
                          std::vector<tree> per_pass)
{
    const std::size_t k = radices.size();
    if (per_pass.size() != k) {
        throw std::invalid_argument("fcp::planner::stockham_passes_node: " + std::to_string(k) +
                                    " radices and " + std::to_string(per_pass.size()) + " trees");
    }
    const std::size_t free_pass = order == split_order::dit ? 0 : k - 1;
    bool all = false; // a twiddled pass is not the default
    for (std::size_t i = 0; i < k; ++i) {
        all = all || (i != free_pass && !is_default_pass(per_pass[i]));
    }
    tree t = stockham_node(std::move(radices), order);
    if (all) {
        t.children = std::move(per_pass);
    } else if (k != 0 && !is_default_pass(per_pass[free_pass])) {
        t.children.push_back(std::move(per_pass[free_pass]));
    }
    return t;
}

tree gt_node(gt_variant variant, std::vector<tree> factors)
{
    tree t;
    t.kind = candidate::good_thomas;
    for (const tree &f : factors) {
        t.n = times(t.n, f.n, "gt_node");
    }
    t.variant = variant;
    t.children = std::move(factors);
    return t;
}

tree rader_a_node(std::uint64_t p, tree first, tree second, std::optional<unsigned> kernel_depth,
                  bool fuse)
{
    tree t = rader_b_node(p, p == 0 ? 0 : p - 1, std::move(first), std::move(second), kernel_depth,
                          fuse);
    t.kind = candidate::rader_unpadded;
    return t;
}

tree rader_b_node(std::uint64_t p, std::uint64_t m, tree first, tree second,
                  std::optional<unsigned> kernel_depth, bool fuse)
{
    tree t = bluestein_node(p, m, std::move(first), std::move(second), kernel_depth);
    t.kind = candidate::rader_padded;
    t.fuse = fuse;
    return t;
}

tree bluestein_node(std::uint64_t n, std::uint64_t m, tree first, tree second,
                    std::optional<unsigned> kernel_depth)
{
    tree t;
    t.kind = candidate::bluestein;
    t.n = n;
    t.m = m;
    t.kernel_depth = kernel_depth;
    t.children.push_back(std::move(first));
    t.children.push_back(std::move(second));
    return t;
}

tree adapter_node(adapter_kind kind, tree child)
{
    tree t;
    t.kind = candidate::adapter;
    t.n = child.n;
    t.adapter = kind;
    t.children.push_back(std::move(child));
    return t;
}

tree stockham_tree(std::uint64_t n, std::span<const unsigned> radices, split_order order,
                   bool generic_pass)
{
    std::uint64_t product = 1;
    for (unsigned r : radices) {
        product = times(product, r, "stockham_tree");
    }
    if (product != n) {
        throw std::invalid_argument("fcp::planner::stockham_tree: the radices multiply to " +
                                    std::to_string(product) + ", not " + std::to_string(n));
    }
    if (radices.empty()) {
        return direct_node(1); // stockham(1, {}): the identity, one COPY
    }
    if (radices.size() == 1) {
        const unsigned r = radices[0];
        return is_fixed_radix(r) && !generic_pass ? codelet_node(r) : direct_node(r);
    }
    // stockham() runs the twiddle-free pass GENERIC when its radix has no codelet, or when
    // generic_pass asks; only the second is a child, the first being the pass's default.
    const unsigned free_radix = order == split_order::dit ? radices.front() : radices.back();
    std::optional<tree> child;
    if (generic_pass && is_fixed_radix(free_radix)) {
        child = direct_node(free_radix);
    }
    return stockham_node(std::vector<unsigned>(radices.begin(), radices.end()), order,
                         std::move(child));
}

// ---- The text form and the depth -------------------------------------------------------------

std::string to_text(const tree &t)
{
    std::string out;
    print(t, out, 0);
    return out;
}

tree from_text(std::string_view text)
{
    return parser(text).parse();
}

unsigned accuracy_depth(const tree &t)
{
    return static_cast<unsigned>(depth_of(t));
}

} // namespace fcp::planner
