// The registry of the model-v1 op-count planners, and the helper the exit test plans with.
#include "fcp/planner/baselines.hpp"
#include "fcp/planner/b0.hpp"
#include "fcp/planner/b1.hpp"
#include "fcp/planner/b1prime.hpp"
#include "fcp/planner/errors.hpp"

#include <array>
#include <exception>
#include <stdexcept>
#include <string>

namespace fcp::planner {

namespace {

constexpr std::array<baseline, 3> kBaselines = {{
    {"B1prime", &b1prime, kB1primePending},
    {"B1", &b1, kB1Pending},
    {"B0", &b0, kB0Pending},
}};

// Whether an unlowerable names one of the documented v1 limits (errors.hpp).
bool documented(v1_limit limit)
{
    switch (limit) {
    case v1_limit::ops:
    case v1_limit::buffers:
    case v1_limit::tables:
    case v1_limit::dims:
    case v1_limit::work_elems:
    case v1_limit::work:
    case v1_limit::blob_bytes:
    case v1_limit::indexed_base:
    case v1_limit::scope:
        return true;
    }
    return false;
}

std::string where(std::string_view name, std::uint64_t n, bool inverse, bool in_place)
{
    return std::string(name) + " n " + std::to_string(n) + (inverse ? " inverse" : " forward") +
           (in_place ? " in place" : " out of place");
}

} // namespace

std::span<const baseline> baselines()
{
    return kBaselines;
}

const baseline &find_baseline(std::string_view name)
{
    for (const baseline &b : kBaselines) {
        if (b.name == name) {
            return b;
        }
    }
    throw std::out_of_range("fcp::planner: no baseline named " + std::string(name));
}

std::string baseline_tally::report() const
{
    std::string out = name + ": " + std::to_string(tried) + " tried, " + std::to_string(planned) +
                      " planned, " + std::to_string(unlowerable) + " unlowerable, " +
                      std::to_string(pending) + " pending, " + std::to_string(failed) + " failed";
    for (const std::string &f : failures) {
        out += "\n  " + f;
    }
    if (failed > failures.size()) {
        out += "\n  ... and " + std::to_string(failed - failures.size()) + " more";
    }
    return out;
}

baseline_tally plan_each(const baseline &b, std::span<const std::uint64_t> ns, bool inverse,
                         bool in_place,
                         const std::function<void(std::uint64_t, const planned_tree &)> &use)
{
    baseline_tally t;
    t.name = std::string(b.name);
    auto fail = [&](std::uint64_t n, const std::string &why) {
        ++t.failed;
        if (t.failures.size() < kMaxFailuresKept) {
            t.failures.push_back(where(b.name, n, inverse, in_place) + ": " + why);
        }
    };
    for (const std::uint64_t n : ns) {
        ++t.tried;
        planned_tree p;
        try {
            p = b.plan(n, inverse, in_place);
        } catch (const not_implemented &e) {
            if (b.pending) {
                ++t.pending;
            } else {
                fail(n, std::string("not_implemented from a baseline not marked pending: ") +
                            e.what());
            }
            continue;
        } catch (const unlowerable &e) {
            if (documented(e.limit())) {
                ++t.unlowerable;
            } else {
                fail(n, std::string("unlowerable with an undocumented limit: ") + e.what());
            }
            continue;
        } catch (const std::exception &e) {
            fail(n, std::string("threw: ") + e.what());
            continue;
        } catch (...) {
            fail(n, "threw something that is not a std::exception");
            continue;
        }
        if (b.pending) {
            fail(n, "returned a plan although it is marked pending (clear its pending flag)");
            continue;
        }
        ++t.planned;
        use(n, p); // outside the try: the caller's own check may throw
    }
    return t;
}

} // namespace fcp::planner
