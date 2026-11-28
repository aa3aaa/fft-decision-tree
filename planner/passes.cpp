// The batched Stockham DIT pass and the pass sequence of one transform: the C++ form of
// dft_pass and _Lowerer.dft in tools/lowerings/lower_rader.py (docs/lowerings/rader.md section 6).
#include "passes.hpp"

#include "fcp/planner.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/numtheory.hpp"

#include <algorithm>
#include <functional>
#include <stdexcept>
#include <string>

namespace fcp::planner {

using namespace fcp::format;

namespace {

std::uint32_t u32(std::uint64_t v, const char *what)
{
    if (v > 0xFFFFFFFFu) {
        throw std::invalid_argument(std::string("fcp::planner::passes: ") + what + " passes 2^32");
    }
    return static_cast<std::uint32_t>(v);
}

// The (c, b, a) slots of rader.md section 6.2's table.
struct pass_slots {
    std::vector<std::uint32_t> counts;
    slot_spec src;
    slot_spec dst;
};

pass_slots slots_of(const pass_shape &s, const region &src, const region &dst)
{
    if (s.r < 2 || s.l < 1 || s.m < 1 || s.B < 1) {
        throw std::invalid_argument("fcp::planner::passes: a pass needs r >= 2 and l, m, B >= 1");
    }
    if (dst.table) {
        throw std::invalid_argument("fcp::planner::passes: a pass writes a real region");
    }
    if (src.table && src.off != 0) {
        throw std::invalid_argument(
            "fcp::planner::passes: a virtual region has no offset (INDEXED addresses start at 0)");
    }
    const std::uint64_t B = s.B;
    const std::uint64_t l = s.l;
    const std::uint64_t m = s.m;
    const std::uint32_t s_inner = u32(l * m * B, "l*m*B");
    const std::vector<std::uint32_t> s_strides{1, s.B, u32(l * B, "l*B")};
    const std::uint32_t d_inner = u32(l * B, "l*B");
    const std::vector<std::uint32_t> d_strides{1, s.B, u32(l * s.r * B, "l*r*B")};
    pass_slots out;
    out.counts = {s.B, s.l, s.m};
    out.src = src.table ? idx(src.buf, *src.table, 0, s_inner, s_strides)
                        : aff(src.buf, src.off, s_inner, s_strides);
    out.dst = aff(dst.buf, dst.off, d_inner, d_strides);
    return out;
}

} // namespace

std::vector<pass_step> dit_passes(std::uint64_t n)
{
    if (n == 0) {
        throw std::invalid_argument("fcp::planner::dit_passes: n must be >= 1");
    }
    std::vector<std::uint64_t> big;     // primes above 64
    std::vector<std::uint64_t> generic; // primes 11 to 61
    unsigned twos = 0;
    unsigned threes = 0;
    unsigned fives = 0;
    unsigned sevens = 0;
    for (std::uint64_t f : factor(n)) {
        if (f == 2) {
            ++twos;
        } else if (f == 3) {
            ++threes;
        } else if (f == 5) {
            ++fives;
        } else if (f == 7) {
            ++sevens;
        } else if (f <= kRadixMax) {
            generic.push_back(f);
        } else {
            big.push_back(f);
        }
    }
    std::vector<unsigned> fixed(twos / 4, 16u);
    if (twos % 4 != 0) {
        fixed.push_back(1u << (twos % 4));
    }
    fixed.insert(fixed.end(), sevens, 7u);
    fixed.insert(fixed.end(), fives, 5u);
    fixed.insert(fixed.end(), threes, 3u);
    std::sort(fixed.begin(), fixed.end(), std::greater<>());
    std::sort(big.begin(), big.end(), std::greater<>());
    std::sort(generic.begin(), generic.end(), std::greater<>());
    std::vector<pass_step> out;
    for (std::uint64_t q : big) {
        out.push_back({pass_kind::nested, u32(q, "a prime factor")});
    }
    for (std::uint64_t r : generic) {
        out.push_back({pass_kind::generic, static_cast<unsigned>(r)});
    }
    for (unsigned r : fixed) {
        out.push_back({pass_kind::fixed, r});
    }
    return out;
}

std::vector<std::complex<double>> pass_twiddles(std::uint32_t l, unsigned r, bool inverse)
{
    std::vector<std::complex<double>> out;
    out.reserve(std::uint64_t{l} * r);
    const std::uint64_t lr = std::uint64_t{l} * r;
    for (std::uint64_t b = 0; b < l; ++b) {
        for (std::uint64_t j = 0; j < r; ++j) {
            out.push_back(omega(lr, j * b, inverse));
        }
    }
    return out;
}

slot_spec twiddle_aux(std::uint8_t table, unsigned r)
{
    return aff(table, 0, 1, {0, r, 0});
}

slot_spec kernel_aux(std::uint8_t table, std::uint32_t m)
{
    return aff(table, 0, m, {0, 0, 1});
}

void codelet_pass(builder &b, const pass_shape &s, const region &src, const region &dst,
                  const std::optional<slot_spec> &twiddles)
{
    const pass_slots p = slots_of(s, src, dst);
    if (twiddles) {
        b.dft_tw(s.r, kDftTwIn, p.dst, p.src, p.counts, *twiddles);
    } else {
        b.dft(s.r, p.dst, p.src, p.counts);
    }
}

void generic_dft_pass(builder &b, const pass_shape &s, const region &src, const region &dst,
                      std::uint8_t roots)
{
    const pass_slots p = slots_of(s, src, dst);
    b.generic_dft(s.r, p.dst, p.src, roots, p.counts);
}

void pass_twiddle_cmul(builder &b, const pass_shape &s, const region &x, std::uint8_t tw)
{
    if (x.table) {
        throw std::invalid_argument(
            "fcp::planner::pass_twiddle_cmul: the twiddles go in place on a real region");
    }
    const std::uint64_t B = s.B;
    const std::uint64_t l = s.l;
    const std::uint64_t m = s.m;
    const slot_spec cell =
        aff(x.buf, x.off, 0, {1, s.B, u32(l * B, "l*B"), u32(l * m * B, "l*m*B")});
    b.cmul(cell, cell, aff(tw, 0, 0, {0, s.r, 0, 1}), {s.B, s.l, s.m, s.r});
}

void batched_dft(builder &b, std::uint64_t n64, std::uint32_t B, const region &src,
                 const region &dst, const pass_hooks &hooks, std::optional<std::uint8_t> kernel)
{
    if (n64 < 2) {
        throw std::invalid_argument("fcp::planner::batched_dft: n must be >= 2");
    }
    const std::uint32_t n = u32(n64, "n");
    auto need = [](const auto &hook, const char *name) {
        if (!hook) {
            throw std::invalid_argument(std::string("fcp::planner::batched_dft: no ") + name +
                                        " hook");
        }
    };
    if (n <= kRadixMax) {
        // One op: rader.md section 6.1.
        if (kernel) {
            throw std::invalid_argument(
                "fcp::planner::batched_dft: a kernel folds into pass 1 of a transform above 64");
        }
        if (is_fixed_radix(n)) {
            codelet_pass(b, {n, 1, 1, B}, src, dst);
        } else {
            need(hooks.roots, "roots");
            generic_dft_pass(b, {n, 1, 1, B}, src, dst, hooks.roots(n));
        }
        return;
    }
    const std::vector<pass_step> passes = dit_passes(n);
    if (passes.size() == 1) {
        throw std::invalid_argument("fcp::planner::batched_dft: " + std::to_string(n) +
                                    " is a prime above 64, a block of its own");
    }
    if (kernel && passes.front().kind != pass_kind::fixed) {
        throw std::invalid_argument(
            "fcp::planner::batched_dft: a kernel folds only into a fixed-radix pass 1");
    }
    region cur = src;
    std::uint32_t l = 1;
    for (std::size_t i = 0; i < passes.size(); ++i) {
        const pass_step &step = passes[i];
        const std::uint32_t m = n / (l * step.r);
        region out = dst;
        if (i + 1 < passes.size()) {
            need(hooks.intermediate, "intermediate");
            out = hooks.intermediate(cur);
            if (out.table) {
                throw std::logic_error(
                    "fcp::planner::batched_dft: an intermediate region must be real");
            }
        }
        const pass_shape shape{step.r, l, m, B};
        switch (step.kind) {
        case pass_kind::nested: {
            // rader.md section 6.3: only pass 1 (l = 1, no twiddles) can be a nested block, and
            // its scatter writes the whole of its output buffer from element 0.
            if (l != 1) {
                throw unlowerable(v1_limit::scope,
                                  "fcp::planner::batched_dft: " + std::to_string(n) +
                                      " has two prime factors above 64; only pass 1 can be a "
                                      "nested block");
            }
            if (!hooks.nested) {
                throw unlowerable(v1_limit::scope,
                                  "fcp::planner::batched_dft: " + std::to_string(n) +
                                      " needs a nested block for its prime "
                                      "factor " +
                                      std::to_string(step.r));
            }
            if (out.off != 0) {
                throw std::logic_error("fcp::planner::batched_dft: a nested block writes its "
                                       "output buffer from element 0");
            }
            nested_pass np;
            np.q = step.r;
            np.B = B;
            np.m = m;
            np.src = cur;
            np.dst = out;
            hooks.nested(np);
            break;
        }
        case pass_kind::generic: {
            if (l > 1) {
                // The GENERIC DFT takes no TW flag: its twiddles are a CMUL in place on its input,
                // which the pass before wrote whole.
                need(hooks.twiddles, "twiddles");
                const std::uint8_t tw = hooks.twiddles(l, step.r);
                pass_twiddle_cmul(b, shape, cur, tw);
            }
            need(hooks.roots, "roots");
            generic_dft_pass(b, shape, cur, out, hooks.roots(step.r));
            break;
        }
        case pass_kind::fixed: {
            std::optional<slot_spec> aux;
            if (l > 1) {
                need(hooks.twiddles, "twiddles");
                aux = twiddle_aux(hooks.twiddles(l, step.r), step.r);
            } else if (kernel) {
                aux = kernel_aux(*kernel, m);
            }
            codelet_pass(b, shape, cur, out, aux);
            break;
        }
        }
        cur = out;
        l *= step.r;
    }
}

} // namespace fcp::planner
