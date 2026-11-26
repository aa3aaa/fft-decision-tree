// The harness pieces that time nothing: the length policy, the flags, the median and the
// shuffle. The one timing test spins a busy loop, not a transform.
#include "harness.hpp"
#include "lengths.hpp"

#include <gtest/gtest.h>

#include <string>

namespace fcp::bench {
namespace {

TEST(Lengths, BuiltinTableParsesWithThePreregisteredCounts)
{
    const length_table &t = length_table::builtin();
    ASSERT_TRUE(t.ok());
    EXPECT_EQ(t.count(split::train), 160u);
    EXPECT_EQ(t.count(split::test_a), 158u);
    EXPECT_EQ(t.count(split::test_b), 80u);
    EXPECT_EQ(t.count(split::stress), 8u);
    EXPECT_EQ(builtin_lengths_sha256(),
              "0e59170134deb2c12654d35cb18490f7be23629dfbde216e5bb08552694e81c3");
}

TEST(Lengths, DevModeRefusesEveryTestLength)
{
    const length_table &t = length_table::builtin();
    int refused = 0;
    for (std::uint64_t n = 1; n <= (1u << 20); ++n) {
        split s = t.of(n);
        bool test = s == split::test_a || s == split::test_b;
        EXPECT_EQ(t.dev_may_time(n), !test) << n;
        refused += test ? 1 : 0;
    }
    EXPECT_EQ(refused, 158 + 80);
}

TEST(Lengths, KnownRows)
{
    const length_table &t = length_table::builtin();
    EXPECT_EQ(t.of(8), split::test_b); // the one test length a codelet covers whole
    EXPECT_EQ(t.of(9), split::test_a);
    EXPECT_EQ(t.of(10), split::train);
    EXPECT_EQ(t.of(4097), split::stress);
    EXPECT_EQ(t.of(7), split::unlisted);
    EXPECT_TRUE(t.dev_may_time(10));
    EXPECT_TRUE(t.dev_may_time(4097));
    EXPECT_FALSE(t.dev_may_time(8));
}

TEST(Lengths, MalformedTablesRefuseEverything)
{
    const std::string good = "# comment\nn\tclass\tsplit\toctave\n10\tsmooth\ttrain\t3\n";
    ASSERT_TRUE(length_table::parse(good).ok());
    EXPECT_TRUE(length_table::parse(good).dev_may_time(10));
    const std::string bad[] = {
        "",
        "# only a comment\n",
        "n\tclass\tsplit\toctave\n",                                             // no rows
        "n\tclass\tsplit\n10\tsmooth\ttrain\n",                                  // wrong header
        "n\tclass\tsplit\toctave\n10\tsmooth\ttrain\t3",                         // no final LF
        "n\tclass\tsplit\toctave\n10\tsmooth\ttrain\t3\r\n",                     // CRLF
        "n\tclass\tsplit\toctave\n10\tsmooth\ttraining\t3\n",                    // unknown split
        "n\tclass\tsplit\toctave\n10\tsmooth\ttrain\t3\n10\tsmooth\ttestA\t3\n", // repeated N
        "n\tclass\tsplit\toctave\n10\tsmooth\ttrain\t3\textra\n",                // extra field
        "n\tclass\tsplit\toctave\n0\tsmooth\ttrain\t3\n",                        // N = 0
        "n\tclass\tsplit\toctave\n-3\tsmooth\ttrain\t3\n",                       // not a number
        "n\tclass\tsplit\toctave\n10\t\ttrain\t3\n",                             // empty class
    };
    for (const auto &s : bad) {
        length_table t = length_table::parse(s);
        EXPECT_FALSE(t.ok()) << s;
        EXPECT_FALSE(t.dev_may_time(10)) << s;
        EXPECT_FALSE(t.dev_may_time(7)) << s;
    }
}

TEST(Harness, MedianOfOddAndEven)
{
    EXPECT_EQ(median({3, 1, 2}), 2);
    EXPECT_EQ(median({4, 1, 3, 2}), 2.5);
    EXPECT_EQ(median({}), 0);
}

TEST(Harness, ShuffleIsAPermutationAndSeeded)
{
    std::vector<int> a(31), b(31);
    for (int i = 0; i < 31; ++i) {
        a[static_cast<std::size_t>(i)] = b[static_cast<std::size_t>(i)] = i;
    }
    ref::SplitMix64 r1(0x4643505345535331ULL + 1), r2(0x4643505345535331ULL + 1);
    shuffle(a, r1);
    shuffle(b, r2);
    EXPECT_EQ(a, b);
    std::vector<int> sorted = a;
    std::sort(sorted.begin(), sorted.end());
    for (int i = 0; i < 31; ++i) {
        EXPECT_EQ(sorted[static_cast<std::size_t>(i)], i);
    }
}

TEST(Harness, BatchFlags)
{
    thresholds th;
    reference ref{4.4e9, 1000.0, 64};
    batch b;
    b.m = 64;
    b.cycles = b.pcycles = 1000;
    b.frequency_hz = 4.4e9;
    EXPECT_EQ(batch_flags(b, ref, th), 0u);
    batch off = b;
    off.pcycles = 999;
    EXPECT_EQ(batch_flags(off, ref, th), unsigned{kFlagOffPCore});
    batch slow = b;
    slow.frequency_hz = 4.4e9 * 0.979;
    EXPECT_EQ(batch_flags(slow, ref, th), unsigned{kFlagFrequency});
    batch near = b;
    near.frequency_hz = 4.4e9 * 0.981;
    EXPECT_EQ(batch_flags(near, ref, th), 0u);
    batch csw = b;
    csw.csw = 1;
    EXPECT_EQ(batch_flags(csw, ref, th), unsigned{kFlagContext});
    batch po = b;
    po.pageouts = 2;
    EXPECT_EQ(batch_flags(po, ref, th), unsigned{kFlagPageout});
}

TEST(Harness, HostLoadSubtractsTheBenchThread)
{
    cpu_ticks a{0, 0, 10, 0};
    // 1 s on 10 CPUs is 1000 ticks. A bench thread busy all window is 1e9 ns, 100 ticks.
    EXPECT_DOUBLE_EQ(host_load(a, cpu_ticks{100, 1000, 10, 1000000000}), 0.0);
    EXPECT_DOUBLE_EQ(host_load(a, cpu_ticks{150, 1000, 10, 1000000000}), 0.5);
    EXPECT_DOUBLE_EQ(host_load(a, cpu_ticks{350, 1000, 10, 1000000000}), 2.5);
    // A bench thread that slept (the 1 s pause before a re-run) is not subtracted.
    EXPECT_DOUBLE_EQ(host_load(a, cpu_ticks{30, 1000, 10, 0}), 0.3);
    EXPECT_DOUBLE_EQ(host_load(a, cpu_ticks{50, 1000, 10, 1000000000}), 0.0);
}

void spin(void *ctx)
{
    auto *x = static_cast<volatile double *>(ctx);
    double v = *x;
    for (int i = 0; i < 200; ++i) {
        v = v * 1.0000001 + 1e-9;
    }
    *x = v;
}

TEST(Harness, ProbeFindsThePowerOfTwoBatch)
{
    volatile double x = 1.0;
    instance inst{spin, const_cast<double *>(&x), {}};
    std::uint64_t m = probe_m(inst, 100e3);
    ASSERT_NE(m, 0u);
    EXPECT_EQ(m & (m - 1), 0u);
    EXPECT_GE(ticks_to_ns(time_batch(inst, m).ticks), 0.5 * 100e3); // generous: CI machines vary
}

} // namespace
} // namespace fcp::bench
