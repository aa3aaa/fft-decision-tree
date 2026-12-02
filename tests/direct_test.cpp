// The direct DFT plan (fcp/planner/direct.hpp; docs/plan.md section 3, candidate 2): one GENERIC
// DFT op of radix n, the fixed radices included, and one COPY for n = 1. Each plan is loaded with
// fcp_load, its flags checked against the request, and its output checked against the
// double-double reference within 8*u*ceil(log2 n) on the four pre-registered inputs. It is the
// first check of the GENERIC op at radices outside {2, 3, 4, 5, 7, 8, 16} through the C++
// planner.
//
// The test lengths up to 64 (docs/prereg.md section 2) are not here: the one aggregate case of
// the exit sweep (exit_test.cpp) runs them. This case takes every other n in [1, 64], filtered
// through the table, and reports its failures once, at the end.
#include "fcp/fcp.h"
#include "fcp/plan.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/direct.hpp"
#include "plan_runner.hpp"
#include "prereg_lengths.hpp"
#include "reference.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace fcp;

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

unsigned ceil_log2(std::uint64_t n)
{
    unsigned L = 0;
    while ((std::uint64_t{1} << L) < n) {
        ++L;
    }
    return L;
}

// What direct(n) must be, apart from its numbers: two buffers and no work area; one op, a
// GENERIC DFT of radix n (n >= 2) or a COPY (n = 1); reading IN, or buffer 1 in place; writing
// OUT; for the DFT, AUX the roots omega_n^m of the plan's direction.
std::string shape_error(const format::plan &p, std::uint64_t n, bool inverse, bool in_place)
{
    if (p.n != n || p.buffers.size() != 2 || p.work_elems != 0 || p.ops.size() != 1) {
        return "not one op on IN and OUT";
    }
    const format::op &o = p.ops[0];
    const std::uint8_t src = in_place ? format::kOutId : format::kInId;
    if (o.ndims != 0 || o.dst.kind != format::kSlotAffine || o.dst.target != format::kOutId ||
        o.src.kind != format::kSlotAffine || o.src.target != src) {
        return "slots";
    }
    if (n == 1) {
        return o.opcode == format::kOpCopy && p.tables.empty() ? "" : "not a COPY";
    }
    if (o.opcode != format::kOpDft || o.radix != n || o.op_flags != format::kDftGeneric ||
        o.dst.inner != 1 || o.src.inner != 1 || o.aux.kind != format::kSlotAffine ||
        p.tables.size() != 1 || o.aux.target != 0) {
        return "not one GENERIC DFT of radix n";
    }
    const format::table &t = p.tables[0];
    if (t.kind != format::kTabComplex || t.re.size() != n) {
        return "roots table";
    }
    for (std::uint64_t m = 0; m < n; ++m) {
        const std::complex<double> w = planner::omega(n, m, inverse);
        if (t.re[m] != w.real() || t.im[m] != w.imag()) {
            return "root " + std::to_string(m);
        }
    }
    return "";
}

TEST(Direct, EveryNonTestLengthUpTo64WithinTheBound)
{
    std::vector<std::uint64_t> ns;
    for (std::uint64_t n = 1; n <= 64; ++n) {
        if (!fcp::prereg::is_test_length(n)) {
            ns.push_back(n);
        }
    }
    EXPECT_EQ(ns.size(), 38u); // 64 minus the 26 test lengths up to 64
    std::vector<std::string> failures;
    std::size_t plans = 0;
    double worst = 0;
    for (std::uint64_t n : ns) {
        const double bound = ref::error_bound(ceil_log2(n));
        const std::vector<ref::vec> inputs = ref::accuracy_inputs(n);
        const std::vector<ref::vec_dd> refs = ref::dft_naive_many(inputs, -1);
        for (bool inverse : {false, true}) {
            for (bool in_place : {false, true}) {
                const std::string name = "n " + std::to_string(n) + (inverse ? " inv" : " fwd") +
                                         (in_place ? " in-place" : "");
                format::plan p;
                try {
                    p = planner::direct(n, inverse, in_place);
                } catch (const std::exception &e) {
                    failures.push_back(name + ": " + e.what());
                    continue;
                }
                const std::string shape = shape_error(p, n, inverse, in_place);
                if (!shape.empty()) {
                    failures.push_back(name + ": " + shape);
                }
                test::loaded_plan lp(format::serialize(p));
                if (lp.status() != FCP_OK) {
                    failures.push_back(name + ": " + fcp_status_name(lp.status()));
                    continue;
                }
                const std::uint32_t flags = fcp_plan_flags(lp.get());
                if (((flags & FCP_PLAN_INVERSE) != 0) != inverse ||
                    ((flags & FCP_PLAN_IN_PLACE) != 0) != in_place) {
                    failures.push_back(name + ": flags " + std::to_string(flags));
                    continue;
                }
                ++plans;
                for (std::size_t i = 0; i < inputs.size(); ++i) {
                    const ref::vec y =
                        lp.run(inverse ? conj(inputs[i]) : inputs[i], test::nan_fill(0x44));
                    const double err = ref::rel_error(y, inverse ? conj(refs[i]) : refs[i]);
                    if (!(err <= bound)) {
                        failures.push_back(name + " input " + std::to_string(i) + ": error " +
                                           std::to_string(err) + " > " + std::to_string(bound));
                    }
                    if (bound > 0 && err / bound > worst) {
                        worst = err / bound;
                    }
                }
            }
        }
    }
    std::string all;
    for (const std::string &f : failures) {
        all += f + "\n";
    }
    EXPECT_TRUE(failures.empty()) << failures.size() << " failures:\n" << all;
    EXPECT_EQ(plans, 4 * ns.size());
    RecordProperty("worst_fraction_of_bound", std::to_string(worst));
}

TEST(Direct, RefusesLengthsOutsideOneTo64)
{
    for (std::uint64_t n : {0u, 65u}) {
        fcp::prereg::require_non_test(n);
    }
    EXPECT_THROW(planner::direct(0, false, false), std::invalid_argument);
    EXPECT_THROW(planner::direct(65, false, false), std::invalid_argument);
    EXPECT_THROW(planner::direct(65, true, true), std::invalid_argument);
}

} // namespace
