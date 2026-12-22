#include "bounds.hpp"

#include "plan_instance.hpp"

#include <cstdlib>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

namespace fcp::bench::bounds {

namespace {

// One build of the core. The timed calls below are templates over it, so each is a direct call.
struct core_api {
    decltype(&fcp_arena_size) arena_size;
    decltype(&fcp_load) load;
    decltype(&fcp_plan_n) plan_n;
    decltype(&fcp_plan_flags) plan_flags;
    decltype(&fcp_plan_work_elems) plan_work_elems;
    decltype(&fcp_execute) execute;
};
constexpr core_api kPlain{&fcp_arena_size,      &fcp_load,   &fcp_plan_n, &fcp_plan_flags,
                          &fcp_plan_work_elems, &fcp_execute};
constexpr core_api kChecked{&fcp_checked_arena_size,      &fcp_checked_load,
                            &fcp_checked_plan_n,          &fcp_checked_plan_flags,
                            &fcp_checked_plan_work_elems, &fcp_checked_execute};

struct ctx {
    std::shared_ptr<const std::vector<std::uint8_t>> blob;
    std::uint64_t arena_size = 0;
    void *arena = nullptr;
    const fcp_plan *plan = nullptr;
    std::uint64_t n = 0, w = 0;
    std::array<void *, 6> pools{}; // in_re, in_im, out_re, out_im, and w_re, w_im if there is work
    std::array<double *, 6> at{};

    ctx() = default;
    ctx(const ctx &) = delete;
    ctx &operator=(const ctx &) = delete;
    ~ctx()
    {
        for (void *p : pools) {
            std::free(p);
        }
        std::free(arena);
    }
};

template <const core_api &A> void run_once(void *p)
{
    const auto &c = *static_cast<const ctx *>(p);
    if (A.execute(c.plan, c.n, c.at[0], c.at[1], c.at[2], c.at[3], c.w, c.at[4], c.at[5]) !=
        FCP_OK) {
        std::abort();
    }
}

template <const core_api &A> void load_once(void *p)
{
    auto &c = *static_cast<ctx *>(p);
    if (A.load(c.blob->size(), c.blob->data(), c.arena_size, c.arena, &c.plan) != FCP_OK) {
        std::abort();
    }
}

template <const core_api &A>
instance make(const std::shared_ptr<const std::vector<std::uint8_t>> &blob, bool loads,
              ref::SplitMix64 &rng)
{
    auto c = std::make_shared<ctx>();
    c->blob = blob;
    c->arena_size = A.arena_size(blob->size());
    c->arena = c->arena_size != 0
                   ? std::aligned_alloc(FCP_ARENA_ALIGN, static_cast<std::size_t>(c->arena_size))
                   : nullptr;
    if (c->arena == nullptr) {
        throw std::runtime_error("bounds: no arena for this blob");
    }
    const fcp_status s = A.load(blob->size(), blob->data(), c->arena_size, c->arena, &c->plan);
    if (s != FCP_OK) {
        throw std::runtime_error(std::string("bounds: the load: ") + fcp_status_name(s));
    }
    std::vector<alloc_record> allocs{{"arena", c->arena, -1}};
    if (loads) {
        allocs.push_back({"blob", blob->data(), -1});
    } else {
        if ((A.plan_flags(c->plan) & FCP_PLAN_IN_PLACE) != 0) {
            throw std::runtime_error("bounds: an in-place plan");
        }
        c->n = A.plan_n(c->plan);
        c->w = A.plan_work_elems(c->plan);
        static constexpr std::array<const char *, 6> kNames{"in_re",  "in_im", "out_re",
                                                            "out_im", "w_re",  "w_im"};
        for (std::size_t i = 0; i < (c->w != 0 ? 6u : 4u); ++i) {
            std::uint64_t slot = 0;
            c->at[i] = place_buffer(c->pools[i], slot, i < 4 ? c->n : c->w, rng);
            allocs.push_back({kNames[i], c->pools[i], static_cast<int>(slot)});
        }
        fill_input(c->n, c->at[0], c->at[1]);
    }
    instance inst;
    inst.run = loads ? load_once<A> : run_once<A>;
    inst.ctx = c.get();
    inst.release = [c]() mutable { c.reset(); };
    inst.layout = layout_text(allocs);
    return inst;
}

} // namespace

factory work_factory(std::shared_ptr<const std::vector<std::uint8_t>> blob, work w)
{
    const bool loads = w == work::load || w == work::load_checked;
    if (w == work::run_checked || w == work::load_checked) {
        return [blob = std::move(blob), loads](ref::SplitMix64 &rng) {
            return make<kChecked>(blob, loads, rng);
        };
    }
    return [blob = std::move(blob), loads](ref::SplitMix64 &rng) {
        return make<kPlain>(blob, loads, rng);
    };
}

} // namespace fcp::bench::bounds
