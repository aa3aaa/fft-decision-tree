#include "plan_instance.hpp"

#include "fcp/fcp.h"
#include "rng.hpp"

#include <cstdlib>
#include <stdexcept>
#include <string>

namespace fcp::bench {

namespace {

constexpr std::uint64_t kInputSeed = 0x464350494E505554ULL; // 'FCPINPUT'

struct plan_ctx {
    void *arena = nullptr;
    const fcp_plan *plan = nullptr;
    std::uint64_t n = 0;
    std::uint64_t w = 0;
    void *pools[6] = {};
    double *in_re = nullptr, *in_im = nullptr, *out_re = nullptr, *out_im = nullptr;
    double *w_re = nullptr, *w_im = nullptr;
};

void free_ctx(plan_ctx *c)
{
    for (void *p : c->pools) {
        std::free(p);
    }
    std::free(c->arena);
    delete c;
}

// elems doubles at a 128 B-aligned offset drawn from rng, in a fresh allocation kept in pool.
double *place(void *&pool, std::uint64_t elems, ref::SplitMix64 &rng)
{
    const std::uint64_t off = 128 * rng.below(kOffsetSlots);
    const std::uint64_t bytes = (off + 8 * elems + 127) / 128 * 128;
    pool = std::aligned_alloc(128, static_cast<std::size_t>(bytes));
    if (pool == nullptr) {
        throw std::bad_alloc();
    }
    return reinterpret_cast<double *>(static_cast<char *>(pool) + off);
}

void run_plan(void *ctx)
{
    const auto *c = static_cast<const plan_ctx *>(ctx);
    const fcp_status s = fcp_execute(c->plan, c->n, c->in_re, c->in_im, c->out_re, c->out_im, c->w,
                                     c->w_re, c->w_im);
    if (s != FCP_OK) {
        std::abort();
    }
}

} // namespace

std::string layout_text(const std::vector<alloc_record> &)
{
    return {};
}

factory plan_factory(std::shared_ptr<const std::vector<std::uint8_t>> blob)
{
    return [blob](ref::SplitMix64 &rng) {
        auto *c = new plan_ctx;
        try {
            const std::uint64_t size = fcp_arena_size(blob->size());
            c->arena = size != 0
                           ? std::aligned_alloc(FCP_ARENA_ALIGN, static_cast<std::size_t>(size))
                           : nullptr;
            if (c->arena == nullptr) {
                throw std::runtime_error("plan_factory: no arena for this blob");
            }
            const fcp_status s = fcp_load(blob->size(), blob->data(), size, c->arena, &c->plan);
            if (s != FCP_OK) {
                throw std::runtime_error(std::string("plan_factory: fcp_load: ") +
                                         fcp_status_name(s));
            }
            c->n = fcp_plan_n(c->plan);
            c->w = fcp_plan_work_elems(c->plan);
            c->in_re = place(c->pools[0], c->n, rng);
            c->in_im = place(c->pools[1], c->n, rng);
            c->out_re = place(c->pools[2], c->n, rng);
            c->out_im = place(c->pools[3], c->n, rng);
            if (c->w != 0) {
                c->w_re = place(c->pools[4], c->w, rng);
                c->w_im = place(c->pools[5], c->w, rng);
            }
            if ((fcp_plan_flags(c->plan) & FCP_PLAN_IN_PLACE) != 0) {
                c->in_re = c->out_re;
                c->in_im = c->out_im;
            }
            ref::SplitMix64 in(kInputSeed ^ c->n);
            for (std::uint64_t j = 0; j < c->n; ++j) {
                c->in_re[j] = ref::uniform_pm1(in.next());
                c->in_im[j] = ref::uniform_pm1(in.next());
            }
        } catch (...) {
            free_ctx(c);
            throw;
        }
        instance inst;
        inst.run = run_plan;
        inst.ctx = c;
        inst.release = [c] { free_ctx(c); };
        return inst;
    };
}

} // namespace fcp::bench
