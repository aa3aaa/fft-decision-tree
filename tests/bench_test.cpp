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
    // A batch whose counters could not be read cannot show it ran on the P-cores: flag 1, never
    // silently clean.
    batch unread = b;
    unread.counters_ok = false;
    EXPECT_NE(batch_flags(unread, ref, th) & kFlagOffPCore, 0u);
}

TEST(Harness, HostLoadSubtractsTheBenchThread)
{
    cpu_ticks a{0, 0, 10, 0, true};
    // 1 s on 10 CPUs is 1000 ticks. A bench thread busy all window is 1e9 ns, 100 ticks.
    EXPECT_DOUBLE_EQ(host_load(a, cpu_ticks{100, 1000, 10, 1000000000, true}), 0.0);
    EXPECT_DOUBLE_EQ(host_load(a, cpu_ticks{150, 1000, 10, 1000000000, true}), 0.5);
    EXPECT_DOUBLE_EQ(host_load(a, cpu_ticks{350, 1000, 10, 1000000000, true}), 2.5);
    // A bench thread that slept (the 1 s pause before a re-run) is not subtracted.
    EXPECT_DOUBLE_EQ(host_load(a, cpu_ticks{30, 1000, 10, 0, true}), 0.3);
    EXPECT_DOUBLE_EQ(host_load(a, cpu_ticks{50, 1000, 10, 1000000000, true}), 0.0);
}

TEST(Harness, HostLoadFailsClosed)
{
    const double h = thresholds{}.max_host_load;
    cpu_ticks a{0, 0, 10, 0, true};
    // A failed read, no CPUs, or no tick in the window: the load is unknown, so it counts as
    // above any threshold, never as zero.
    EXPECT_GT(host_load(a, cpu_ticks{100, 1000, 10, 0, false}), h);
    EXPECT_GT(host_load(cpu_ticks{0, 0, 10, 0, false}, cpu_ticks{100, 1000, 10, 0, true}), h);
    EXPECT_GT(host_load(a, cpu_ticks{100, 1000, 0, 0, true}), h);
    EXPECT_GT(host_load(a, cpu_ticks{0, 0, 10, 0, true}), h);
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

TEST(Harness, AaSummary)
{
    using fcp::bench::summarise_aa;
    // No lengths, or too few resamples: never a pass.
    EXPECT_FALSE(summarise_aa({}, 1, 0.01).pass);
    EXPECT_FALSE(summarise_aa({0.0, 0.0}, 1, 0.01, 39).pass);
    // Identical twins: a zero interval passes.
    const auto zero = summarise_aa(std::vector<double>(30, 0.0), 1, 0.01);
    EXPECT_TRUE(zero.pass);
    EXPECT_EQ(zero.lo, 0.0);
    EXPECT_EQ(zero.hi, 0.0);
    // A constant 2% bias fails a 1% bound however tight the interval.
    const auto biased = summarise_aa(std::vector<double>(30, 0.02), 1, 0.01);
    EXPECT_FALSE(biased.pass);
    EXPECT_DOUBLE_EQ(biased.mean, 0.02);
    // Symmetric noise of +-0.004: mean 0, mean |a| 0.004, interval inside +-0.01, and the same
    // numbers again from the same seed.
    std::vector<double> noise;
    for (int i = 0; i < 40; ++i) {
        noise.push_back(i % 2 == 0 ? 0.004 : -0.004);
    }
    const auto s1 = summarise_aa(noise, 7, 0.01);
    const auto s2 = summarise_aa(noise, 7, 0.01);
    EXPECT_TRUE(s1.pass);
    EXPECT_NEAR(s1.mean, 0.0, 1e-15);
    EXPECT_DOUBLE_EQ(s1.mean_abs, 0.004);
    EXPECT_DOUBLE_EQ(s1.max_abs, 0.004);
    EXPECT_LT(s1.lo, 0.0);
    EXPECT_GT(s1.hi, 0.0);
    EXPECT_EQ(s1.lo, s2.lo);
    EXPECT_EQ(s1.hi, s2.hi);
    // One large outlier among zeros widens the interval past the bound.
    std::vector<double> outlier(20, 0.0);
    outlier[3] = 0.5;
    EXPECT_FALSE(summarise_aa(outlier, 1, 0.01).pass);
    // The plan and its twin are exchangeable, so the signed mean is near zero however noisy the
    // harness is. Twins 2% apart on every length (mean |a| 0.02) put the signed interval well
    // inside +-0.01, and the check must still fail: it gates on the interval of mean |a| too.
    std::vector<double> wide;
    for (int i = 0; i < 70; ++i) {
        wide.push_back(i % 2 == 0 ? 0.02 : -0.02);
    }
    const auto w = summarise_aa(wide, 7, 0.01);
    EXPECT_GE(w.lo, -0.01);
    EXPECT_LE(w.hi, 0.01);
    EXPECT_DOUBLE_EQ(w.abs_lo, 0.02);
    EXPECT_DOUBLE_EQ(w.abs_hi, 0.02);
    EXPECT_FALSE(w.pass);
    // The +-0.004 noise above: mean |a| 0.004, inside the bound.
    EXPECT_DOUBLE_EQ(s1.abs_hi, 0.004);
}

TEST(Harness, AaCoverage)
{
    using fcp::bench::aa_coverage;
    std::vector<std::uint64_t> requested;
    for (std::uint64_t n = 8; n < 8 + 40; ++n) {
        requested.push_back(n); // band [8, 2^8)
    }
    for (std::uint64_t n = 256; n < 256 + 40; ++n) {
        requested.push_back(n); // band [2^8, 2^12)
    }
    EXPECT_TRUE(aa_coverage(requested, requested).ok);
    // Two survivors out of 80: far too few, whatever their a_N.
    EXPECT_FALSE(aa_coverage(requested, {8, 256}).ok);
    // 8 of 80 missing (10%) is allowed; 9 is not.
    std::vector<std::uint64_t> p8(requested.begin() + 4, requested.end() - 4);
    EXPECT_TRUE(aa_coverage(requested, p8).ok);
    std::vector<std::uint64_t> p9(requested.begin() + 5, requested.end() - 4);
    EXPECT_FALSE(aa_coverage(requested, p9).ok);
    // Over 25% of one band missing fails although only 2 of 84 (2.4%) are missing overall.
    std::vector<std::uint64_t> req3 = requested;
    req3.insert(req3.end(), {4096, 5000, 6000, 7000});
    std::vector<std::uint64_t> pres3 = requested;
    pres3.insert(pres3.end(), {4096, 5000});
    EXPECT_FALSE(aa_coverage(req3, pres3).ok);
    // Fewer than 20 present fails even with nothing missing.
    std::vector<std::uint64_t> few(requested.begin(), requested.begin() + 19);
    EXPECT_FALSE(aa_coverage(few, few).ok);
}
