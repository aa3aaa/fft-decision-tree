// The cost of the core's -fbounds-safety build (docs/plan.md §5, item 5): a plan's run and its
// load, each on fcp_core and on fcp_core_checked, the same sources and flags with -fbounds-safety
// added and every function renamed (bench/CMakeLists.txt). Both are in one program, so fcp_stageb
// times them against each other in the same shuffled rounds (docs/architecture-notes.md §4).
#pragma once

#include "fcp/fcp.h"
#include "harness.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

extern "C" {
// fcp_core_checked's functions, with fcp.h's types. Their pointers are plain C pointers: the
// bounds are the arguments that fcp.h's annotations name.
extern decltype(fcp_arena_size) fcp_checked_arena_size;
extern decltype(fcp_load) fcp_checked_load;
extern decltype(fcp_plan_n) fcp_checked_plan_n;
extern decltype(fcp_plan_flags) fcp_checked_plan_flags;
extern decltype(fcp_plan_work_elems) fcp_checked_plan_work_elems;
extern decltype(fcp_execute) fcp_checked_execute;
}

namespace fcp::bench::bounds {

// What one timed call does: fcp_execute, or fcp_load of the whole blob into the same arena again.
enum class work : std::uint8_t { run, run_checked, load, load_checked };
inline constexpr std::array<work, 4> kWorks{work::run, work::run_checked, work::load,
                                            work::load_checked};

// "run", "run-checked", "load" and "load-checked", as a plan list writes them.
constexpr std::string_view name(work w)
{
    switch (w) {
    case work::run:
        return "run";
    case work::run_checked:
        return "run-checked";
    case work::load:
        return "load";
    case work::load_checked:
        return "load-checked";
    }
    return "";
}
constexpr std::optional<work> work_named(std::string_view s)
{
    for (const work w : kWorks) {
        if (name(w) == s) {
            return w;
        }
    }
    return std::nullopt;
}

// Instances of w on the plan in blob, which must be out of place. The buffers are placed as
// plan_factory places them; a load has none, and its instance keeps the blob to read. make() throws
// std::runtime_error if the blob does not load; a timed call that fails aborts, since it would be
// data that did nothing.
factory work_factory(std::shared_ptr<const std::vector<std::uint8_t>> blob, work w);

} // namespace fcp::bench::bounds
