// The outcomes of docs/prereg.md section 6 (docs/outcomes.md): G with its interval and guard, the
// regret, Kendall τ_b, the prediction error, the per-length sign tests with Holm and their
// calibration on the twin, planning time and break-even calls, the breakdowns, and test-B's
// confirmation of G. Frozen at model-v1 with the rest of analysis/. It reads the tables that
// fcp_read makes from the ledgers; nothing here times anything.
//
// Sessions: one set of three, E1 to E3 (test-A) or T1 to T3 (test-B). Every mean is a sum in a
// fixed order divided by its count, the lengths taken in class order, ascending n.
#pragma once

#include "table.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <istream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace fcp::analysis::outcomes {

inline constexpr int kRounds = 31;
inline constexpr std::size_t kSets = 3; // sessions in a set
// Test-B's bootstrap in the difference G(test-B) - G(test-A), 'FCPBSTR2', and nothing else:
// test-B's own G, interval and guard use section 5's bootstrap, as test-A's do.
inline constexpr std::uint64_t kBootstrapSeedB = 0x4643504253545232ULL;
inline constexpr unsigned kAuditPlans = 64;

// The planners whose chosen plans are timed (docs/prereg.md section 3, "Candidates"), by their
// names in the plans table. vDSP is not one: it has no plan bytes and is never a candidate for the
// best (its cells have the key "vdsp").
enum planner : std::uint8_t {
    b0,
    b1,
    b1prime,
    b1fit_1,
    b1fit_2,
    b1fit_3,
    b2_1,
    b2_2,
    b2_3,
    b2minus,
    b3m,
    b4,
    kPlanners
};
inline constexpr std::array<std::string_view, kPlanners> kPlannerNames{
    "b0",   "b1",   "b1prime", "b1fit_1", "b1fit_2", "b1fit_3",
    "b2_1", "b2_2", "b2_3",    "b2minus", "b3m",     "b4"};

// ---- Input ---------------------------------------------------------------------------------

// A row of the plans table: n, class, role, key, order, predicted.
//   role:      a planner name, or audit_00 to audit_63;
//   key:       names the plan's bytes (equal keys, equal bytes), or "-" when the planner has no
//   plan
//              at n or its plan failed docs/prereg.md section 4 (the plan is then never timed);
//   order:     the plan's place, from 0, when n's plans are sorted by their bytes
//              lexicographically (the tie rule of the held-out best); NA with key "-";
//   predicted: B2_1's prediction for the plan, in ns, for B2_1's own plan and the audit plans
//              (τ_b and the prediction error); NA otherwise.
struct plan_row {
    std::uint64_t n = 0;
    std::string cls;
    std::string role;
    std::string key;
    int order = -1;
    double predicted = 0; // NaN when NA
};

// A row of the times table: n, session, key, then t01 to t31, each the time per transform of that
// round's accepted batch, in ns. key is a plan's key, "twin" or "vdsp". A missing cell is NA in all
// 31 columns; a cell not listed is missing too.
struct time_row {
    std::uint64_t n = 0;
    char set = 'E';  // 'E' or 'T'
    int session = 0; // 0 to 2
    std::string key;
    std::array<double, kRounds> t{}; // NaN when missing
};

std::vector<plan_row> parse_plans(std::istream &in);
std::vector<time_row> parse_times(std::istream &in);

// One timed cell: its 31 rounds and ln T, T their median (docs/prereg.md section 3).
struct cell {
    std::array<double, kRounds> t{};
    double ln_T = 0;
};

// Everything the analysis knows of one length.
struct length_data {
    std::uint64_t n = 0;
    std::string cls;
    std::array<std::string, kPlanners> key; // "-" when no plan
    std::vector<std::string> audit;         // the audit plans' distinct keys, in role order
    std::map<std::string, int> order;
    std::map<std::string, double> predicted;
    std::array<std::map<std::string, cell>, kSets> cells; // present cells only, by key
    // Whether key's cell is present in session s, and in all three.
    bool present(std::size_t s, const std::string &k) const;
    bool present_all(const std::string &k) const;
    double ln_T(std::size_t s, const std::string &k) const; // its cell must be present
};

struct dataset {
    char set = 'E';
    // E0 (T0) ended early: the plans table has NA for B3m and B4 at every length. Then no outcome
    // that uses best_N, B3m, B4 or planning time is computed (§3, Slots).
    bool no_choices = false;
    std::vector<length_data> lengths; // ascending n
};

// The two tables as one dataset. Throws std::invalid_argument for a role, class or session outside
// the lists, a row given twice, a key used at one n with two orders or two predictions, two keys
// with one order, a time cell for a key n does not have, rounds partly NA or not above 0, sessions
// of both sets, a time for a length the plans table does not have, or a key NA for another role
// than b3m and b4, or not for both at every length.
dataset dataset_of(const std::vector<plan_row> &plans, const std::vector<time_row> &times);

// d without these lengths; those it does not have are passed over.
dataset without(dataset d, const std::vector<std::uint64_t> &lengths);

// ---- G ---------------------------------------------------------------------------------------

// best_N^(-s) for session s: among the plans of the planners and the audit sample that are present
// in all three sessions, the one with the lowest mean ln T over the other two; ties to the smaller
// order. Empty when there is none.
std::string held_out_best(const length_data &d, std::size_t s);

// The lengths of 𝒩_G for fit f (1 to 3): present for G in all three sessions (B1′-fit_f, B2_f and
// the twin present) and with a plan for both B1′-fit_f and B2_f.
bool in_gap_set(const length_data &d, int fit);

struct gap_stats {
    int fit = 1;
    std::size_t lengths = 0;
    std::map<std::string, std::size_t> per_class;
    double num = 0; // Σ_N mean_s [ln T_s(B1′-fit_f) - ln T_s(B2_f)]
    double den = 0; // Σ_N mean_s [ln T_s(B1′-fit_f) - ln T_s(best_N^(-s))]
    double G = 0;   // num / den, +inf or -inf when den <= 0 (by num's sign)
    quantiles G_q;
    double guard = 0; // den / |𝒩_G| - mean over 𝒩_G of |ā_N|
    quantiles guard_q;
    bool reported = false; // guard_q.lower > 0 and den > 0
    std::array<double, kSets> G_s{};
    std::array<quantiles, kSets> G_s_q{};
    std::vector<double> replicates; // G per replicate, in replicate order, before sorting
};

// The ratio of section 6's replicates: a / b, or for b <= 0, +inf if a > 0 and -inf otherwise.
double ratio(double a, double b);

// G for fit f on 𝒩_G (restricted further by `keep`, when given), with the bootstrap of section 5
// started at `seed`: the pooled G, its guard and G of each session alone, all on the same
// resamples. Throws std::invalid_argument for a fit outside 1 to 3 or replicates that are not a
// positive multiple of 40. With 𝒩_G empty, lengths is 0 and nothing is reported.
gap_stats gap(const dataset &d, int fit, std::uint64_t seed, int replicates = kReplicates,
              const std::function<bool(const length_data &)> &keep = {});

// Test-B against test-A: the two-sided interval of G(test-B) - G(test-A), replicate i of b_diff,
// the bootstrap from kBootstrapSeedB, against replicate i of a, the difference of two infinities of
// one sign 0. confirmed: both G reported (b is test-B's own, with its guard) and the interval holds
// 0. verdict is false when test-A's G is not reported (no verdict).
struct confirmation {
    quantiles diff;
    bool verdict = false;
    bool confirmed = false;
};
confirmation confirm(const gap_stats &a, const gap_stats &b, const gap_stats &b_diff);

// ---- Descriptive outcomes --------------------------------------------------------------------

// The ⌈q·n⌉-th smallest of v (q in percent), which it sorts: p95 is q = 95, the IQR 25 and 75, the
// median 50. NaN for an empty v.
double rank_value(std::vector<double> &v, unsigned q);

struct regret_stats {
    std::string planner; // a planner name or "vdsp"
    std::size_t lengths = 0;
    double geo = 0; // exp(mean over N of ln(1 + R_N)) - 1
    double p95 = 0;
    double max = 0;
    std::uint64_t max_n = 0; // the smallest N with the largest R_N
};

// The regret of each planner and of vDSP on the N of 𝒩_G (fit 1, further restricted by `keep`)
// where its plan is present in all three sessions.
std::vector<regret_stats> regrets(const dataset &d,
                                  const std::function<bool(const length_data &)> &keep = {});

// Kendall τ_b of x and y, ties left as ties; NaN when either is constant or n < 2.
double tau_b(const std::vector<double> &x, const std::vector<double> &y);

struct tau_stats {
    std::size_t lengths = 0; // N with a τ_b
    std::size_t skipped = 0; // N of 𝒩_G without one (fewer than 2 audit plans, or one is constant)
    double median = 0, lo = 0, hi = 0;             // mean over E sessions of τ_b(predicted, ln T_s)
    double ref_median = 0, ref_lo = 0, ref_hi = 0; // mean over pairs of τ_b(ln T_s, ln T_s')
};
tau_stats kendall(const dataset &d);

struct error_stats {
    std::size_t count = 0;
    double median = 0;
    double p95 = 0;
};
// |ln T̂ - ln T_s| pooled over (N in 𝒩_G, s, plan), the plans being B2_1's own and the audit
// plans with a prediction, present in all three sessions, each key once.
error_stats prediction_error(const dataset &d);

// ---- Planning time and break-even calls ------------------------------------------------------

// A row of fcp_read's planning.tsv, from E0 (T0): one planner's planning time at n.
struct planning_row {
    std::uint64_t n = 0;
    std::string role;      // a planner name, "vdsp", or "b4_own": B4 less the time of B3m before it
    std::string sha256;    // of its plan; "-" when it has none
    double measured = 0;   // ns; NaN when NA
    double less_spins = 0; // less 0.1 s for each spin in it (deviation 4)
    double less_waits = 0; // less its waits for a quiet Mac (deviation 16)
};
// Which of the three a statistic takes. The deviations ask for each beside the time as measured.
enum class planning_clock { measured, less_spins, less_waits };
inline constexpr std::array<planning_clock, 3> kPlanningClocks{
    planning_clock::measured, planning_clock::less_spins, planning_clock::less_waits};
std::vector<planning_row> parse_planning(std::istream &in);

// By n, then role. Refuses a row given twice, a role outside the above, a time that is not above 0,
// and a plan that is not the one the plans table has for that planner.
using planning_table = std::map<std::uint64_t, std::map<std::string, planning_row>>;
planning_table planning_of(const std::vector<planning_row> &rows, const dataset &d);

// The break-even calls of X over Y (docs/outcomes.md section 4): the least k >= 0 from which X's
// planning and j calls cost no more than Y's for every j >= k, as a whole number, or +inf (never):
//   0                                 when c_x <= c_y and t_x <= t_y;
//   ceil((c_x - c_y) / (t_y - t_x))   when c_x > c_y and t_x < t_y;
//   never                             otherwise, X cheaper to plan and slower per call among them.
// These formulas in doubles are the definition; a k can be past the largest integer type.
double break_even(double c_x, double t_x, double c_y, double t_y);

// Planning times over the N of 𝒩_G (fit 1) where the planner's plan is present in all three
// sessions and has a planning time.
struct planning_stats {
    std::string planner;
    std::size_t lengths = 0;
    double median = 0, lo = 0, hi = 0, p95 = 0; // ns
};
std::vector<planning_stats> planning_times(const dataset &d, const planning_table &t,
                                           planning_clock clock);

// One pair over the N of 𝒩_G where both are present in all three sessions. An N where both have the
// same plan has equal calls by construction, so K is 0 or never there by the planning times alone;
// differing_only leaves those N out, and the report gives both. The order statistics are over the N
// that have both planning times, never being +inf. T is exp(the mean of ln T_s over the sessions).
struct break_even_stats {
    std::string x, y;
    std::size_t lengths = 0; // those the order statistics are over: zero + finite + never
    std::size_t no_time = 0; // without a planning time for one of them
    std::size_t zero = 0, finite = 0, never = 0;
    double median = 0, lo = 0, hi = 0, p95 = 0;
};
break_even_stats break_even_of(const dataset &d, const planning_table &t, const std::string &x,
                               const std::string &y, planning_clock clock, bool differing_only);
// X and Y: what B2's planning pays against, then B3m and B4 (with and without B3m's time) over B2.
inline constexpr std::array<std::array<std::string_view, 2>, 9> kBreakEvenPairs{
    {{"b2_1", "b0"},
     {"b2_1", "b1"},
     {"b2_1", "b1prime"},
     {"b2_1", "b1fit_1"},
     {"b2_1", "b2minus"},
     {"b2_1", "vdsp"},
     {"b3m", "b2_1"},
     {"b4", "b2_1"},
     {"b4_own", "b2_1"}}};

// ---- Per-length claims -----------------------------------------------------------------------

// The two-sided exact sign test of `pos` positive and `neg` negative differences: min(1, 2 P(X <=
// min(pos, neg))), X ~ Bin(pos + neg, 1/2); 1 when there are none.
double sign_test_p(int pos, int neg);
// The probability under the null that the sign test of m non-zero differences gives p < alpha.
double fire_probability(int m, double alpha = 0.05);
// Holm's adjusted p-values, in the input's order: p_(i) times (m - i + 1), made non-decreasing,
// capped at 1. Survives at alpha when the adjusted p is at most alpha.
std::vector<double> holm(const std::vector<double> &p);
// P(Bin(n, p) >= x).
double binomial_tail(int n, double p, int x);
// The size band of n (docs/prereg.md section 1): 0 for [8, 2^8), 1 for [2^8, 2^12), 2 for
// [2^12, 2^16), 3 for [2^16, 2^20]; std::invalid_argument outside.
int size_band(std::uint64_t n);
inline constexpr int kBands = 4;

struct band_check {
    std::size_t pairs = 0;
    std::size_t fired = 0;
    double p0 = 0;
    double tail = 0; // P(Bin(pairs, p0) >= fired)
    bool claims = false;
};
// The calibration on the twin: every (N, s) with both the twin and B2_1 present.
std::array<band_check, kBands> calibrate(const dataset &d);

struct claim_row {
    std::uint64_t n = 0;
    std::array<double, kSets> p{};
    std::array<double, kSets> p_holm{};
    std::array<double, kSets> median{}; // of d_{N,s,r}
    int slower = 0;                     // +1: X is slower, -1: B2_1 is slower, 0: no claim
    bool allowed = true;                // the calibration of N's band allows claims
};
// The complete table of one pair, X against B2_1: X a planner name or "vdsp". Its family is every N
// with both present in all three sessions.
std::vector<claim_row> claims(const dataset &d, const std::string &x,
                              const std::array<band_check, kBands> &cal);
// The pairs section 6 names.
inline constexpr std::array<std::string_view, 4> kClaimPairs{"b1fit_1", "b2minus", "b3m", "vdsp"};

// ---- Breakdowns ------------------------------------------------------------------------------

std::uint64_t largest_prime_factor(std::uint64_t n);
// The groups of section 6's breakdowns: each class; large_pf, prime_smooth and prime_rough split by
// largest prime factor <= 64 and > 64; and N > 64 (the test N <= 64 removed).
struct group {
    std::string name;
    std::function<bool(const length_data &)> keep;
};
std::vector<group> breakdown_groups();

// ---- The report ------------------------------------------------------------------------------

// Everything above for one set; with `test_a` (test-B's report only), also the confirmation of
// G against test-A's. Without `planning`, planning time and break-even calls are "not computed".
std::string report(const dataset &d, int replicates = kReplicates, const dataset *test_a = nullptr,
                   const planning_table *planning = nullptr);

} // namespace fcp::analysis::outcomes
