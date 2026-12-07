// The Stage A prior (bench/prior.hpp, docs/fit.md section 2) on made-up cases.tsv files: rows
// written with fcp_micro's own case_row::format(), times computed from a planted θ. Nothing is
// timed; the plans are Stage A's, whose lengths are train or unlisted lengths.
#include "prior.hpp"

#include "explain.hpp"
#include "features.hpp"
#include "micro.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcp::bench::prior {
namespace {

namespace pm = planner::model;

const length_table &table()
{
    return length_table::builtin();
}

// A plausible machine, ns per unit of each feature, so that every term carries some of a case's
// time. Only to make times with: the prior must give it back.
pm::theta planted()
{
    pm::theta t{};
    for (std::size_t f = 0; f < pm::kFeatures; ++f) {
        const std::string n(pm::features()[f].name);
        double v = 0;
        if (n.rfind("k.r", 0) == 0) {
            const double r = std::stod(n.substr(3));
            v = 0.3 * r * std::log2(r + 1) * (n.find("notw") != std::string::npos ? 1.0 : 1.4);
        } else if (n == "generic.terms") {
            v = 0.25;
        } else if (n == "generic.elems" || n == "conflict") {
            v = 1;
        } else if (n == "cmul" || n == "index") {
            v = 0.4;
        } else if (n == "cadd" || n == "stride.4") {
            v = 0.3;
        } else if (n == "op") {
            v = 15;
        } else if (n == "move") {
            v = 0.2;
        } else if (n == "calls") {
            v = 3;
        } else if (n == "scalar" || n == "stride.16") {
            v = 0.6;
        } else if (n == "staged") {
            v = 0.8;
        } else if (n == "index.far") {
            v = 1.5;
        } else if (n == "stride.2") {
            v = 0.1;
        } else if (n == "tlb") {
            v = 2;
        } else if (n == "bytes.l2") {
            v = 0.01;
        } else if (n == "bytes.dram") {
            v = 0.03;
        } else if (n == "table.bytes") {
            v = 0.005;
        } else if (n == "twiddle") {
            v = 0.3;
        }
        t[f] = 10 * v;
    }
    return t;
}

// A cases.tsv text for the grid: each case timed with T = φ · θ (machine loops 100 ns), except
// those in `missing` (missing) and `absent` (no row).
std::string cases_text(const pm::theta &theta, const std::set<std::string> &missing = {},
                       const std::set<std::string> &absent = {})
{
    std::string s = micro::case_row::header() + "\n";
    for (const micro::case_spec &c : micro::grid(table())) {
        if (absent.count(c.id) != 0) {
            continue;
        }
        micro::case_row r;
        r.spec = c;
        r.timed = true;
        r.m = 1;
        r.missing = missing.count(c.id) != 0;
        if (!r.missing) {
            r.T = 100;
            if (c.is_plan()) {
                r.T = pm::cost(theta, pm::features_of(pm::shapes_of(micro::plan_of(c)), {}));
            }
            r.T_unit = r.T / static_cast<double>(c.units);
        }
        s += r.format() + "\n";
    }
    return s;
}

prior_result prior_of(const std::string &text)
{
    std::istringstream in(text);
    return stage_a_prior(table(), parse_cases(in));
}

TEST(StageAPrior, StageADeterminesEveryCoefficient)
{
    const pm::theta t = planted();
    const prior_result r = prior_of(cases_text(t));
    EXPECT_EQ(r.cases, 759u);
    EXPECT_EQ(r.plan_cases, 723u);
    EXPECT_EQ(r.used, 723u);
    EXPECT_EQ(r.present, 759u);
    EXPECT_FALSE(r.incomplete);
    EXPECT_TRUE(r.left_out.empty());
    EXPECT_TRUE(r.fit.merges.empty());
    EXPECT_TRUE(r.fit.no_data.empty());
    // Every coefficient is in some case, and Stage A's design is well conditioned.
    for (std::size_t f = 0; f < pm::kFeatures; ++f) {
        EXPECT_GT(r.cases_with[f], 0u) << pm::features()[f].name;
    }
    EXPECT_LT(r.fit.condition_before, 100);
    // So the prior gives the planted θ back, up to cases.tsv's three decimals of T.
    for (std::size_t f = 0; f < pm::kFeatures; ++f) {
        EXPECT_NEAR(r.theta[f], t[f], 1e-4 * t[f]) << pm::features()[f].name;
    }
    EXPECT_LT(r.fit.rms_relative, 1e-5);
    // The θ file reads back.
    std::istringstream text(pm::theta_text(r.theta));
    EXPECT_EQ(pm::parse_theta(text), r.theta);
}

TEST(StageAPrior, MissingAndAbsentCasesAreLeftOut)
{
    const pm::theta t = planted();
    const std::vector<micro::case_spec> grid = micro::grid(table());
    std::set<std::string> missing{"bw.copy.n64", "chain.e3.k1"};
    std::set<std::string> absent{"bw.zero.n64", "clock.add"};
    const prior_result r = prior_of(cases_text(t, missing, absent));
    EXPECT_EQ(r.used, 720u);
    EXPECT_EQ(r.present, 755u);
    EXPECT_FALSE(r.incomplete);
    // In grid order.
    EXPECT_EQ(r.left_out, (std::vector<std::string>{"bw.copy.n64", "bw.zero.n64", "chain.e3.k1"}));
    for (std::size_t f = 0; f < pm::kFeatures; ++f) {
        EXPECT_NEAR(r.theta[f], t[f], 1e-4 * t[f]) << pm::features()[f].name;
    }

    // More than a quarter of the 759 cases not there: incomplete.
    std::set<std::string> many;
    for (std::size_t k = 0; k < grid.size() && many.size() < 190; ++k) {
        many.insert(grid[k].id);
    }
    EXPECT_TRUE(prior_of(cases_text(t, many)).incomplete);
    many.erase(many.begin());
    EXPECT_FALSE(prior_of(cases_text(t, many)).incomplete) << "189 of 759 is not over 25%";
}

TEST(StageAPrior, Refusals)
{
    const std::string good = cases_text(planted());
    const std::string header = good.substr(0, good.find('\n') + 1);
    const std::size_t first = good.find("\nbw.copy.n64\t") + 1;
    const std::string row = good.substr(first, good.find('\n', first) - first);

    std::istringstream bad_header("id\tT\n");
    EXPECT_THROW(parse_cases(bad_header), std::invalid_argument);
    std::istringstream short_row(header + "bw.copy.n64\t1\n");
    EXPECT_THROW(parse_cases(short_row), std::invalid_argument);

    // A row twice, an id not in the grid, a column that is not the grid's.
    EXPECT_THROW(prior_of(header + row + "\n" + row + "\n"), std::invalid_argument);
    std::string unknown = row;
    unknown.replace(0, unknown.find('\t'), "bw.copy.n63");
    EXPECT_THROW(prior_of(header + unknown + "\n"), std::invalid_argument);
    std::string other = row;
    const std::size_t at = other.find("\tbw.copy\t");
    ASSERT_NE(at, std::string::npos);
    other.replace(at, 9, "\tbw.zero\t");
    EXPECT_THROW(prior_of(header + other + "\n"), std::invalid_argument);

    // A timed row whose T is not a number above 0.
    std::vector<std::string> f;
    std::size_t pos = 0;
    for (;;) {
        const std::size_t tab = row.find('\t', pos);
        f.push_back(row.substr(pos, tab == std::string::npos ? std::string::npos : tab - pos));
        if (tab == std::string::npos) {
            break;
        }
        pos = tab + 1;
    }
    const std::size_t t_col = f.size() - 5; // T_ns: before T_unit_ns, cycles, instructions, status
    for (const char *bad : {"NA", "0", "-3", "1e400", "12x"}) {
        std::vector<std::string> g = f;
        g[t_col] = bad;
        std::string line;
        for (std::size_t k = 0; k < g.size(); ++k) {
            line += (k ? "\t" : "") + g[k];
        }
        EXPECT_THROW(prior_of(header + line + "\n"), std::invalid_argument) << bad;
    }
}

} // namespace
} // namespace fcp::bench::prior
