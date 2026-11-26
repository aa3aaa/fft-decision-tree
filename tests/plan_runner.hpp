// Loads a blob into the core and runs it: the test side of fcp_load and fcp_execute.
#pragma once

#include "fcp/fcp.h"
#include "reference.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::test {

struct free_deleter {
    void operator()(void *p) const
    {
        std::free(p);
    }
};

// A loaded plan: the arena it lives in, and the plan.
class loaded_plan {
  public:
    explicit loaded_plan(const std::vector<std::uint8_t> &blob)
    {
        const std::uint64_t size = fcp_arena_size(blob.size());
        if (size == 0) {
            throw std::invalid_argument("loaded_plan: no arena size for this blob length");
        }
        arena_.reset(std::aligned_alloc(FCP_ARENA_ALIGN, static_cast<std::size_t>(size)));
        if (!arena_) {
            throw std::bad_alloc();
        }
        status_ = fcp_load(blob.size(), blob.data(), size, arena_.get(), &plan_);
    }
    fcp_status status() const
    {
        return status_;
    }
    const fcp_plan *get() const
    {
        return plan_;
    }

    // Runs the plan on x (length fcp_plan_n). Unwritten memory (OUT, the work area) is filled
    // with `fill` first. With IN_PLACE, x is copied into OUT and the plan runs there.
    ref::vec run(const ref::vec &x, double fill = 0.0) const
    {
        if (plan_ == nullptr) {
            throw std::logic_error("loaded_plan::run: the blob did not load: " +
                                   std::string(fcp_status_name(status_)));
        }
        const std::uint64_t n = fcp_plan_n(plan_);
        const std::uint64_t w = fcp_plan_work_elems(plan_);
        if (x.re.size() != n || x.im.size() != n) {
            throw std::invalid_argument("loaded_plan::run: input length differs from the plan's");
        }
        ref::vec y{std::vector<double>(n, fill), std::vector<double>(n, fill)};
        std::vector<double> wre(w, fill);
        std::vector<double> wim(w, fill);
        const bool in_place = (fcp_plan_flags(plan_) & FCP_PLAN_IN_PLACE) != 0;
        if (in_place) {
            y = x;
        }
        const double *in_re = in_place ? y.re.data() : x.re.data();
        const double *in_im = in_place ? y.im.data() : x.im.data();
        const fcp_status s =
            fcp_execute(plan_, n, in_re, in_im, y.re.data(), y.im.data(), w,
                        w != 0 ? wre.data() : nullptr, w != 0 ? wim.data() : nullptr);
        if (s != FCP_OK) {
            throw std::runtime_error("fcp_execute: " + std::string(fcp_status_name(s)));
        }
        return y;
    }

  private:
    std::unique_ptr<void, free_deleter> arena_;
    const fcp_plan *plan_ = nullptr;
    fcp_status status_ = FCP_OK;
};

// A NaN with this payload, for filling memory no op should read.
inline double nan_fill(std::uint64_t payload)
{
    const std::uint64_t bits = 0x7FF8000000000000ULL | payload;
    double d;
    std::memcpy(&d, &bits, sizeof d);
    return d;
}

} // namespace fcp::test
