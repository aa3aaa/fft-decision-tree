// M1's exit criterion: every 7-smooth N <= 4096 within the hard error bound
// ||yhat - y||_2 / ||y||_2 <= 8*u*L (docs/plan.md section 3), against the naive double-double
// DFT on the four pre-registered accuracy inputs (docs/prereg.md section 4).
//
// One test per N, so each stays well inside ctest's timeout. For each N it runs the planner's own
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

struct variant {
    std::string name;
    format::plan plan;
};

std::vector<variant> variants(std::uint64_t n)
{
    std::vector<variant> out;
    for (bool inverse : {false, true}) {
        for (bool in_place : {false, true}) {
            out.push_back({std::string("planner") + (inverse ? " inv" : " fwd") +
                               (in_place ? " in-place" : ""),
                           planner::plan(n, inverse, in_place)});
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
                                   planner::stockham(n, order, opt)});
                }
            }
        }
    }
    return out;
}

class SevenSmooth : public ::testing::TestWithParam<std::uint64_t> {};

TEST_P(SevenSmooth, WithinTheErrorBound)
{
    const std::uint64_t n = GetParam();
    const double bound = ref::error_bound(planner::accuracy_depth(n));
    const std::vector<ref::vec> inputs = ref::accuracy_inputs(n);
    std::vector<ref::vec_dd> refs;
    for (const ref::vec &x : inputs) {
        refs.push_back(ref::dft_naive(x, -1));
    }
    double worst = 0;
    std::string worst_name;
    for (const variant &v : variants(n)) {
        SCOPED_TRACE(v.name);
        test::loaded_plan lp(format::serialize(v.plan));
        ASSERT_EQ(lp.status(), FCP_OK) << fcp_status_name(lp.status());
        const bool inverse = (fcp_plan_flags(lp.get()) & FCP_PLAN_INVERSE) != 0;
        for (std::size_t i = 0; i < inputs.size(); ++i) {
            const ref::vec y = lp.run(inverse ? conj(inputs[i]) : inputs[i]);
            const double err = ref::rel_error(y, inverse ? conj(refs[i]) : refs[i]);
            EXPECT_LE(err, bound) << "input " << i;
            if (err / (bound > 0 ? bound : 1) > worst) {
                worst = err / (bound > 0 ? bound : 1);
                worst_name = v.name + " input " + std::to_string(i);
            }
        }
    }
    RecordProperty("worst_fraction_of_bound", std::to_string(worst));
    RecordProperty("worst_variant", worst_name);
}

INSTANTIATE_TEST_SUITE_P(Exit, SevenSmooth, ::testing::ValuesIn(smooth_lengths(4096)),
                         [](const ::testing::TestParamInfo<std::uint64_t> &info) {
                             return "n" + std::to_string(info.param);
                         });

TEST(SevenSmoothSet, HasAllTwoHundredFortyEightLengths)
{
    EXPECT_EQ(smooth_lengths(4096).size(), 248u);
}

} // namespace
