// The vDSP wrapper (bench/vdsp.hpp, docs/vdsp.md): which lengths each entry point takes, its
// transform against the double-double reference of docs/prereg.md section 4, and its harness
// instances. It runs vDSP on train lengths only, and times nothing.
#include "check_plan.hpp"
#include "plan_instance.hpp"
#include "prereg_lengths.hpp"
#include "vdsp.hpp"
#include "vdsp_accuracy.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace fcp;
using bench::vdsp::entry;

// What vDSP's header says the DFT routine takes: 2^k, or f * 2^k with f = 3, 5 or 15 and k >= 3.
bool header_dft_rule(std::uint64_t n)
{
    std::uint64_t f = n;
    unsigned k = 0;
    while (f % 2 == 0) {
        f /= 2;
        ++k;
    }
    return f == 1 || ((f == 3 || f == 5 || f == 15) && k >= 3);
}

bool power_of_two(std::uint64_t n)
{
    return n >= 2 && (n & (n - 1)) == 0;
}

std::vector<std::uint64_t> train_lengths()
{
    return prereg::lengths_in(1, std::uint64_t{1} << 20, prereg::split::train);
}

TEST(Vdsp, TakesTheTrainLengthsItsHeaderSays)
{
    // Every train length is asked of vDSP. The DFT routine takes exactly those its header names,
    // the FFT routine exactly the powers of two; the list pins both down.
    std::vector<std::uint64_t> dft, fft;
    for (std::uint64_t n : train_lengths()) {
        const bool d = bench::vdsp::accepts(n, entry::dft);
        const bool f = bench::vdsp::accepts(n, entry::fft);
        EXPECT_EQ(d, header_dft_rule(n)) << n;
        EXPECT_EQ(f, power_of_two(n)) << n;
        if (d) {
            dft.push_back(n);
        }
        if (f) {
            fft.push_back(n);
        }
    }
    const std::vector<std::uint64_t> want_dft{16,   64,    192,   240,    256,
                                              1024, 16384, 65536, 524288, 1048576};
    const std::vector<std::uint64_t> want_fft{16, 64, 256, 1024, 16384, 65536, 524288, 1048576};
    EXPECT_EQ(dft, want_dft);
    EXPECT_EQ(fft, want_fft);
}

TEST(Vdsp, MatchesTheReference)
{
    // Both entry points, forward and inverse (unscaled), on the train lengths up to 65536 that
    // they take, against §4's four inputs and reference (the naive sum up to 1024 here, to keep
    // the test short; the double-double FFT above). vDSP is a descriptive column with no bound of
    // its own, so the limit only tells a transform from a wrong one.
    const std::uint64_t ns[] = {16, 64, 192, 240, 256, 1024, 16384, 65536};
    for (std::uint64_t n : ns) {
        prereg::require_non_test(n);
        const auto r = n <= 1024 ? std::make_unique<test::reference_set>(n)
                                 : std::make_unique<test::reference_set>(n, 4);
        for (entry e : {entry::dft, entry::fft}) {
            if (!bench::vdsp::accepts(n, e)) {
                EXPECT_EQ(e, entry::fft) << n;
                continue;
            }
            for (bool inverse : {false, true}) {
                const bench::vdsp::transform t(n, e, inverse);
                const double err = test::max_error(test::runner_of(t), *r, inverse);
                EXPECT_LT(err, 1e-13) << n << " " << bench::vdsp::name(e) << " inverse " << inverse;
            }
        }
    }
}

TEST(Vdsp, ItsErrorColumnNamesTheRulesEntryPoint)
{
    for (const std::uint64_t n : {11u, 192u, 1024u}) {
        prereg::require_non_test(n);
    }
    auto line = [](std::uint64_t n, bool fft_first) {
        std::istringstream in(test::vdsp_error_line(n, fft_first));
        std::string at, e;
        double err = -1;
        in >> at >> e >> err;
        EXPECT_EQ(at, std::to_string(n));
        EXPECT_GT(err, 0);
        EXPECT_LT(err, 1e-14);
        return e;
    };
    EXPECT_EQ(line(1024, true), "fft");
    EXPECT_EQ(line(1024, false), "dft");
    EXPECT_EQ(line(192, true), "dft"); // no power of two: the DFT routine alone takes it
    EXPECT_EQ(test::vdsp_error_line(11, true), "");
}

TEST(Vdsp, LeavesItsInputAlone)
{
    for (entry e : {entry::dft, entry::fft}) {
        const std::uint64_t n = 1024;
        prereg::require_non_test(n);
        std::vector<double> re(n), im(n), out_re(n), out_im(n);
        bench::fill_input(n, re.data(), im.data());
        const std::vector<double> re0 = re, im0 = im;
        bench::vdsp::transform(n, e, false)(re.data(), im.data(), out_re.data(), out_im.data());
        EXPECT_EQ(re, re0) << bench::vdsp::name(e);
        EXPECT_EQ(im, im0) << bench::vdsp::name(e);
    }
}

TEST(Vdsp, RefusesWhatVdspDoesNotTake)
{
    // 12 = 3 * 2^2 is below the DFT routine's f * 2^3; 192 = 3 * 2^6 is not a power of two.
    for (std::uint64_t n : {12u, 192u}) {
        prereg::require_non_test(n);
    }
    EXPECT_FALSE(bench::vdsp::accepts(12, entry::dft));
    EXPECT_THROW(bench::vdsp::transform(12, entry::dft, false), std::invalid_argument);
    EXPECT_THROW(bench::vdsp::transform(192, entry::fft, false), std::invalid_argument);
    // A refused make() throws before it draws or allocates anything.
    ref::SplitMix64 rng(0x7D5B), fresh(0x7D5B);
    EXPECT_THROW(bench::vdsp::vdsp_factory(192, entry::fft)(rng), std::invalid_argument);
    EXPECT_EQ(rng.next(), fresh.next());
}

// A buffer's address from its layout entry name@0x<base>+s<slot>: base + 128 * slot.
double *buffer_of(const std::string &layout, const std::string &name)
{
    const std::string key = name + "@0x";
    const std::size_t at = layout.find(key);
    if (at == std::string::npos) {
        return nullptr;
    }
    char *end = nullptr;
    const std::uintptr_t base = std::strtoull(layout.c_str() + at + key.size(), &end, 16);
    if (end == nullptr || std::strncmp(end, "+s", 2) != 0) {
        return nullptr;
    }
    const long slot = std::strtol(end + 2, nullptr, 10);
    return reinterpret_cast<double *>(base + 128 * static_cast<std::uintptr_t>(slot));
}

TEST(Vdsp, FactoryPlacesFourBuffersAndRunsTheTransform)
{
    // make() draws one offset per buffer, four, and nothing else; its layout names the four
    // buffers in order with their slots; its input is fill_input's; and run() writes what the
    // transform writes for that input, bit for bit.
    for (entry e : {entry::dft, entry::fft}) {
        for (std::uint64_t n : {16u, 256u, 16384u}) {
            prereg::require_non_test(n);
            ref::SplitMix64 rng(0xD5B0 + n), fresh(0xD5B0 + n);
            bench::instance inst = bench::vdsp::vdsp_factory(n, e)(rng);
            std::vector<std::uint64_t> slots;
            for (int i = 0; i < 4; ++i) {
                slots.push_back(fresh.below(bench::kOffsetSlots));
            }
            EXPECT_EQ(rng.next(), fresh.next()) << n;

            const std::string &layout = inst.layout;
            const char *const names[4] = {"in_re", "in_im", "out_re", "out_im"};
            for (int i = 0; i < 4; ++i) {
                ASSERT_NE(buffer_of(layout, names[i]), nullptr) << layout;
                EXPECT_NE(layout.find(std::string(names[i]) + "@0x"), std::string::npos);
                EXPECT_NE(layout.find("+s" + std::to_string(slots[static_cast<std::size_t>(i)])),
                          std::string::npos)
                    << layout;
            }
            EXPECT_LT(layout.find("in_re@"), layout.find("in_im@"));
            EXPECT_LT(layout.find("in_im@"), layout.find("out_re@"));
            EXPECT_LT(layout.find("out_re@"), layout.find("out_im@"));
            EXPECT_EQ(layout.find("arena"), std::string::npos) << layout;

            std::vector<double> re(n), im(n), want_re(n), want_im(n);
            bench::fill_input(n, re.data(), im.data());
            const double *in_re = buffer_of(layout, "in_re");
            const double *in_im = buffer_of(layout, "in_im");
            EXPECT_EQ(std::memcmp(in_re, re.data(), 8 * n), 0) << n;
            EXPECT_EQ(std::memcmp(in_im, im.data(), 8 * n), 0) << n;

            bench::vdsp::transform(n, e, false)(re.data(), im.data(), want_re.data(),
                                                want_im.data());
            inst.run(inst.ctx);
            EXPECT_EQ(std::memcmp(buffer_of(layout, "out_re"), want_re.data(), 8 * n), 0)
                << n << " " << bench::vdsp::name(e);
            EXPECT_EQ(std::memcmp(buffer_of(layout, "out_im"), want_im.data(), 8 * n), 0)
                << n << " " << bench::vdsp::name(e);
            inst.release();
        }
    }
}

} // namespace
