// The condition docs/prereg.md section 4 puts on its reference above N = 16384: the double-double
// FFT agrees with the naive double-double sum to a relative difference of at most 2^-80 on every N
// <= 16384 in lengths.tsv. The exit sweep's plans of 65537 are held to that FFT (exit_test.cpp), so
// these cases are in the same binary, fcp_exit_full_tests, and run beside them.
//
// No plan runs here. The 154 test lengths are still one fixed aggregate, which prints nothing and
// records nothing per length, so no duration of any kind exists for one of them (docs/prereg.md
// section 2); it is never split.
#include "exit_cases.hpp"
#include "reference.hpp"
#include "rel_diff.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace fcp;

// The first accuracy input of each n, forward and inverse in turn down the list.
void agrees(const std::vector<std::uint64_t> &ns)
{
    std::size_t agreed = 0;
    std::ostringstream first;
    double worst = 0;
    for (std::size_t i = 0; i < ns.size(); ++i) {
        const int sign = i % 2 == 0 ? -1 : 1;
        std::vector<ref::vec> x = ref::accuracy_inputs(ns[i]);
        x.resize(1);
        const double d =
            test::rel_diff(ref::dft_dd_fft(x[0], sign), ref::dft_naive_many(x, sign).at(0));
        if (d <= 0x1p-80) {
            ++agreed;
            worst = std::fmax(worst, d);
        } else if (first.tellp() < 400) {
            first << " [n=" << ns[i] << " sign " << sign << ": " << d << "]";
        }
    }
    EXPECT_EQ(agreed, ns.size()) << "above 2^-80:" << first.str();
    std::printf("the references agree to 2^%.1f at worst, on %zu lengths\n", std::log2(worst),
                agreed);
}

class Reference : public ::testing::TestWithParam<std::string> {};

TEST_P(Reference, DdFftAgreesWithNaive)
{
    for (const exit_sweep::sweep_case &c : exit_sweep::reference_cases()) {
        if (c.name == GetParam()) {
            for (const std::uint64_t n : c.ns) {
                prereg::require_non_test(n);
            }
            agrees(c.ns);
            return;
        }
    }
    FAIL() << "no case named " << GetParam();
}

std::vector<std::string> names()
{
    std::vector<std::string> out;
    for (const exit_sweep::sweep_case &c : exit_sweep::reference_cases()) {
        out.push_back(c.name);
    }
    return out;
}

INSTANTIATE_TEST_SUITE_P(ExitM2Full, Reference, ::testing::ValuesIn(names()),
                         [](const ::testing::TestParamInfo<std::string> &info) {
                             return info.param;
                         });

// The test lengths, all in this one case.
TEST(ExitM2Full, ReferenceAgreesOnTheTestLengths)
{
    agrees(exit_sweep::reference_test_lengths());
}

} // namespace
