// The vDSP wrapper (docs/plan.md section 3, Baselines; docs/vdsp.md): Accelerate's complex DFT in
// double precision, on split re/im arrays, out of place and unscaled, as the harness times it. It
// is a reference column only, frozen at model-v1 with the planners (docs/prereg.md section 2), and
// it has no plan bytes.
//
// vDSP has two entry points for this transform:
//   - the DFT routine: vDSP_DFT_zop_CreateSetupD, then vDSP_DFT_ExecuteD. vDSP decides which
//     lengths it takes (2^k, and f * 2^k for f = 3, 5, 15 and k >= 3, by its header);
//   - the FFT routine: vDSP_create_fftsetupD with radix 2, then vDSP_fft_zopD, for powers of two.
// Which one a length uses is the rule fixed at model-v1 from train timings (docs/prereg.md
// section 2); this file offers both and leaves the choice to its caller.
#pragma once

#include "harness.hpp"

#include <cstdint>
#include <memory>
#include <string_view>

namespace fcp::bench::vdsp {

enum class entry : std::uint8_t { dft, fft };

// "dft" or "fft".
std::string_view name(entry e);

// Whether vDSP has entry e for length n, asked of vDSP itself: the DFT routine when its setup
// call returns a setup; the FFT routine when n is a power of two from 2 up and its setup call
// returns one. Each setup made to ask is destroyed at once.
bool accepts(std::uint64_t n, entry e);

// One transform of length n through entry e, forward or inverse, unscaled: y[k] = Σ_j x[j]
// e^(∓2πi jk/n). It owns its vDSP setup. Throws std::invalid_argument when vDSP does not accept n
// for e.
class transform {
  public:
    transform(std::uint64_t n, entry e, bool inverse);
    ~transform();
    transform(const transform &) = delete;
    transform &operator=(const transform &) = delete;

    // Writes the transform of (in_re, in_im) to (out_re, out_im). The four arrays hold n doubles
    // each and do not overlap; the input is not changed.
    void operator()(const double *in_re, const double *in_im, double *out_re, double *out_im) const;

    std::uint64_t n() const
    {
        return n_;
    }
    entry which() const
    {
        return e_;
    }

  private:
    std::uint64_t n_;
    entry e_;
    bool inverse_;
    unsigned log2n_ = 0; // the FFT routine's
    void *setup_ = nullptr;
};

// A harness factory for vDSP at n through e, forward. Each make() builds the transform's setup and
// allocates in_re, in_im, out_re and out_im at 128 B-aligned offsets drawn from rng, in that order,
// as plan_factory places a plan's buffers, and fills the input as plan_factory does
// (fill_input). release() frees all of it. Its layout lists the four buffers; vDSP's own setup is
// not in it. make() throws std::invalid_argument when vDSP does not accept n for e.
factory vdsp_factory(std::uint64_t n, entry e);

} // namespace fcp::bench::vdsp
