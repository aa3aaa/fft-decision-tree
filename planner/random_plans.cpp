// Stage B's random plans (random_plans.hpp, docs/fit.md section 4).

#include "random_plans.hpp"

#include "audit.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/compose.hpp"

#include <cstdio>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace fcp::planner::sample {

namespace {

void require_seed(int f)
{
    if (f < 1 || f > 3) {
        throw std::invalid_argument("fcp::planner::sample: the fit seeds are 1 to 3, not " +
                                    std::to_string(f));
    }
}

// The kinds 1 to 7 with trees of n out of place, with their first ranks and counts.
struct kind_range {
    space::natural first, count;
};

std::vector<kind_range> kinds_of(space::plan_space &s, std::uint64_t n)
{
    std::vector<kind_range> out;
    for (const candidate k : audit::kStrata) {
        space::natural c = s.count(n, false, k);
        if (c != space::natural(0)) {
            out.push_back({s.first_rank(n, false, k), std::move(c)});
        }
    }
    return out;
}

std::string id_of(int f, std::size_t place)
{
    char buf[24];
    std::snprintf(buf, sizeof buf, "f%du%02zu", f, place);
    return buf;
}

} // namespace

std::uint64_t generator_start(int f, std::uint64_t n)
{
    require_seed(f);
    if (n >= (std::uint64_t{1} << 56)) {
        throw std::invalid_argument("fcp::planner::sample: n = " + std::to_string(n) +
                                    " is too large for the generator's start");
    }
    return kFitSeeds[f - 1] ^ (n << 8);
}

std::uint64_t fnv1a(const std::vector<std::uint8_t> &bytes)
{
    std::uint64_t h = 0xcbf29ce484222325ULL;
    for (const std::uint8_t x : bytes) {
        h = (h ^ x) * 0x100000001b3ULL;
    }
    return h;
}

std::uint64_t plan_hash(const tree &t, std::size_t *size)
{
    // The plan is freed at the end of this statement; only its bytes are hashed.
    const std::vector<std::uint8_t> bytes = format::serialize(lower(t, false, false));
    if (size != nullptr) {
        *size = bytes.size();
    }
    return fnv1a(bytes);
}

bool same_plan(const tree &a, const tree &b)
{
    const std::vector<std::uint8_t> x = format::serialize(lower(a, false, false));
    const std::vector<std::uint8_t> y = format::serialize(lower(b, false, false));
    return x == y;
}

void plan_set::add(const tree &t, std::uint64_t h, std::string id)
{
    by_hash_.emplace(h, std::make_pair(t, std::move(id)));
}

const std::string *plan_set::find(const tree &t, std::uint64_t h) const
{
    const auto [lo, hi] = by_hash_.equal_range(h);
    for (auto it = lo; it != hi; ++it) {
        if (same_plan(it->second.first, t)) {
            return &it->second.second;
        }
    }
    return nullptr;
}

std::vector<random_plan> random_plans(space::plan_space &s, std::uint64_t n, int f,
                                      const std::vector<tree> &taken,
                                      const std::function<std::uint64_t()> &next, draw_rule rule,
                                      random_stats *stats, std::size_t count,
                                      std::uint64_t max_tries)
{
    require_seed(f);
    plan_set seen; // taken's plans, then the places'
    for (const tree &t : taken) {
        seen.add(t, plan_hash(t));
    }
    random_stats st;
    std::vector<random_plan> out;
    const space::natural c = s.count(n, false);
    const std::vector<kind_range> kinds = kinds_of(s, n);
    const space::natural k_count(static_cast<std::uint64_t>(kinds.size()));
    const auto draw = [&] {
        if (rule == draw_rule::by_tree) {
            return space::uniform_below(c, next);
        }
        const kind_range &k = kinds[space::uniform_below(k_count, next).to_u64()];
        return k.first + space::uniform_below(k.count, next);
    };
    while (out.size() < count) {
        bool placed = false;
        for (std::uint64_t tries = 0; tries < max_tries && !placed; ++tries) {
            space::natural r = draw();
            ++st.draws;
            tree t = s.at(n, false, r);
            if (!lowerable(t, false)) {
                ++st.no_plan;
                continue;
            }
            std::size_t size = 0;
            const std::uint64_t h = plan_hash(t, &size);
            if (seen.find(t, h) != nullptr) {
                ++st.repeats;
                continue;
            }
            seen.add(t, h);
            out.push_back({id_of(f, out.size() + 1), std::move(r), std::move(t), h, size});
            placed = true;
        }
        if (!placed) {
            break;
        }
    }
    st.empty = count - out.size();
    if (stats != nullptr) {
        *stats = st;
    }
    return out;
}

std::size_t shared_ids(std::vector<std::vector<random_plan>> &by_seed)
{
    plan_set first; // the first plan of each set of equal bytes, with its id
    std::size_t changed = 0;
    for (std::vector<random_plan> &plans : by_seed) {
        std::vector<const random_plan *> fresh;
        for (random_plan &p : plans) {
            const std::string *earlier = first.find(p.t, p.hash);
            if (earlier == nullptr) {
                fresh.push_back(&p);
            } else if (p.id != *earlier) {
                p.id = *earlier;
                ++changed;
            }
        }
        // A seed's own plans differ (U3), so they join the set after the seed.
        for (const random_plan *p : fresh) {
            first.add(p->t, p->hash, p->id);
        }
    }
    return changed;
}

} // namespace fcp::planner::sample
