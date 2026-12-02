// Property tests of the planner's plans run by the core (docs/plan.md section 6, item 10).
//
// Hand-rolled: each property draws cases from SplitMix64, a case being a 7-smooth n <= 4096 that is
// no test length (docs/prereg.md section 2) and a seed that picks the plan variant (radix order,
// DIT or DIF, placement, odd-k ending) and the random inputs. A failing case is shrunk toward a
// smaller n (same seed) and then toward unit impulses, and the failure names the case so it
// replays (a test length is refused, since a replay is a run of one length):
//     FCP_PROP_SEED=<base seed>       run every property from another base seed
//     FCP_PROP_CASES=<count>          cases per property (default per property)
//     FCP_PROP_CASE=<n>:<seed>[:<j>]  run only this case (impulse at j when given)
//
// Every bound is derived from the per-transform bound e = 8*u*L (the hard bound the exit test
// checks for every n), plus the rounding of the few operations the property itself does.
#include "fcp/fcp.h"
#include "fcp/plan.hpp"
#include "fcp/planner.hpp"
#include "plan_runner.hpp"
#include "prereg_lengths.hpp"
#include "reference.hpp"
#include "rng.hpp"

#include <gtest/gtest-spi.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace {

using namespace fcp;
using cplx = std::complex<double>;
constexpr double kU = 0x1p-53;

// The 7-smooth n <= 4096 that are not test lengths.
const std::vector<std::uint64_t> &lengths()
{
    static const std::vector<std::uint64_t> all = [] {
        std::vector<std::uint64_t> v;
        for (std::uint64_t n = 1; n <= 4096; ++n) {
            if (planner::is_smooth7(n) && !prereg::is_test_length(n)) {
                v.push_back(n);
            }
        }
        return v;
    }();
    return all;
}

std::uint64_t env_u64(const char *name, std::uint64_t fallback)
{
    const char *s = std::getenv(name);
    return s != nullptr ? std::strtoull(s, nullptr, 0) : fallback;
}

// ---- Cases -----------------------------------------------------------------------------------

struct pcase {
    std::uint64_t n = 1;
    std::uint64_t seed = 0;
    std::int64_t impulse = -1; // >= 0: the inputs are unit impulses at impulse, impulse + 1, ...

    std::string str() const
    {
        std::ostringstream o;
        o << n << ":0x" << std::hex << seed << std::dec;
        if (impulse >= 0) {
            o << ":" << impulse;
        }
        return o.str();
    }
};

// The plan of a case in one direction: the variant comes from the seed, so the forward and
// inverse plans of one case share radix order, twiddle form and placement.
format::plan case_plan(const pcase &c, bool inverse)
{
    ref::SplitMix64 rng(c.seed ^ 0x9E3779B97F4A7C15ULL);
    const std::uint64_t bits = rng.next();
    const bool in_place = (bits & 1) != 0;
    if (c.n == 1) {
        return planner::plan(1, inverse, in_place);
    }
    std::vector<std::vector<unsigned>> orders;
    for (auto o : {planner::greedy_desc(c.n), planner::greedy_asc(c.n), planner::primes_asc(c.n)}) {
        if (std::find(orders.begin(), orders.end(), o) == orders.end()) {
            orders.push_back(o);
        }
    }
    planner::stockham_options opt;
    opt.inverse = inverse;
    opt.in_place = in_place;
    opt.tw = (bits & 2) != 0 ? planner::twiddles::dif : planner::twiddles::dit;
    opt.odd = (bits & 4) != 0 ? planner::odd_last::copy : planner::odd_last::in_place;
    return planner::stockham(c.n, orders[(bits >> 8) % orders.size()], opt);
}

ref::vec run(const pcase &c, bool inverse, const ref::vec &x)
{
    test::loaded_plan lp(format::serialize(case_plan(c, inverse)));
    return lp.run(x);
}

// Input `which` of a case: random in [-1, 1)^2, or a unit impulse (real when `real`).
ref::vec input(const pcase &c, int which, bool real = false)
{
    const std::size_t n = static_cast<std::size_t>(c.n);
    ref::vec x{std::vector<double>(n, 0.0), std::vector<double>(n, 0.0)};
    if (c.impulse >= 0) {
        x.re[(static_cast<std::size_t>(c.impulse) + static_cast<std::size_t>(which)) % n] = 1.0;
        return x;
    }
    ref::SplitMix64 rng(c.seed + 0x1000 * static_cast<std::uint64_t>(which + 1));
    for (std::size_t j = 0; j < n; ++j) {
        x.re[j] = ref::uniform_pm1(rng.next());
        x.im[j] = real ? 0.0 : ref::uniform_pm1(rng.next());
    }
    return x;
}

// ---- Norms, in double-double so they carry no error worth counting --------------------------

double norm(const ref::vec &x)
{
    ref::dd s{};
    for (std::size_t j = 0; j < x.re.size(); ++j) {
        s = ref::add(s, ref::two_prod(x.re[j], x.re[j]));
        s = ref::add(s, ref::two_prod(x.im[j], x.im[j]));
    }
    return std::sqrt(ref::to_double(s));
}

// ||a - b||: each difference is rounded once (relative error u of the difference itself).
double diff(const ref::vec &a, const ref::vec &b)
{
    ref::vec d{std::vector<double>(a.re.size()), std::vector<double>(a.re.size())};
    for (std::size_t j = 0; j < a.re.size(); ++j) {
        d.re[j] = a.re[j] - b.re[j];
        d.im[j] = a.im[j] - b.im[j];
    }
    return norm(d);
}

cplx at(const ref::vec &x, std::size_t j)
{
    return {x.re[j], x.im[j]};
}
void put(ref::vec &x, std::size_t j, cplx v)
{
    x.re[j] = v.real();
    x.im[j] = v.imag();
}

// exp(sign * 2*pi*i * m/n) from the reference, rounded to double.
cplx root(std::uint64_t m, std::uint64_t n, int sign)
{
    const ref::cis_dd w = ref::cis(m % n, n);
    const double s = ref::to_double(w.s);
    return {ref::to_double(w.c), sign < 0 ? -s : s};
}

double e_of(std::uint64_t n)
{
    return ref::error_bound(planner::accuracy_depth(n));
}

std::string fail(double got, double bound)
{
    std::ostringstream o;
    o.precision(3);
    o << "error " << got << " > bound " << bound;
    return o.str();
}

// ---- The runner ------------------------------------------------------------------------------

using check_fn = std::function<std::string(const pcase &)>; // "" when the case passes

std::uint64_t fnv1a(const char *s)
{
    std::uint64_t h = 0xCBF29CE484222325ULL;
    for (; *s != '\0'; ++s) {
        h = (h ^ static_cast<unsigned char>(*s)) * 0x100000001B3ULL;
    }
    return h;
}

void run_property(const char *name, const check_fn &check, std::uint64_t default_cases,
                  std::uint64_t max_n = 4096)
{
    if (const char *one = std::getenv("FCP_PROP_CASE")) {
        pcase c;
        char *p = nullptr;
        c.n = std::strtoull(one, &p, 0);
        prereg::require_non_test(c.n);
        c.seed = (p != nullptr && *p == ':') ? std::strtoull(p + 1, &p, 0) : 0;
        c.impulse = (p != nullptr && *p == ':') ? std::strtoll(p + 1, nullptr, 0) : -1;
        const std::string why = check(c);
        EXPECT_TRUE(why.empty()) << name << " at " << c.str() << ": " << why;
        return;
    }
    const std::uint64_t base = env_u64("FCP_PROP_SEED", 0x4643505052505431ULL); // 'FCPPRPT1'
    const std::uint64_t count = env_u64("FCP_PROP_CASES", default_cases);
    std::vector<std::uint64_t> ns;
    for (std::uint64_t n : lengths()) {
        if (n <= max_n) {
            ns.push_back(n);
        }
    }
    ref::SplitMix64 rng(base ^ fnv1a(name));
    for (std::uint64_t i = 0; i < count; ++i) {
        pcase c;
        c.n = ns[static_cast<std::size_t>(rng.below(ns.size()))];
        c.seed = rng.next();
        std::string why = check(c);
        if (why.empty()) {
            continue;
        }
        // Shrink: the smallest n that fails with the same seed, then the first impulse that does.
        pcase best = c;
        for (std::uint64_t n : ns) {
            if (n >= best.n) {
                break;
            }
            pcase s = c;
            s.n = n;
            if (std::string w = check(s); !w.empty()) {
                best = s;
                why = w;
                break;
            }
        }
        for (std::uint64_t j = 0; j < best.n; ++j) {
            pcase s = best;
            s.impulse = static_cast<std::int64_t>(j);
            if (std::string w = check(s); !w.empty()) {
                best = s;
                why = w;
                break;
            }
        }
        ADD_FAILURE() << name << " fails at case " << i << " (" << c.str() << "), shrunk to "
                      << best.str() << ": " << why << "\n  replay: FCP_PROP_CASE=" << best.str()
                      << "   (base seed FCP_PROP_SEED=0x" << std::hex << base << ")";
        return;
    }
}

// ---- Properties ------------------------------------------------------------------------------

TEST(Property, HardErrorBound)
{
    run_property(
        "bound",
        [](const pcase &c) -> std::string {
            const bool inverse = (c.seed >> 63) != 0;
            const ref::vec x = input(c, 0);
            const ref::vec y = run(c, inverse, x);
            const double err = ref::rel_error(y, ref::dft_naive(x, inverse ? 1 : -1));
            return err <= e_of(c.n) ? "" : fail(err, e_of(c.n));
        },
        60, 2048);
}

TEST(Property, Linearity)
{
    run_property(
        "linearity",
        [](const pcase &c) -> std::string {
            const bool inverse = (c.seed >> 63) != 0;
            ref::SplitMix64 rng(c.seed ^ 0xA1FA);
            const cplx alpha(ref::uniform_pm1(rng.next()), ref::uniform_pm1(rng.next()));
            const cplx beta(ref::uniform_pm1(rng.next()), ref::uniform_pm1(rng.next()));
            const ref::vec x = input(c, 0);
            const ref::vec y = input(c, 1);
            ref::vec z = x;
            for (std::size_t j = 0; j < z.re.size(); ++j) {
                put(z, j, alpha * at(x, j) + beta * at(y, j));
            }
            const ref::vec px = run(c, inverse, x);
            const ref::vec py = run(c, inverse, y);
            const ref::vec pz = run(c, inverse, z);
            ref::vec comb = px;
            for (std::size_t k = 0; k < comb.re.size(); ++k) {
                put(comb, k, alpha * at(px, k) + beta * at(py, k));
            }
            const double scale = std::abs(alpha) * norm(px) + std::abs(beta) * norm(py);
            const double bound = (2 * e_of(c.n) + 8 * kU) * scale;
            const double got = diff(pz, comb);
            return got <= bound ? "" : fail(got, bound);
        },
        120);
}

TEST(Property, Parseval)
{
    run_property(
        "parseval",
        [](const pcase &c) -> std::string {
            const bool inverse = (c.seed >> 63) != 0;
            const ref::vec x = input(c, 0);
            const double want = std::sqrt(static_cast<double>(c.n)) * norm(x);
            const double got = std::abs(norm(run(c, inverse, x)) / want - 1.0);
            const double bound = e_of(c.n) + 4 * kU;
            return got <= bound ? "" : fail(got, bound);
        },
        200);
}

// x'_j = x_{j-s}: X'_k = X_k * w^(s*k), w the plan's root of unity.
TEST(Property, ShiftTheorem)
{
    run_property(
        "shift",
        [](const pcase &c) -> std::string {
            const bool inverse = (c.seed >> 63) != 0;
            const int sign = inverse ? 1 : -1;
            const std::size_t n = static_cast<std::size_t>(c.n);
            const std::size_t s = static_cast<std::size_t>(c.seed % c.n);
            const ref::vec x = input(c, 0);
            ref::vec xs = x;
            for (std::size_t j = 0; j < n; ++j) {
                put(xs, (j + s) % n, at(x, j));
            }
            const ref::vec px = run(c, inverse, x);
            ref::vec want = px;
            for (std::size_t k = 0; k < n; ++k) {
                put(want, k, at(px, k) * root(std::uint64_t{s} * k, c.n, sign));
            }
            const double bound = (2 * e_of(c.n) + 4 * kU) * norm(px);
            const double got = diff(run(c, inverse, xs), want);
            return got <= bound ? "" : fail(got, bound);
        },
        150);
}

// x'_j = x_j * w^(-s*j): X'_k = X_{k-s}.
TEST(Property, ModulationTheorem)
{
    run_property(
        "modulation",
        [](const pcase &c) -> std::string {
            const bool inverse = (c.seed >> 63) != 0;
            const int sign = inverse ? 1 : -1;
            const std::size_t n = static_cast<std::size_t>(c.n);
            const std::size_t s = static_cast<std::size_t>(c.seed % c.n);
            const ref::vec x = input(c, 0);
            ref::vec xm = x;
            for (std::size_t j = 0; j < n; ++j) {
                put(xm, j, at(x, j) * root(std::uint64_t{s} * j, c.n, -sign));
            }
            const ref::vec px = run(c, inverse, x);
            ref::vec want = px;
            for (std::size_t k = 0; k < n; ++k) {
                put(want, (k + s) % n, at(px, k));
            }
            const double bound = (2 * e_of(c.n) + 4 * kU) * norm(px);
            const double got = diff(run(c, inverse, xm), want);
            return got <= bound ? "" : fail(got, bound);
        },
        150);
}

// Real x: X_{-k} = conj(X_k).
TEST(Property, ConjugateSymmetry)
{
    run_property(
        "conjugate-symmetry",
        [](const pcase &c) -> std::string {
            const bool inverse = (c.seed >> 63) != 0;
            const std::size_t n = static_cast<std::size_t>(c.n);
            const ref::vec px = run(c, inverse, input(c, 0, true));
            ref::vec mirror = px;
            for (std::size_t k = 0; k < n; ++k) {
                put(mirror, (n - k) % n, std::conj(at(px, k)));
            }
            const double bound = (2 * e_of(c.n) + 2 * kU) * norm(px);
            const double got = diff(px, mirror);
            return got <= bound ? "" : fail(got, bound);
        },
        150);
}

// inverse(forward(x)) = n*x (the transforms are unnormalised).
TEST(Property, InverseRoundTrip)
{
    run_property(
        "round-trip",
        [](const pcase &c) -> std::string {
            const ref::vec x = input(c, 0);
            const ref::vec y = run(c, true, run(c, false, x));
            ref::vec nx = x;
            const double nd = static_cast<double>(c.n);
            for (std::size_t j = 0; j < nx.re.size(); ++j) {
                nx.re[j] *= nd;
                nx.im[j] *= nd;
            }
            const double bound = (2 * e_of(c.n) + 4 * kU) * norm(nx);
            const double got = diff(y, nx);
            return got <= bound ? "" : fail(got, bound);
        },
        200);
}

// OUT and the work area filled with two different NaN patterns give bit-identical output, so no
// op reads memory before an op wrote it (the fuzz monitor's check, on the planner's plans).
TEST(Property, GarbageScratchGivesBitIdenticalOutput)
{
    run_property(
        "garbage-scratch",
        [](const pcase &c) -> std::string {
            const bool inverse = (c.seed >> 63) != 0;
            test::loaded_plan lp(format::serialize(case_plan(c, inverse)));
            const ref::vec x = input(c, 0);
            const ref::vec a = lp.run(x, test::nan_fill(0xA11CE));
            const ref::vec b = lp.run(x, test::nan_fill(0xB0B));
            const std::size_t bytes = a.re.size() * sizeof(double);
            if (std::memcmp(a.re.data(), b.re.data(), bytes) != 0 ||
                std::memcmp(a.im.data(), b.im.data(), bytes) != 0) {
                return "outputs differ between fills";
            }
            for (std::size_t k = 0; k < a.re.size(); ++k) {
                if (!std::isfinite(a.re[k]) || !std::isfinite(a.im[k])) {
                    return "output " + std::to_string(k) + " is not finite";
                }
            }
            return "";
        },
        200);
}

// serialize -> parse gives the plan back, serialize again gives the same bytes, and the core
// loads them.
TEST(Property, SerializeParseSerialize)
{
    run_property(
        "serialize",
        [](const pcase &c) -> std::string {
            const format::plan p = case_plan(c, (c.seed >> 63) != 0);
            const std::vector<std::uint8_t> blob = format::serialize(p);
            const format::plan q = format::parse(blob);
            if (!(q == p)) {
                return "parse(serialize(p)) != p";
            }
            if (format::serialize(q) != blob) {
                return "serialize(parse(blob)) != blob";
            }
            test::loaded_plan lp(blob);
            if (lp.status() != FCP_OK) {
                return std::string("fcp_load: ") + fcp_status_name(lp.status());
            }
            return "";
        },
        300);
}

// The shrinker reaches a small case: a property that fails for every n >= 12 is reported at the
// smallest such n in the case list, and at impulse 0. A null control for the runner itself.
TEST(Property, ShrinkerFindsTheSmallestFailingCase)
{
    ::testing::TestPartResultArray failures;
    {
        ::testing::ScopedFakeTestPartResultReporter reporter(
            ::testing::ScopedFakeTestPartResultReporter::INTERCEPT_ONLY_CURRENT_THREAD, &failures);
        run_property(
            "control", [](const pcase &c) -> std::string { return c.n >= 12 ? "planted" : ""; },
            50);
    }
    ASSERT_EQ(failures.size(), 1);
    const std::string msg = failures.GetTestPartResult(0).message();
    EXPECT_NE(msg.find("shrunk to 12:"), std::string::npos) << msg;
    EXPECT_NE(msg.find(":0   ("), std::string::npos) << msg;
}

// No case is drawn for a test length (docs/prereg.md section 2), and FCP_PROP_CASE takes none: a
// property plans one length at a time, and only the exit sweep's one case runs those.
TEST(Property, NoCaseIsATestLength)
{
    std::size_t drawn = 0;
    std::size_t test = 0;
    run_property(
        "no-test-length",
        [&](const pcase &c) -> std::string {
            ++drawn;
            test += prereg::is_test_length(c.n) ? 1 : 0;
            return "";
        },
        2000);
    EXPECT_GT(drawn, 0u);
    EXPECT_EQ(test, 0u);

    ASSERT_EQ(::setenv("FCP_PROP_CASE", "8:0", 1), 0); // testB
    std::size_t checked = 0;
    EXPECT_THROW(run_property(
                     "refused",
                     [&](const pcase &) -> std::string {
                         ++checked;
                         return "";
                     },
                     1),
                 std::logic_error);
    ::unsetenv("FCP_PROP_CASE");
    EXPECT_EQ(checked, 0u);
}

// ---- Every plan for n <= 64 ------------------------------------------------------------------

// Every ordered factorisation of n into fixed radices.
void factorisations(std::uint64_t n, std::vector<unsigned> &prefix,
                    std::vector<std::vector<unsigned>> &out)
{
    if (n == 1) {
        out.push_back(prefix);
        return;
    }
    for (unsigned r : {2u, 3u, 4u, 5u, 7u, 8u, 16u}) {
        if (n % r == 0) {
            prefix.push_back(r);
            factorisations(n / r, prefix, out);
            prefix.pop_back();
        }
    }
}

// Every Stockham plan the lowering can build for each 7-smooth n <= 64: every radix order, DIT
// and DIF, every placement and odd-k ending, the GENERIC variant of the twiddle-free pass, both
// directions, on the four accuracy inputs.
TEST(Property, EveryPlanUpToSixtyFourWithinTheBound)
{
    std::size_t plans = 0;
    for (std::uint64_t n : lengths()) {
        if (n < 2 || n > 64) {
            continue;
        }
        const double bound = e_of(n);
        const std::vector<ref::vec> inputs = ref::accuracy_inputs(n);
        std::vector<ref::vec_dd> fwd;
        std::vector<ref::vec_dd> inv;
        for (const ref::vec &x : inputs) {
            fwd.push_back(ref::dft_naive(x, -1));
            inv.push_back(ref::dft_naive(x, 1));
        }
        std::vector<unsigned> prefix;
        std::vector<std::vector<unsigned>> orders;
        factorisations(n, prefix, orders);
        for (const auto &order : orders) {
            for (int bits = 0; bits < 32; ++bits) {
                planner::stockham_options opt;
                opt.inverse = (bits & 1) != 0;
                opt.in_place = (bits & 2) != 0;
                opt.tw = (bits & 4) != 0 ? planner::twiddles::dif : planner::twiddles::dit;
                opt.odd = (bits & 8) != 0 ? planner::odd_last::copy : planner::odd_last::in_place;
                opt.generic_pass = (bits & 16) != 0;
                if ((bits & 8) != 0 && (!opt.in_place || order.size() % 2 == 0)) {
                    continue; // the same plan as without the copy ending
                }
                std::string name =
                    "n " + std::to_string(n) + " bits " + std::to_string(bits) + " order";
                for (unsigned r : order) {
                    name += " " + std::to_string(r);
                }
                SCOPED_TRACE(name);
                test::loaded_plan lp(format::serialize(planner::stockham(n, order, opt)));
                ASSERT_EQ(lp.status(), FCP_OK) << fcp_status_name(lp.status());
                for (std::size_t i = 0; i < inputs.size(); ++i) {
                    const double err =
                        ref::rel_error(lp.run(inputs[i]), opt.inverse ? inv[i] : fwd[i]);
                    ASSERT_LE(err, bound) << "input " << i;
                }
                ++plans;
            }
        }
    }
    RecordProperty("plans", std::to_string(plans));
    EXPECT_GT(plans, 1000u);
}

} // namespace
