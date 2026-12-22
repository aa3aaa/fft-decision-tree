// fcp_fit (bench/fits.hpp): cells.tsv read back, the rows of a seed, B2_f and B1′-fit_f, and the
// refusals. Nothing is timed: the times are made up from a θ, and every plan is of a train length.
#include "fits.hpp"

#include "b2.hpp"
#include "explain.hpp"
#include "plan_space.hpp"
#include "rng.hpp"

#include "fcp/planner/b1prime.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/tree.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::bench;
namespace pm = fcp::planner::model;

const length_table &table()
{
    return length_table::builtin();
}

// Every k-th train length from lo, `count` of them.
std::vector<std::uint64_t> train_lengths_from(std::uint64_t lo, std::size_t count, std::size_t k)
{
    std::vector<std::uint64_t> out;
    std::size_t seen = 0;
    for (std::uint64_t n = lo; out.size() < count && n <= (std::uint64_t{1} << 20); ++n) {
        if (table().of(n) == split::train && seen++ % k == 0) {
            out.push_back(n);
        }
    }
    return out;
}

// Up to `per` plans of each n: B1′'s, then plans drawn uniformly from the plan space with a fixed
// seed, skipping those without a plan and repeats of a plan's bytes.
std::vector<stageb::plan_spec> sample(const std::vector<std::uint64_t> &ns, std::size_t per)
{
    planner::space::plan_space s;
    ref::SplitMix64 g(0x5445535446495431ULL);
    std::string text = "n\tid\ttree\n";
    for (const std::uint64_t n : ns) {
        EXPECT_EQ(table().of(n), split::train) << n;
        const planner::space::natural count = s.count(n, false);
        std::vector<std::vector<std::uint8_t>> seen;
        auto offer = [&](const planner::tree &t) {
            if (seen.size() >= per || !planner::lowerable(t, false)) {
                return;
            }
            std::vector<std::uint8_t> blob = format::serialize(planner::lower(t, false, false));
            if (std::find(seen.begin(), seen.end(), blob) != seen.end()) {
                return;
            }
            seen.push_back(std::move(blob));
            text += std::to_string(n) + "\tp" + std::to_string(seen.size()) + "\t" +
                    planner::to_text(t) + "\n";
        };
        offer(planner::b1prime_tree(n).chosen);
        for (int tries = 0; seen.size() < per && tries < 200; ++tries) {
            offer(s.at(n, false, planner::space::uniform_below(count, [&g] { return g.next(); })));
        }
    }
    std::istringstream in(text);
    return stageb::read_plans(in);
}

pm::theta made_up_theta()
{
    pm::theta t{};
    for (std::size_t k = 0; k < pm::kFeatures; ++k) {
        t[k] = 0.25 + 0.03 * static_cast<double>(k);
    }
    return t;
}

std::string g17(double v)
{
    char buf[40];
    std::snprintf(buf, sizeof buf, "%.17g", v);
    return buf;
}

// cells.tsv's text for the plans, each timed at θ's prediction (times `scale` for the k-th
// plan, when given), with the plans in `missing` written as missing.
std::string cells_text(const std::vector<stageb::plan_spec> &plans, const pm::theta &theta,
                       const std::vector<std::size_t> &missing = {})
{
    std::string s = stageb::cell_row::header() + "\n";
    for (std::size_t i = 0; i < plans.size(); ++i) {
        const stageb::plan_spec &p = plans[i];
        const bool gone = std::find(missing.begin(), missing.end(), i) != missing.end();
        const double T = pm::cost(theta, pm::features_of(pm::shapes_of(stageb::plan_of(p)), {}));
        s += std::to_string(p.n) + "\t" + p.id + "\t" + std::to_string(p.group) + "\t" +
             (gone ? "NA\tNA\tNA\tNA\tmissing\t" : "64\t" + g17(T) + "\t1\t2\ttimed\t") + p.tree +
             "\n";
    }
    return s;
}

std::vector<fits::cell_line> cells_of(const std::string &text)
{
    std::istringstream in(text);
    return fits::parse_cells(in);
}

TEST(Fits, CellsAreReadBack)
{
    const std::vector<stageb::plan_spec> plans = sample(train_lengths_from(8, 2, 1), 2);
    ASSERT_EQ(plans.size(), 4u);
    const std::vector<fits::cell_line> c = cells_of(cells_text(plans, made_up_theta(), {1}));
    ASSERT_EQ(c.size(), 4u);
    EXPECT_EQ(c[0].n, plans[0].n);
    EXPECT_EQ(c[0].id, plans[0].id);
    EXPECT_EQ(c[0].status, "timed");
    EXPECT_EQ(c[0].tree, plans[0].tree);
    EXPECT_EQ(c[1].status, "missing");
    EXPECT_EQ(c[1].t_ns, "NA");

    // A last line without its newline, as a killed run can leave, is dropped.
    const std::string torn = cells_text(plans, made_up_theta(), {1});
    EXPECT_EQ(cells_of(torn.substr(0, torn.size() - 1)).size(), 3u);

    EXPECT_THROW(cells_of(""), std::invalid_argument);
    EXPECT_THROW(cells_of("n\tid\n"), std::invalid_argument);
    EXPECT_THROW(cells_of(stageb::cell_row::header() + "\n12\tx\t0\n"), std::invalid_argument);
    EXPECT_THROW(cells_of(stageb::cell_row::header() + "\nx\tx\t0\t1\t2\t3\t4\ttimed\tt\n"),
                 std::invalid_argument);
}

TEST(Fits, TimesThatArePriorsPredictionGiveThePrior)
{
    // 24 of the shorter train lengths, 5 plans each. With every time exactly θ0's prediction,
    // θ0 has no error and no ridge cost, so both fits return it on what they fit.
    const std::vector<std::uint64_t> ns = train_lengths_from(8, 24, 3);
    ASSERT_EQ(ns.size(), 24u);
    const std::vector<stageb::plan_spec> plans = sample(ns, 5);
    ASSERT_EQ(stageb::groups_of(plans).size(), 24u);
    const pm::theta theta0 = made_up_theta();
    const std::vector<fits::cell_line> cells = cells_of(cells_text(plans, theta0));
    const fits::fit_pair r = fits::fit_seed(table(), 1, plans, cells, theta0);
    EXPECT_EQ(r.seed, 1);
    EXPECT_EQ(r.listed, plans.size());
    EXPECT_EQ(r.used, plans.size());
    EXPECT_EQ(r.lengths, 24u);
    EXPECT_FALSE(r.incomplete);
    EXPECT_TRUE(r.left_out.empty());
    EXPECT_LT(r.b2_fit.rms_relative, 1e-9);
    for (std::size_t k = 0; k < pm::kFeatures; ++k) {
        EXPECT_NEAR(r.b2[k], theta0[k], 1e-6 * theta0[k]) << pm::features()[k].name;
        if (pm::features()[k].b1prime_fit) {
            EXPECT_GE(r.b1fit[k], 0.0);
        } else {
            EXPECT_EQ(r.b1fit[k], 0.0) << pm::features()[k].name;
        }
    }
    // B1′-fit with every other coefficient already 0 is B2's problem again: it returns θ0 too.
    const pm::theta kept = pm::b1prime_fit_theta(theta0);
    const fits::fit_pair k =
        fits::fit_seed(table(), 2, plans, cells_of(cells_text(plans, kept)), kept);
    for (std::size_t f = 0; f < pm::kFeatures; ++f) {
        EXPECT_NEAR(k.b1fit[f], kept[f], 1e-6 * kept[f] + 1e-12) << pm::features()[f].name;
    }
    const std::string rep = fits::report(r, theta0);
    EXPECT_NE(rep.find("seed\t1\n"), std::string::npos);
    EXPECT_NE(rep.find("b2.lambda\t"), std::string::npos);
    EXPECT_NE(rep.find("b1fit.lambda\t"), std::string::npos);
    EXPECT_NE(rep.find("coefficient\tgroup\ttheta0_ns\tb2_ns\tb2_vif\tb1fit_ns\n"),
              std::string::npos);
}

TEST(Fits, MissingPlansAreLeftOutAndCounted)
{
    const std::vector<stageb::plan_spec> plans = sample(train_lengths_from(8, 8, 3), 4);
    ASSERT_EQ(plans.size(), 32u);
    const pm::theta theta0 = made_up_theta();
    const fits::fit_pair r =
        fits::fit_seed(table(), 1, plans, cells_of(cells_text(plans, theta0, {0, 5, 9})), theta0);
    EXPECT_EQ(r.used, 29u);
    ASSERT_EQ(r.left_out.size(), 3u);
    EXPECT_EQ(r.left_out[0], std::to_string(plans[0].n) + " " + plans[0].id);
    EXPECT_FALSE(r.incomplete);
    std::vector<std::size_t> many;
    for (std::size_t i = 0; i < 9; ++i) {
        many.push_back(3 * i);
    }
    EXPECT_TRUE(fits::fit_seed(table(), 1, plans, cells_of(cells_text(plans, theta0, many)), theta0)
                    .incomplete); // 9 of 32 left out: more than a quarter
}

TEST(Fits, Refusals)
{
    const std::vector<stageb::plan_spec> plans = sample(train_lengths_from(8, 4, 2), 3);
    const pm::theta theta0 = made_up_theta();
    const std::string good = cells_text(plans, theta0);
    const std::vector<fits::cell_line> cells = cells_of(good);
    EXPECT_NO_THROW(fits::fit_seed(table(), 3, plans, cells, theta0));
    EXPECT_THROW(fits::fit_seed(table(), 0, plans, cells, theta0), std::invalid_argument);
    EXPECT_THROW(fits::fit_seed(table(), 4, plans, cells, theta0), std::invalid_argument);
    // A plan cells.tsv does not have.
    std::vector<fits::cell_line> fewer(cells.begin() + 1, cells.end());
    EXPECT_THROW(fits::fit_seed(table(), 1, plans, fewer, theta0), std::invalid_argument);
    // A row twice.
    std::vector<fits::cell_line> twice = cells;
    twice.push_back(cells[0]);
    EXPECT_THROW(fits::fit_seed(table(), 1, plans, twice, theta0), std::invalid_argument);
    // Another tree under the same id.
    std::vector<fits::cell_line> other = cells;
    other[0].tree = plans[1].tree;
    EXPECT_THROW(fits::fit_seed(table(), 1, plans, other, theta0), std::invalid_argument);
    // A timed row without a time.
    std::vector<fits::cell_line> no_time = cells;
    no_time[0].t_ns = "NA";
    EXPECT_THROW(fits::fit_seed(table(), 1, plans, no_time, theta0), std::invalid_argument);
    no_time[0].t_ns = "-3";
    EXPECT_THROW(fits::fit_seed(table(), 1, plans, no_time, theta0), std::invalid_argument);
    // A list the timing tool would refuse: an id twice at one length.
    std::vector<stageb::plan_spec> dup = plans;
    dup[1].id = dup[0].id;
    EXPECT_THROW(fits::fit_seed(table(), 1, dup, cells, theta0), std::invalid_argument);
    // A vDSP entry point, which stageb times but which is no training plan: its own length (1024,
    // a train length above the sample's), timed.
    std::vector<stageb::plan_spec> with_vdsp = plans;
    ASSERT_LT(plans.back().n, 1024u);
    ASSERT_EQ(table().of(1024), split::train);
    with_vdsp.push_back({1024, "dft", "vdsp:dft", plans.back().group + 1});
    ASSERT_EQ(stageb::check_plans(table(), with_vdsp), "");
    std::vector<fits::cell_line> with_vdsp_cells = cells;
    with_vdsp_cells.push_back({1024, "dft", "1000", "timed", "vdsp:dft"});
    EXPECT_THROW(fits::fit_seed(table(), 1, with_vdsp, with_vdsp_cells, theta0),
                 std::invalid_argument);
    // One side of the bounds checks' cost, likewise.
    with_vdsp.back() = {1024, "run", "bounds:run stockham 1024 dit [8 8 8 2]",
                        with_vdsp.back().group};
    ASSERT_EQ(stageb::check_plans(table(), with_vdsp), "");
    with_vdsp_cells.back() = {1024, "run", "1000", "timed", with_vdsp.back().tree};
    EXPECT_THROW(fits::fit_seed(table(), 1, with_vdsp, with_vdsp_cells, theta0),
                 std::invalid_argument);
    // A prior that is not one.
    pm::theta bad = theta0;
    bad[0] = -1;
    EXPECT_THROW(fits::fit_seed(table(), 1, plans, cells, bad), std::invalid_argument);
}

} // namespace
