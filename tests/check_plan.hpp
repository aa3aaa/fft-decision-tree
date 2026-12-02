// Checking one loaded plan against the double-double reference on the pre-registered inputs
// (docs/prereg.md section 4), and the failure list of an aggregate case.
#pragma once

#include "plan_runner.hpp"
#include "reference.hpp"

#include "fcp/fcp.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <string>
#include <vector>

namespace fcp::test {

// ---- Failures of an aggregate case, reported once ---------------------------------------------

class failure_list {
  public:
    void add(const std::string &what)
    {
        if (shown_.size() < 20) {
            shown_.push_back(what);
        }
        ++count_;
    }
    std::size_t count() const
    {
        return count_;
    }
    std::string text() const
    {
        std::string out = std::to_string(count_) + " failures";
        out +=
            count_ > shown_.size() ? ", the first " + std::to_string(shown_.size()) + ":\n" : ":\n";
        for (const std::string &s : shown_) {
            out += "  " + s + "\n";
        }
        return out;
    }

  private:
    std::vector<std::string> shown_;
    std::size_t count_ = 0;
};

inline std::string what_of(const std::function<void()> &f)
{
    try {
        f();
    } catch (const std::exception &e) {
        return std::string("threw: ") + e.what();
    }
    return "";
}

// ---- Loading and running ------------------------------------------------------------------------

inline ref::vec conj(ref::vec x)
{
    for (double &v : x.im) {
        v = -v;
    }
    return x;
}

inline ref::vec_dd conj(ref::vec_dd y)
{
    for (ref::dd &v : y.im) {
        v = ref::neg(v);
    }
    return y;
}

// Inputs of one n and their forward reference. The inverse runs on conj(x), whose unscaled inverse
// DFT is conj(DFT(x)) exactly, so one reference serves both.
struct reference_set {
    std::vector<ref::vec> inputs;
    std::vector<ref::vec_dd> outputs;

    // The four pre-registered inputs, against the naive sum.
    explicit reference_set(std::uint64_t n)
        : inputs(ref::accuracy_inputs(n)), outputs(ref::dft_naive_many(inputs, -1))
    {
    }
    // The first `count` of them, against the double-double FFT.
    reference_set(std::uint64_t n, std::size_t count) : inputs(ref::accuracy_inputs(n))
    {
        inputs.resize(count);
        for (const ref::vec &x : inputs) {
            outputs.push_back(ref::dft_dd_fft(x, -1));
        }
    }
};

// The output for x. Memory the plan should not read (OUT, the work area) starts as `fill`.
using runner = std::function<ref::vec(const ref::vec &x, double fill)>;

// The largest error of a plan over the inputs, against the reference. The fill is a NaN, so a read
// of it, or an output never written, shows up.
inline double max_error(const runner &run, const reference_set &r, bool inverse)
{
    double worst = 0;
    for (std::size_t i = 0; i < r.inputs.size(); ++i) {
        const ref::vec y = run(inverse ? conj(r.inputs[i]) : r.inputs[i], nan_fill(0x47));
        const double err = ref::rel_error(y, inverse ? conj(r.outputs[i]) : r.outputs[i]);
        if (std::isnan(err)) {
            return err; // NaN: above every bound, and no later input can lower it
        }
        worst = std::max(worst, err);
    }
    return worst;
}

inline double max_error(const loaded_plan &lp, const reference_set &r, bool inverse)
{
    return max_error([&](const ref::vec &x, double fill) { return lp.run(x, fill); }, r, inverse);
}

// "" when the plan loads with the requested header, else why not.
inline std::string load_error(const test::loaded_plan &lp, std::uint64_t n, bool inverse,
                              bool in_place)
{
    if (lp.status() != FCP_OK) {
        return fcp_status_name(lp.status());
    }
    const std::uint32_t want =
        (inverse ? FCP_PLAN_INVERSE : 0u) | (in_place ? FCP_PLAN_IN_PLACE : 0u);
    if (fcp_plan_n(lp.get()) != n || fcp_plan_flags(lp.get()) != want) {
        return "loaded with n " + std::to_string(fcp_plan_n(lp.get())) + " flags " +
               std::to_string(fcp_plan_flags(lp.get()));
    }
    return "";
}

} // namespace fcp::test
