// M1's exit criterion: every 7-smooth N <= 4096 within the hard error bound
// ||yhat - y||_2 / ||y||_2 <= 8*u*L (docs/plan.md section 3), against the naive double-double
// DFT on the four pre-registered accuracy inputs (docs/prereg.md section 4).
//
// Train and unlisted lengths get one test per N, so each stays well inside ctest's timeout. The
// pre-registered test lengths among them (results/prereg/lengths.tsv, split testA or testB) run
// together in one test case, so no per-length duration of a test length exists (docs/prereg.md
// section 2, docs/prereg-deviations.md entry 1). For each N the test runs the planner's own
// plan (planner::plan) and, beyond the criterion, every Stockham variant the lowering offers for
// that N: each distinct radix order (greedy largest-first, smallest-first, primes ascending), DIT
// and DIF, out of place and IN_PLACE (with both odd-k endings), forward and inverse. The inverse
// runs on conj(x), whose unscaled inverse DFT is conj(DFT(x)) exactly, so one reference per input
// serves both directions.
#include "fcp/fcp.h"
#include "fcp/planner.hpp"
#include "plan_runner.hpp"
#include "reference.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace fcp;

std::vector<std::uint64_t> smooth_lengths(std::uint64_t max)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t n = 1; n <= max; ++n) {
        if (planner::is_smooth7(n)) {
            out.push_back(n);
        }
    }
    return out;
}

// The pre-registered test lengths (split testA or testB). Fails closed: if the table cannot be
// read, every test length would otherwise get a test case of its own, so the binary aborts
// before GoogleTest lists any test.
const std::set<std::uint64_t> &prereg_test_lengths()
{
    static const std::set<std::uint64_t> lengths = [] {
        std::set<std::uint64_t> out;
        std::ifstream in(FCP_LENGTHS_TSV);
        std::string line;
        bool header = false;
        std::size_t rows = 0;
        while (std::getline(in, line)) {
            if (line.empty() || line[0] == '#') {
                continue;
            }
            if (!header) {
                header = line == "n\tclass\tsplit\toctave";
                if (!header) {
                    break;
                }
                continue;
            }
            std::istringstream fields(line);
            std::string n, cls, split;
            if (!std::getline(fields, n, '\t') || !std::getline(fields, cls, '\t') ||
                !std::getline(fields, split, '\t') || n.empty() ||
                n.find_first_not_of("0123456789") != std::string::npos) {
                rows = 0;
                break;
            }
            ++rows;
            if (split == "testA" || split == "testB") {
                out.insert(std::stoull(n));
            }
        }
        if (!header || rows != 406 || out.size() != 238) {
            std::fprintf(stderr, "accuracy_test: cannot read the test lengths from %s\n",
                         FCP_LENGTHS_TSV);
            std::abort();
        }
        return out;
    }();
    return lengths;
}

std::vector<std::uint64_t> smooth_lengths_except_test(std::uint64_t max)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t n : smooth_lengths(max)) {
        if (prereg_test_lengths().count(n) == 0) {
            out.push_back(n);
        }
    }
    return out;
}

std::vector<std::uint64_t> smooth_test_lengths(std::uint64_t max)
{
    std::vector<std::uint64_t> out;
    for (std::uint64_t n : smooth_lengths(max)) {
        if (prereg_test_lengths().count(n) != 0) {
            out.push_back(n);
        }
    }
    return out;
}

ref::vec conj(ref::vec x)
{
    for (double &v : x.im) {
        v = -v;
    }
    return x;
}

ref::vec_dd conj(ref::vec_dd y)
{
    for (ref::dd &v : y.im) {
        v = ref::neg(v);
    }
    return y;
}

// What the variant asked for is kept beside the plan, so the test checks the plan's flags
// against the request instead of trusting them.
struct variant {
    std::string name;
    format::plan plan;
    bool inverse;
    bool in_place;
};

std::vector<variant> variants(std::uint64_t n)
{
    std::vector<variant> out;
    for (bool inverse : {false, true}) {
        for (bool in_place : {false, true}) {
            out.push_back({std::string("planner") + (inverse ? " inv" : " fwd") +
                               (in_place ? " in-place" : ""),
                           planner::plan(n, inverse, in_place), inverse, in_place});
        }
    }
    if (n == 1) {
        return out;
    }
    std::vector<std::vector<unsigned>> orders;
    for (auto order : {planner::greedy_desc(n), planner::greedy_asc(n), planner::primes_asc(n)}) {
        if (std::find(orders.begin(), orders.end(), order) == orders.end()) {
            orders.push_back(order);
        }
    }
    for (const auto &order : orders) {
        std::string radices;
        for (unsigned r : order) {
            radices += (radices.empty() ? "" : "x") + std::to_string(r);
        }
        for (auto tw : {planner::twiddles::dit, planner::twiddles::dif}) {
            for (bool inverse : {false, true}) {
                for (int placement = 0; placement < 3; ++placement) {
                    planner::stockham_options opt;
                    opt.tw = tw;
                    opt.inverse = inverse;
                    opt.in_place = placement != 0;
                    opt.odd =
                        placement == 2 ? planner::odd_last::copy : planner::odd_last::in_place;
                    if (placement == 2 && order.size() % 2 == 0) {
                        continue; // the odd-k ending only differs for odd k
                    }
                    out.push_back({radices + (tw == planner::twiddles::dit ? " dit" : " dif") +
                                       (inverse ? " inv" : " fwd") +
                                       (placement == 0   ? ""
                                        : placement == 1 ? " in-place"
                                                         : " in-place+copy"),
                                   planner::stockham(n, order, opt), inverse, opt.in_place});
                }
            }
        }
    }
    return out;
}

// Checks every variant of length n against the bound; returns the worst error as a fraction of
// it, and names the variant and input.
double check_length(std::uint64_t n, std::string &worst_name)
{
    const double bound = ref::error_bound(planner::accuracy_depth(n));
    const std::vector<ref::vec> inputs = ref::accuracy_inputs(n);
    std::vector<ref::vec_dd> refs;
    for (const ref::vec &x : inputs) {
        refs.push_back(ref::dft_naive(x, -1));
    }
    double worst = 0;
    for (const variant &v : variants(n)) {
        SCOPED_TRACE("n " + std::to_string(n) + " " + v.name);
        test::loaded_plan lp(format::serialize(v.plan));
        EXPECT_EQ(lp.status(), FCP_OK) << fcp_status_name(lp.status());
        if (lp.status() != FCP_OK) {
            continue;
        }
        const std::uint32_t flags = fcp_plan_flags(lp.get());
        EXPECT_EQ((flags & FCP_PLAN_INVERSE) != 0, v.inverse);
        EXPECT_EQ((flags & FCP_PLAN_IN_PLACE) != 0, v.in_place);
        if (((flags & FCP_PLAN_INVERSE) != 0) != v.inverse ||
            ((flags & FCP_PLAN_IN_PLACE) != 0) != v.in_place) {
            continue;
        }
        const bool inverse = v.inverse;
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            const ref::vec y = lp.run(inverse ? conj(inputs[i]) : inputs[i]);
            const double err = ref::rel_error(y, inverse ? conj(refs[i]) : refs[i]);
            EXPECT_LE(err, bound) << "input " << i;
            if (err / (bound > 0 ? bound : 1) > worst) {
                worst = err / (bound > 0 ? bound : 1);
                worst_name =
                    "n " + std::to_string(n) + " " + v.name + " input " + std::to_string(i);
            }
        }
    }
    return worst;
}

class SevenSmooth : public ::testing::TestWithParam<std::uint64_t> {};

TEST_P(SevenSmooth, WithinTheErrorBound)
{
    std::string worst_name;
    const double worst = check_length(GetParam(), worst_name);
    RecordProperty("worst_fraction_of_bound", std::to_string(worst));
    RecordProperty("worst_variant", worst_name);
}

INSTANTIATE_TEST_SUITE_P(Exit, SevenSmooth, ::testing::ValuesIn(smooth_lengths_except_test(4096)),
                         [](const ::testing::TestParamInfo<std::uint64_t> &info) {
                             return "n" + std::to_string(info.param);
                         });

// The test lengths, all in this one case.
TEST(Exit, TestLengthsWithinTheErrorBound)
{
    double worst = 0;
    std::string worst_name;
    for (std::uint64_t n : smooth_test_lengths(4096)) {
        std::string name;
        const double w = check_length(n, name);
        if (w > worst) {
            worst = w;
            worst_name = name;
        }
    }
    RecordProperty("worst_fraction_of_bound", std::to_string(worst));
    RecordProperty("worst_variant", worst_name);
}

TEST(SevenSmoothSet, HasAllTwoHundredFortyEightLengths)
{
    EXPECT_EQ(smooth_lengths(4096).size(), 248u);
}

// 54 of the 248 are test lengths (36 testA, 18 testB). None of them may have a case of its own.
TEST(SevenSmoothSet, TestLengthsRunTogetherNotOnePerCase)
{
    EXPECT_EQ(smooth_test_lengths(4096).size(), 54u);
    EXPECT_EQ(smooth_lengths_except_test(4096).size(), 248u - 54u);
    for (std::uint64_t n : smooth_lengths_except_test(4096)) {
        EXPECT_EQ(prereg_test_lengths().count(n), 0u) << n;
    }
    EXPECT_EQ(prereg_test_lengths().count(9), 1u);    // testA
    EXPECT_EQ(prereg_test_lengths().count(8), 1u);    // testB
    EXPECT_EQ(prereg_test_lengths().count(4096), 1u); // testB
}

} // namespace
