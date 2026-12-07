// The audit sample (audit.hpp, docs/prereg.md section 6).
#include "audit.hpp"

#include <array>
#include <cstddef>
#include <set>
#include <stdexcept>

namespace fcp::planner::audit {

using space::natural;

candidate stratum_of(const tree &t)
{
    if (t.kind != candidate::adapter) {
        return t.kind;
    }
    if (t.children.size() != 1) {
        throw std::invalid_argument("fcp::planner::audit: an adapter without exactly one child");
    }
    return stratum_of(t.children[0]);
}

namespace {

constexpr std::size_t kStrataCount = std::size(kStrata);

// One stratum: its run of ranks [first, first + count) and the offsets in it already taken.
struct stratum_state {
    natural first;
    natural count;
    std::set<natural> taken;

    natural left() const
    {
        return count - natural(taken.size());
    }
    // The j-th offset not yet taken, in ascending order, j < left(): start at j and step past
    // every taken offset at or below the candidate, in ascending order.
    natural pick(const natural &j) const
    {
        natural off = j;
        for (const natural &t : taken) {
            if (t <= off) {
                off += natural(1);
            } else {
                break;
            }
        }
        return off;
    }
};

} // namespace

std::vector<audit_plan> audit_sample(space::plan_space &s, std::uint64_t n, bool in_place,
                                     const std::function<std::uint64_t()> &next)
{
    std::vector<audit_plan> out;
    const natural total = s.count(n, in_place);
    if (total <= natural(kAuditPlans)) {
        const std::uint64_t all = total.to_u64();
        for (std::uint64_t r = 0; r < all; ++r) {
            audit_plan p;
            p.place = static_cast<unsigned>(r);
            p.rank = natural(r);
            p.t = s.at(n, in_place, p.rank);
            p.stratum = stratum_of(p.t);
            out.push_back(std::move(p));
        }
        return out;
    }

    std::array<stratum_state, kStrataCount> st;
    for (std::size_t k = 0; k < kStrataCount; ++k) {
        st[k].first = s.first_rank(n, in_place, kStrata[k]);
        st[k].count = s.count(n, in_place, kStrata[k]);
    }
    std::size_t turn = 0; // the stratum whose turn it is
    for (unsigned place = 0; place < kAuditPlans; ++place) {
        // More than kAuditPlans plans in all, so some stratum has a plan left.
        while (st[turn].left().is_zero()) {
            turn = (turn + 1) % kStrataCount;
        }
        stratum_state &z = st[turn];
        const natural off = z.pick(space::uniform_below(z.left(), next));
        z.taken.insert(off);
        audit_plan p;
        p.place = place;
        p.stratum = kStrata[turn];
        p.rank = z.first + off;
        p.t = s.at(n, in_place, p.rank);
        out.push_back(std::move(p));
        turn = (turn + 1) % kStrataCount;
    }
    return out;
}

} // namespace fcp::planner::audit
