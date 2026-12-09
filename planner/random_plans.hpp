// Stage B's random plans (docs/fit.md section 4, docs/planners/random-plans.md): for each fit seed
// and train length, 6 plans drawn at random from the plan space, out of place, with the plan
// space's own draw (docs/planners/plan-space.md section 4). The rules, confirmed by the author on
// 9 Dec:
//   - U1, the generator: for seed f and length n, SplitMix64 starts at kFitSeeds[f - 1] XOR
//     (n << 8). The seeds differ only in their last two bits, so XOR n alone would start two seeds
//     alike at lengths that differ there (16 and 19). The start is never a seed itself, where the
//     folds' generator starts;
//   - U2, the draw (draw_rule): by_kind, Stage B's rule, draws the root's kind first; by_tree, kept
//     for the tests, a tree of the whole space. A tree with no plan in format v1 is drawn again. By
//     tree, 27 of the 160 train lengths (prime_rough and large_pf) gave no plan in 2 000 draws:
//     nested Rader trees fill almost all of their space and exceed format v1's caps;
//   - U3, repeats: a tree whose plan bytes are already in the seed's sample (`taken`, and the
//     earlier places) is drawn again. A place with max_tries draws and no usable plan stays empty,
//     and so do the places after it;
//   - U4, other seeds: a plan a lower seed drew too keeps that seed's id (shared_ids).
// Plans are compared by a hash of their bytes (plan_set), and in full when two hashes match: a
// random plan's bytes hold its tables, about 40 MB at 101833 and up to 450 MB near 2^20.
//
// When the neighbours come, they are drawn after the random plans with those in `taken`, and U4
// has to run over the random plans and the neighbours together.
//
// Model-free and untimed. Like the audit sample, it may run on any length; Stage B's caller keeps
// to train lengths. Planner-internal: the tests and fcp_stageb's duplicate check (plan_set) use it,
// and so will the sample's tool, still to come.
#pragma once

#include "natural.hpp"
#include "plan_space.hpp"

#include "fcp/planner/tree.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace fcp::planner::sample {

// The fits' seeds, 'FCPFIT01' to 'FCPFIT03' (docs/prereg.md section 5), as bench/fits.hpp has them.
inline constexpr std::uint64_t kFitSeeds[3] = {0x4643504649543031ULL, 0x4643504649543032ULL,
                                               0x4643504649543033ULL};
inline constexpr std::size_t kRandomPlans = 6;
inline constexpr std::uint64_t kMaxTries = 1000;

enum class draw_rule : std::uint8_t {
    // r = uniform_below(count(n, false), next), the tree at(n, false, r).
    by_tree,
    // k = the j-th of the kinds 1 to 7 (audit::kStrata) with trees of n out of place, j =
    // uniform_below(number of those kinds, next); then r = first_rank(n, false, k) +
    // uniform_below(count(n, false, k), next), the tree at(n, false, r). Each draw draws its kind.
    by_kind,
};

// Where seed f's generator starts at length n (U1): kFitSeeds[f - 1] XOR (n << 8).
// std::invalid_argument unless 1 <= f <= 3 and n < 2^56.
std::uint64_t generator_start(int f, std::uint64_t n);

// FNV-1a, 64 bits.
std::uint64_t fnv1a(const std::vector<std::uint8_t> &bytes);

// fnv1a of format::serialize(lower(t, false, false)), and that many bytes in *size. Throws what
// lower throws for a t with no plan out of place.
std::uint64_t plan_hash(const tree &t, std::size_t *size = nullptr);

// Whether a and b lower out of place to the same bytes. Lowers one, then the other.
bool same_plan(const tree &a, const tree &b);

// Plans with ids, by hash. find compares in full (same_plan) every plan whose hash is h.
class plan_set {
  public:
    // h is plan_hash(t).
    void add(const tree &t, std::uint64_t h, std::string id = {});
    // The id of a plan in the set with t's bytes, or nullptr. h is plan_hash(t).
    const std::string *find(const tree &t, std::uint64_t h) const;

  private:
    std::multimap<std::uint64_t, std::pair<tree, std::string>> by_hash_;
};

struct random_plan {
    std::string id;         // f<f>u01, f<f>u02, ... in place order (U4 may change it)
    space::natural rank;    // its rank among the trees of n out of place
    tree t;                 // plan_space::at(n, false, rank)
    std::uint64_t hash = 0; // plan_hash(t)
    std::size_t size = 0;   // the number of its plan's bytes
};

struct random_stats {
    std::uint64_t draws = 0;   // trees drawn
    std::uint64_t no_plan = 0; // trees drawn again for having no plan (U2)
    std::uint64_t repeats = 0; // trees drawn again for bytes already in the sample (U3)
    std::size_t empty = 0;     // places left empty
};

// Seed f's random plans of n: `count` places in turn, each drawing a tree by `rule` until it has a
// plan whose bytes are neither a plan's of `taken` nor an earlier place's. `taken` is the seed's
// sample so far (its top 16): trees with plans out of place. `next` gives the generator's words;
// for Stage B it is SplitMix64 started at generator_start(f, n), which the caller supplies (the
// planner does not link the reference). The draw stops at the first place that takes max_tries
// draws without a usable plan. std::invalid_argument for an f outside 1 to 3; otherwise throws
// what plan_space throws for an n outside [1, 2^20] and what lower throws for a taken tree with no
// plan.
std::vector<random_plan> random_plans(space::plan_space &s, std::uint64_t n, int f,
                                      const std::vector<tree> &taken,
                                      const std::function<std::uint64_t()> &next, draw_rule rule,
                                      random_stats *stats = nullptr,
                                      std::size_t count = kRandomPlans,
                                      std::uint64_t max_tries = kMaxTries);

// U4 at one length, over the random plans only: by_seed[i] is seed i + 1's random plans. A plan
// whose bytes a lower seed's random plan has takes that plan's id, so the list fcp_stageb times
// holds it once and fcp_fit finds it under the same id in both seeds' lists. Returns how many ids
// it changed.
std::size_t shared_ids(std::vector<std::vector<random_plan>> &by_seed);

} // namespace fcp::planner::sample
