// vDSP's error at a length (docs/vdsp.md section 4): the wrapper's transform against the reference
// and the four inputs of docs/prereg.md section 4, as fcp_accuracy checks a plan. It is a column
// beside the plans' accuracy file: vDSP has no plan bytes, and no bound to pass. Untimed.
// fcp_vdsp_accuracy (vdsp_accuracy_main.cpp) writes it for the test lengths.
#pragma once

#include "check_plan.hpp"
#include "plan_accuracy.hpp"
#include "vdsp.hpp"

#include <cstdint>
#include <cstdio>
#include <string>

namespace fcp::test {

// The wrapper as a runner of check_plan.hpp: the output arrays start as fill, so an output vDSP
// never writes shows up as a NaN.
inline runner runner_of(const bench::vdsp::transform &t)
{
    return [&t](const ref::vec &x, double fill) {
        ref::vec y;
        y.re.assign(x.re.size(), fill);
        y.im.assign(x.im.size(), fill);
        t(x.re.data(), x.im.data(), y.re.data(), y.im.data());
        return y;
    };
}

inline const char *vdsp_error_header()
{
    return "n\tentry\terror\n";
}

// n's line: the entry point that the rule gives it (the FFT routine where fft_first and vDSP takes
// it, else the DFT routine) and the largest error of the four inputs. "" when vDSP takes neither.
inline std::string vdsp_error_line(std::uint64_t n, bool fft_first)
{
    using bench::vdsp::entry;
    const bool fft = fft_first && bench::vdsp::accepts(n, entry::fft);
    const entry e = fft ? entry::fft : entry::dft;
    if (!fft && !bench::vdsp::accepts(n, e)) {
        return "";
    }
    const bench::vdsp::transform t(n, e, false);
    char err[40];
    std::snprintf(err, sizeof err, "%.6e", max_error(runner_of(t), *reference_of(n), false));
    return std::to_string(n) + '\t' + std::string(bench::vdsp::name(e)) + '\t' + err + '\n';
}

} // namespace fcp::test
