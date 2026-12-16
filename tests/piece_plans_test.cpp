// B3m's pieces as plans (planner/piece_plans.hpp; docs/planners/b3m.md section 6): every piece
// B3m's DP asks about has a plan the core loads and runs, whose own ops are the ones the DP costs,
// through the maps its node had when the DP first reached it. Nothing is timed: the stand-in timer
// gives B2's predictions under a θ, and checks each piece's plan on the way.
//
// docs/prereg.md section 2: no planner of M4 runs on a test length before step 1. Every length
// here is a train length or unlisted, and each passes require_non_test before anything plans it.
#include "b2.hpp"
#include "b3m.hpp"
#include "compose_size.hpp"
#include "dp_costs.hpp"
#include "features.hpp"
#include "node_ops.hpp"
#include "piece_plans.hpp"
#include "plan_runner.hpp"
#include "prereg_lengths.hpp"

#include "fcp/plan.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/errors.hpp"
#include "fcp/planner/tree.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <numeric>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::planner;
using namespace fcp::planner::model;

std::vector<std::uint64_t> train(std::uint64_t lo, std::uint64_t hi)
{
    std::vector<std::uint64_t> out = prereg::lengths_in(lo, hi, prereg::split::train);
    for (const std::uint64_t n : out) {
        prereg::require_non_test(n);
    }
    return out;
}

theta random_theta(std::uint64_t seed)
{
    std::mt19937_64 rng(seed);
    std::uniform_real_distribution<double> u(0.0, 1.0);
    theta t{};
    for (double &v : t) {
        v = u(rng) < 0.15 ? 0.0 : std::exp(4 * u(rng) - 2);
    }
    return t;
}

ref::vec ramp(std::uint64_t n)
{
    ref::vec x{std::vector<double>(n), std::vector<double>(n)};
    for (std::uint64_t i = 0; i < n; ++i) {
        x.re[i] = 1.0 + static_cast<double>(i % 7);
        x.im[i] = -0.5 * static_cast<double>(i % 5);
    }
    return x;
}

bool loads_and_runs(const format::plan &p)
{
    const test::loaded_plan l(format::serialize(p));
    if (l.status() != FCP_OK) {
        ADD_FAILURE() << "fcp_load: " << fcp_status_name(l.status());
        return false;
    }
    l.run(ramp(p.n));
    return true;
}

// B2's prediction for each piece, after it checks the piece's plan: it loads and runs, and its
// own ops are the DP's.
class checking_timer final : public piece_timer {
  public:
    explicit checking_timer(const fixed_theta &q, bool inverse) : q_(q), inverse_(inverse) {}

    std::optional<cost_t> piece(const piece_ref &p, const shape_list &s) override
    {
        const piece_plan pp = plan_of(p, inverse_);
        EXPECT_TRUE(same_shapes(pp, s)) << "piece kind " << static_cast<int>(p.kind);
        loads_and_runs(pp.plan);
        ++count[p.kind];
        const std::uint64_t extent = p.c.n * p.c.B * p.c.m;
        if (pp.zeros > 0) {
            ++zeroed[p.kind];
            // ZEROs only where a transform the piece leaves out writes what it reads, or where a
            // map reads wider than the piece writes.
            EXPECT_TRUE(p.kind == piece_kind::rader || p.kind == piece_kind::bluestein ||
                        pp.plan.n > extent)
                << "piece kind " << static_cast<int>(p.kind);
        }
        if (pp.plan.n > extent) {
            ++wide;
        }
        if (!p.src_map.empty() || !p.dst_map.empty()) {
            ++mapped;
        }
        for (const map_path *path : {&p.src_map, &p.dst_map}) {
            for (const map_step &st : *path) {
                if (st.k != map_step::kind::rader_in) {
                    longest_gt = std::max(longest_gt, st.factors.size());
                }
            }
        }
        return cost(q_, features_of(s, feature_params{}));
    }

    std::optional<cost_t> whole(const tree &t, bool inverse, bool in_place) override
    {
        try {
            return cost(q_, features_of(shapes_of(lower(t, inverse, in_place)), feature_params{}));
        } catch (const unlowerable &) {
            return std::nullopt;
        }
    }

    std::map<piece_kind, std::size_t> count;
    std::map<piece_kind, std::size_t> zeroed;
    std::size_t wide = 0;
    std::size_t mapped = 0;
    std::size_t longest_gt = 0;

  private:
    fixed_theta q_;
    bool inverse_;
};

TEST(PiecePlans, EveryPieceTheDpAsksAboutLoadsRunsAndIsItsOps)
{
    checking_timer timer(to_fixed(random_theta(9)), false);
    for (const std::uint64_t n : train(10, 256)) {
        for (const bool in_place : {false, true}) {
            b3m(n, false, in_place, timer);
        }
    }
    checking_timer inverse(to_fixed(random_theta(9)), true);
    for (const std::uint64_t n : {35u, 42u, 43u}) {
        prereg::require_non_test(n);
        b3m(n, true, false, inverse);
    }
    for (const piece_kind k :
         {piece_kind::leaf, piece_kind::codelet_dit, piece_kind::cmul_dit, piece_kind::codelet_dif,
          piece_kind::cmul_dif, piece_kind::kernel_pass, piece_kind::rader, piece_kind::bluestein,
          piece_kind::adapter_copy, piece_kind::m1_pass}) {
        EXPECT_GT(timer.count[k], 0u) << "no piece of kind " << static_cast<int>(k);
    }
    EXPECT_GT(timer.zeroed[piece_kind::rader], 0u);
    EXPECT_GT(timer.zeroed[piece_kind::bluestein], 0u);
    EXPECT_GT(timer.mapped, 0u);
    // Splits are costed before Good-Thomas, so a factor's context is mostly first reached through
    // a node of two factors in a split's pass, and keeps its map; a map that reads wider than the
    // piece writes (TheZerosAreWhereTheRulesNeedThem) is rarely the first one.
    EXPECT_GE(timer.longest_gt, 2u);
    EXPECT_GT(inverse.count[piece_kind::rader], 0u);
}

// The DP's results do not depend on map_paths: they are B2's, under θ costs.
TEST(PiecePlans, MapPathsLeaveTheDpAsItWas)
{
    const fixed_theta q = to_fixed(random_theta(4));
    for (const std::uint64_t n : train(10, 256)) {
        for (const bool in_place : {false, true}) {
            theta_costs a(q, feature_params{});
            theta_costs b(q, feature_params{});
            dp_rules off = b3m_rules(false);
            off.map_paths = false;
            const dp_tree x = dp_minimum(n, in_place, a, off);
            const dp_tree y = dp_minimum(n, in_place, b, b3m_rules(false));
            EXPECT_EQ(x.cost, y.cost) << n;
            EXPECT_EQ(to_text(x.chosen), to_text(y.chosen)) << n;
        }
    }
}

// The index table of the one op of `plan` that reads (src) or writes (dst) through one.
std::vector<std::uint32_t> table_of(const format::plan &p, std::uint8_t radix, bool dst)
{
    for (const format::op &o : p.ops) {
        const format::slot &s = dst ? o.dst : o.src;
        if (o.radix == radix && s.kind == format::kSlotIndexed) {
            return p.tables.at(s.index).entries;
        }
    }
    ADD_FAILURE() << "no op of radix " << int{radix} << " through a table";
    return {};
}

// map_of composes as the general emitter does: a Rader node as a Good-Thomas node's first factor
// reads through Good-Thomas's input map and then its own.
TEST(PiecePlans, MapsComposeAsTheEmitterComposesThem)
{
    prereg::require_non_test(35);
    const tree t = from_text("gt 35 scratch (rader 7 a M=6 (direct 6) (direct 6)) (codelet 5)");
    const format::plan whole = emit_general(t, false, false); // the general emitter's maps
    map_step gt;
    gt.k = map_step::kind::gt_in;
    gt.n = 35;
    gt.v = 1;
    gt.factors = {7, 5};
    map_step rd;
    rd.k = map_step::kind::rader_in;
    rd.n = 7;
    rd.v = 5; // the Rader node's V: B = 1, m = 5
    const std::vector<std::uint32_t> got = map_of({gt, rd}, 30);
    const std::vector<std::uint32_t> want = table_of(whole, 6, false);
    ASSERT_GE(want.size(), got.size());
    EXPECT_TRUE(std::equal(got.begin(), got.end(), want.begin()));

    prereg::require_non_test(12);
    const tree u = from_text("gt 12 scratch (codelet 4) (codelet 3)");
    map_step out;
    out.k = map_step::kind::gt_out;
    out.n = 12;
    out.v = 1;
    out.factors = {4, 3};
    EXPECT_EQ(map_of({out}, 12), table_of(emit_general(u, false, false), 3, true));
}

piece_spec leaf_spec(std::uint64_t n, std::uint64_t B, std::uint64_t m)
{
    piece_spec p;
    p.op = piece_op::leaf;
    p.n = n;
    p.B = B;
    p.m = m;
    p.leaf = candidate::direct;
    return p;
}

TEST(PiecePlans, TheZerosAreWhereTheRulesNeedThem)
{
    // A leaf: no ZERO.
    EXPECT_EQ(emit_piece(leaf_spec(6, 2, 3), nullptr, nullptr, false).zeros, 0u);
    // Rader, unfused and fused, padded or not: ZEROs of what its transforms would have written,
    // the first's output (read by A_0's COPY) and the second's (read by the ADDB). Padded, the
    // second's output is the transient the padded input was in, which the piece wrote: one ZERO.
    for (const bool padded : {false, true}) {
        for (const bool fused : {false, true}) {
            piece_spec p;
            p.op = piece_op::rader;
            p.n = 7;
            p.m = 2;
            p.M = padded ? 16 : 6;
            p.padded = padded;
            p.fused = fused;
            const piece_plan pp = emit_piece(p, nullptr, nullptr, false);
            EXPECT_EQ(pp.zeros, padded ? 1u : 2u);
            EXPECT_TRUE(loads_and_runs(pp.plan));
        }
    }
    // Bluestein: the first transform's output, which the kernel CMUL reads. The second's is the
    // transient the chirped input was in, which the piece wrote.
    piece_spec b;
    b.op = piece_op::bluestein;
    b.n = 11;
    b.B = 2;
    b.M = 24;
    const piece_plan pb = emit_piece(b, nullptr, nullptr, false);
    EXPECT_EQ(pb.zeros, 1u);
    EXPECT_TRUE(loads_and_runs(pb.plan));
    // A map that reads wider than the piece writes: shifted down to 0, the header n is its span
    // and the rest of OUT is zeroed.
    const std::vector<std::uint32_t> wide{3, 5, 7, 9, 11, 13};
    const piece_plan pw = emit_piece(leaf_spec(6, 1, 1), &wide, nullptr, false);
    EXPECT_EQ(pw.plan.n, 11u);
    EXPECT_EQ(pw.zeros, 1u);
    EXPECT_TRUE(loads_and_runs(pw.plan));
    // In-place CMULs run on OUT alone, IN_PLACE.
    piece_spec c;
    c.op = piece_op::cmul_dit;
    c.n = 12;
    c.r = 3;
    c.l = 2;
    c.after = 2;
    const piece_plan pc = emit_piece(c, nullptr, nullptr, false);
    EXPECT_NE(pc.plan.flags & format::kFlagInPlace, 0u);
    EXPECT_EQ(pc.zeros, 0u);
    EXPECT_TRUE(loads_and_runs(pc.plan));
}

TEST(PiecePlans, MalformedPiecesAreRefused)
{
    const std::vector<std::uint32_t> id{0, 1, 2, 3, 4, 5};
    const std::vector<std::uint32_t> twice{0, 0, 2, 3, 4, 5};
    EXPECT_THROW(emit_piece(leaf_spec(6, 1, 1), nullptr, &twice, false), std::invalid_argument);
    EXPECT_THROW(emit_piece(leaf_spec(6, 1, 2), &id, nullptr, false), std::invalid_argument);
    piece_spec p;
    p.op = piece_op::codelet_dit; // reads a transient: no src map
    p.n = 6;
    p.r = 2;
    p.l = 3;
    p.after = 1;
    EXPECT_THROW(emit_piece(p, &id, nullptr, false), std::invalid_argument);
    p.l = 2;
    EXPECT_THROW(emit_piece(p, nullptr, nullptr, false), std::invalid_argument);
    piece_spec k;
    k.op = piece_op::kernel_pass;
    k.n = 6;
    k.M = 6;
    k.B = 2;
    k.r = 2;
    k.after = 3;
    k.q = 0; // no Rader node
    EXPECT_THROW(emit_piece(k, nullptr, nullptr, false), std::invalid_argument);
    k.q = 7;
    EXPECT_NO_THROW(emit_piece(k, nullptr, nullptr, false));
    piece_ref other;
    EXPECT_THROW(spec_of(other), std::invalid_argument);
}

} // namespace
