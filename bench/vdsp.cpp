#include "vdsp.hpp"

#include "plan_instance.hpp"

#include <Accelerate/Accelerate.h>

#include <cstdlib>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace fcp::bench::vdsp {

namespace {

// k when n = 2^k with k >= 1, else -1.
int log2_of(std::uint64_t n)
{
    if (n < 2 || (n & (n - 1)) != 0) {
        return -1;
    }
    int k = 0;
    while ((std::uint64_t{1} << k) != n) {
        ++k;
    }
    return k;
}

void *make_setup(std::uint64_t n, entry e, bool inverse)
{
    if (e == entry::dft) {
        return vDSP_DFT_zop_CreateSetupD(nullptr, static_cast<vDSP_Length>(n),
                                         inverse ? vDSP_DFT_INVERSE : vDSP_DFT_FORWARD);
    }
    const int k = log2_of(n);
    return k < 0 ? nullptr : vDSP_create_fftsetupD(static_cast<vDSP_Length>(k), kFFTRadix2);
}

void destroy_setup(void *setup, entry e)
{
    if (setup == nullptr) {
        return;
    }
    if (e == entry::dft) {
        vDSP_DFT_DestroySetupD(static_cast<vDSP_DFT_SetupD>(setup));
    } else {
        vDSP_destroy_fftsetupD(static_cast<FFTSetupD>(setup));
    }
}

} // namespace

std::string_view name(entry e)
{
    return e == entry::dft ? "dft" : "fft";
}

bool accepts(std::uint64_t n, entry e)
{
    void *setup = make_setup(n, e, false);
    destroy_setup(setup, e);
    return setup != nullptr;
}

transform::transform(std::uint64_t n, entry e, bool inverse) : n_(n), e_(e), inverse_(inverse)
{
    setup_ = make_setup(n, e, inverse);
    if (setup_ == nullptr) {
        throw std::invalid_argument("vdsp: no " + std::string(name(e)) + " entry for length " +
                                    std::to_string(n));
    }
    if (e == entry::fft) {
        log2n_ = static_cast<unsigned>(log2_of(n));
    }
}

transform::~transform()
{
    destroy_setup(setup_, e_);
}

void transform::operator()(const double *in_re, const double *in_im, double *out_re,
                           double *out_im) const
{
    if (e_ == entry::dft) {
        vDSP_DFT_ExecuteD(static_cast<vDSP_DFT_SetupD>(setup_), in_re, in_im, out_re, out_im);
        return;
    }
    // vDSP's split-complex type has non-const members; the out-of-place FFT only reads A.
    const DSPDoubleSplitComplex a{const_cast<double *>(in_re), const_cast<double *>(in_im)};
    const DSPDoubleSplitComplex c{out_re, out_im};
    vDSP_fft_zopD(static_cast<FFTSetupD>(setup_), &a, 1, &c, 1, log2n_,
                  inverse_ ? kFFTDirection_Inverse : kFFTDirection_Forward);
}

namespace {

struct vdsp_ctx {
    transform *t = nullptr;
    void *pools[4] = {};
    std::uint64_t slots[4] = {};
    double *buf[4] = {}; // in_re, in_im, out_re, out_im
};

void free_ctx(vdsp_ctx *c)
{
    for (void *p : c->pools) {
        std::free(p);
    }
    delete c->t;
    delete c;
}

void run_vdsp(void *ctx)
{
    const auto *c = static_cast<const vdsp_ctx *>(ctx);
    (*c->t)(c->buf[0], c->buf[1], c->buf[2], c->buf[3]);
}

} // namespace

factory vdsp_factory(std::uint64_t n, entry e)
{
    return [n, e](ref::SplitMix64 &rng) {
        auto *c = new vdsp_ctx;
        std::string layout;
        try {
            c->t = new transform(n, e, false);
            static const char *const kNames[4] = {"in_re", "in_im", "out_re", "out_im"};
            std::vector<alloc_record> allocs;
            for (std::size_t i = 0; i < 4; ++i) {
                c->buf[i] = place_buffer(c->pools[i], c->slots[i], n, rng);
                allocs.push_back({kNames[i], c->pools[i], static_cast<int>(c->slots[i])});
            }
            layout = layout_text(allocs);
            fill_input(n, c->buf[0], c->buf[1]);
        } catch (...) {
            free_ctx(c);
            throw;
        }
        instance inst;
        inst.run = run_vdsp;
        inst.ctx = c;
        inst.release = [c] { free_ctx(c); };
        inst.layout = std::move(layout);
        return inst;
    };
}

} // namespace fcp::bench::vdsp
