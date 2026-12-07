// The machine loops of Stage A (docs/stage-a.md, Machine loops): clock, FP, load/store and the
// pointer chase. Plain C++ loops; an empty asm statement keeps each step's value in a register,
// so the compiler neither folds a chain nor drops a store, and a memory clobber keeps the passes
// of the load/store loops apart.
#include "micro.hpp"
#include "plan_instance.hpp"
#include "rng.hpp"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::bench::micro {

namespace {

#if defined(__aarch64__)
#define FCP_KEEP_F(x) asm volatile("" : "+w"(x))
#elif defined(__x86_64__)
#define FCP_KEEP_F(x) asm volatile("" : "+x"(x))
#else
#define FCP_KEEP_F(x) asm volatile("" : "+m"(x))
#endif
#define FCP_KEEP_I(x) asm volatile("" : "+r"(x))
#define FCP_CLOBBER() asm volatile("" ::: "memory")

constexpr std::size_t kLsDoubles = 2048; // 16 KiB
constexpr int kLsPasses = 16;

struct loop_ctx {
    void *pools[2] = {};
    std::uint64_t slots[2] = {};
    double *a = nullptr, *b = nullptr;
    unsigned char *nodes = nullptr;
    std::uint64_t count = 0; // chase: nodes
    std::uint64_t calls = 0;
    volatile std::uint64_t sink_i = 0;
    volatile double sink_f = 0;
};

void free_ctx(loop_ctx *c)
{
    for (void *p : c->pools) {
        std::free(p);
    }
    delete c;
}

// bytes at a 128 B-aligned offset drawn from rng, in a fresh allocation kept in pool, as
// plan_instance.cpp places its buffers; slot is the offset in 128 B units.
unsigned char *place(void *&pool, std::uint64_t &slot, std::uint64_t bytes, ref::SplitMix64 &rng)
{
    slot = rng.below(kOffsetSlots);
    const std::uint64_t off = 128 * slot;
    const std::uint64_t total = (off + bytes + 127) / 128 * 128;
    pool = std::aligned_alloc(128, static_cast<std::size_t>(total));
    if (pool == nullptr) {
        throw std::bad_alloc();
    }
    std::memset(pool, 0, static_cast<std::size_t>(total));
    return static_cast<unsigned char *>(pool) + off;
}

void run_add(void *p)
{
    auto *c = static_cast<loop_ctx *>(p);
    std::uint64_t x = c->calls++;
    for (int i = 0; i < 65536; ++i) {
        x += 1;
        FCP_KEEP_I(x);
    }
    c->sink_i = x;
}

void run_add_lat(void *p)
{
    auto *c = static_cast<loop_ctx *>(p);
    double x = static_cast<double>(c->calls++ & 7);
    for (int i = 0; i < 16384; ++i) {
        x = x + 1e-9;
        FCP_KEEP_F(x);
    }
    c->sink_f = x;
}

void run_fma_lat(void *p)
{
    auto *c = static_cast<loop_ctx *>(p);
    double x = 1.0 + static_cast<double>(c->calls++ & 7);
    double k = 0.999999, d = 1e-9;
    FCP_KEEP_F(k);
    FCP_KEEP_F(d);
    for (int i = 0; i < 16384; ++i) {
        x = std::fma(x, k, d);
        FCP_KEEP_F(x);
    }
    c->sink_f = x;
}

void run_fma_tput(void *p)
{
    auto *c = static_cast<loop_ctx *>(p);
    double k = 0.999999, d = 1e-9;
    FCP_KEEP_F(k);
    FCP_KEEP_F(d);
    double x[16];
    for (int j = 0; j < 16; ++j) {
        x[j] = 1.0 + j + static_cast<double>(c->calls & 7);
    }
    ++c->calls;
    for (int i = 0; i < 4096; ++i) {
#pragma clang loop unroll(full)
        for (int j = 0; j < 16; ++j) {
            x[j] = std::fma(x[j], k, d);
            FCP_KEEP_F(x[j]);
        }
    }
    double s = 0;
    for (double v : x) {
        s += v;
    }
    c->sink_f = s;
}

void run_load(void *p)
{
    auto *c = static_cast<loop_ctx *>(p);
    const double *a = c->a;
    double s[8] = {};
    for (int pass = 0; pass < kLsPasses; ++pass) {
        for (std::size_t i = 0; i < kLsDoubles; i += 8) {
            for (std::size_t k = 0; k < 8; ++k) {
                s[k] += a[i + k];
            }
        }
        FCP_CLOBBER();
    }
    c->sink_f = s[0] + s[1] + s[2] + s[3] + s[4] + s[5] + s[6] + s[7];
}

void run_store(void *p)
{
    auto *c = static_cast<loop_ctx *>(p);
    double *a = c->a;
    const double v = static_cast<double>(c->calls++ & 7);
    for (int pass = 0; pass < kLsPasses; ++pass) {
        const double w = v + pass;
        for (std::size_t i = 0; i < kLsDoubles; ++i) {
            a[i] = w;
        }
        FCP_CLOBBER();
    }
}

void run_copy(void *p)
{
    auto *c = static_cast<loop_ctx *>(p);
    const double *a = c->a;
    double *b = c->b;
    for (int pass = 0; pass < kLsPasses; ++pass) {
        for (std::size_t i = 0; i < kLsDoubles; ++i) {
            b[i] = a[i];
        }
        FCP_CLOBBER();
    }
}

void run_chase(void *p)
{
    auto *c = static_cast<loop_ctx *>(p);
    const void *q = c->nodes;
    for (std::uint64_t i = 0; i < c->count; ++i) {
        q = *static_cast<const void *const *>(q);
    }
    c->sink_i = reinterpret_cast<std::uintptr_t>(q);
}

} // namespace

factory loop_factory(const case_spec &c)
{
    if (c.is_plan()) {
        throw std::logic_error("micro: loop_factory needs a machine loop, not " + c.id);
    }
    void (*run)(void *) = nullptr;
    int arrays = 0; // ls: one or two 16 KiB arrays
    if (c.id == "clock.add") {
        run = run_add;
    } else if (c.id == "fp.add_lat") {
        run = run_add_lat;
    } else if (c.id == "fp.fma_lat") {
        run = run_fma_lat;
    } else if (c.id == "fp.fma_tput") {
        run = run_fma_tput;
    } else if (c.id == "ls.load") {
        run = run_load;
        arrays = 1;
    } else if (c.id == "ls.store") {
        run = run_store;
        arrays = 1;
    } else if (c.id == "ls.copy") {
        run = run_copy;
        arrays = 2;
    } else if (c.suite == "chase") {
        run = run_chase;
    } else {
        throw std::logic_error("micro: no machine loop " + c.id);
    }
    const bool chase = c.suite == "chase";
    const std::uint64_t nodes = c.count;
    return [run, arrays, chase, nodes](ref::SplitMix64 &rng) {
        auto *ctx = new loop_ctx;
        std::vector<alloc_record> allocs;
        try {
            if (chase) {
                ctx->count = nodes;
                ctx->nodes = place(ctx->pools[0], ctx->slots[0], nodes * kChaseNodeBytes, rng);
                const std::vector<std::uint32_t> next = chase_cycle(nodes);
                for (std::uint64_t i = 0; i < nodes; ++i) {
                    void *to = ctx->nodes + std::uint64_t{next[i]} * kChaseNodeBytes;
                    std::memcpy(ctx->nodes + i * kChaseNodeBytes, &to, sizeof to);
                }
                allocs.push_back({"nodes", ctx->pools[0], static_cast<int>(ctx->slots[0])});
            }
            static const char *const kNames[2] = {"a", "b"};
            for (int k = 0; k < arrays; ++k) {
                unsigned char *mem =
                    place(ctx->pools[k], ctx->slots[k], kLsDoubles * sizeof(double), rng);
                double *d = reinterpret_cast<double *>(mem);
                for (std::size_t i = 0; i < kLsDoubles; ++i) {
                    d[i] = 1.0 + static_cast<double>(i & 15);
                }
                (k == 0 ? ctx->a : ctx->b) = d;
                allocs.push_back({kNames[k], ctx->pools[k], static_cast<int>(ctx->slots[k])});
            }
        } catch (...) {
            free_ctx(ctx);
            throw;
        }
        instance inst;
        inst.run = run;
        inst.ctx = ctx;
        inst.release = [ctx] { free_ctx(ctx); };
        inst.layout = allocs.empty() ? std::string() : layout_text(allocs);
        return inst;
    };
}

} // namespace fcp::bench::micro
