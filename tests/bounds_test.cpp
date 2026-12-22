// bench/bounds.hpp: the core with -fbounds-safety beside the core without. Nothing here is timed.
#include "bounds.hpp"
#include "fcp/fcp.h"
#include "fcp/plan.hpp"
#include "fcp/planner.hpp"
#include "fcp/planner/compose.hpp"
#include "fcp/planner/tree.hpp"
#include "plan_instance.hpp"
#include "stageb.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <csignal>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace fcp;
using namespace fcp::bench;

using bytes = std::vector<std::uint8_t>;

std::vector<stageb::plan_spec> the_list()
{
    std::ifstream in(FCP_BOUNDS_PLANS);
    return stageb::read_plans(in);
}

bytes blob_of(const std::string &tree)
{
    return format::serialize(planner::lower(planner::from_text(tree), false, false));
}

// A loaded plan of either build, with its buffers.
struct loaded {
    bool checked;
    std::unique_ptr<void, void (*)(void *)> arena{nullptr, std::free};
    std::uint64_t arena_size = 0;
    const fcp_plan *plan = nullptr;
    std::vector<double> x[2], y[2], w[2];

    loaded(const bytes &blob, bool with_checks) : checked(with_checks)
    {
        arena_size = checked ? fcp_checked_arena_size(blob.size()) : fcp_arena_size(blob.size());
        arena.reset(std::aligned_alloc(FCP_ARENA_ALIGN, arena_size));
        const fcp_status s = (checked ? fcp_checked_load : fcp_load)(
            blob.size(), blob.data(), arena_size, arena.get(), &plan);
        if (s != FCP_OK) {
            throw std::runtime_error(fcp_status_name(s));
        }
        const std::uint64_t n = (checked ? fcp_checked_plan_n : fcp_plan_n)(plan);
        const std::uint64_t e = (checked ? fcp_checked_plan_work_elems : fcp_plan_work_elems)(plan);
        for (int i = 0; i < 2; ++i) {
            x[i].resize(n);
            y[i].resize(n);
            w[i].resize(e);
        }
        fill_input(n, x[0].data(), x[1].data());
    }
    fcp_status run()
    {
        return (checked ? fcp_checked_execute : fcp_execute)(
            plan, x[0].size(), x[0].data(), x[1].data(), y[0].data(), y[1].data(), w[0].size(),
            w[0].empty() ? nullptr : w[0].data(), w[1].empty() ? nullptr : w[1].data());
    }
};

TEST(Bounds, TheTwoCoresGiveTheSameBits)
{
    std::uint64_t last = 0;
    for (const stageb::plan_spec &p : the_list()) {
        if (p.n == last || p.n > 60000) {
            continue; // one line of each length, and not the largest: a debug build runs this too
        }
        last = p.n;
        const bytes blob = blob_of(stageb::bounds_line_of(p).plan.tree);
        loaded a(blob, false), b(blob, true);
        ASSERT_EQ(a.arena_size, b.arena_size);
        ASSERT_EQ(a.run(), FCP_OK);
        ASSERT_EQ(b.run(), FCP_OK);
        EXPECT_EQ(std::count(a.y[0].begin(), a.y[0].end(), 0.0), 0) << p.n;
        for (int i = 0; i < 2; ++i) {
            EXPECT_EQ(std::memcmp(a.y[i].data(), b.y[i].data(), 8 * a.y[i].size()), 0) << p.n;
        }
    }
    EXPECT_EQ(last, 54880u);
}

// The checks are live in the renamed copy, and run-checked is what runs it: an index table changed
// in the arena after the load, which no caller may do, sends the core's read far outside IN, and
// that core stops with a trap.
TEST(BoundsDeathTest, RunCheckedTrapsOnAReadOutsideIn)
{
    const std::string tree = "stockham 26 dit [13 2] (rader 13 a M=12 K=4 fuse (adapter 12 "
                             "to_scratch (stockham 12 dif [3 4])) (stockham 12 dit [3 4]))";
    const format::plan p = planner::lower(planner::from_text(tree), false, false);
    const auto blob = std::make_shared<const bytes>(format::serialize(p));
    const auto t = std::find_if(p.tables.begin(), p.tables.end(),
                                [](const format::table &x) { return !x.entries.empty(); });
    ASSERT_NE(t, p.tables.end());
    ref::SplitMix64 rng(7);
    instance inst = bounds::work_factory(blob, bounds::work::run_checked)(rng);
    inst.run(inst.ctx);
    ASSERT_EQ(inst.layout.rfind("arena@0x", 0), 0u);
    auto *const arena =
        reinterpret_cast<std::uint8_t *>(std::stoull(inst.layout.substr(8), nullptr, 16));
    std::uint8_t *const end = arena + fcp_arena_size(blob->size());
    const auto *const want = reinterpret_cast<const std::uint8_t *>(t->entries.data());
    std::uint8_t *const at = std::search(arena, end, want, want + 4 * t->entries.size());
    ASSERT_NE(at, end);
    const std::uint32_t far = 0x7ffffff0u;
    EXPECT_EXIT(
        {
            for (std::size_t i = 0; i < t->entries.size(); ++i) {
                std::memcpy(at + 4 * i, &far, sizeof far);
            }
            inst.run(inst.ctx);
            std::_Exit(0);
        },
        testing::KilledBySignal(SIGTRAP), "");
    inst.release();
}

TEST(Bounds, EveryWorkRunsAndLaysItsMemoryOut)
{
    const auto blob = std::make_shared<const bytes>(blob_of("stockham 72 dit [8 3 3]"));
    std::set<void (*)(void *)> timed; // each work's call is its own
    for (const bounds::work w : bounds::kWorks) {
        ref::SplitMix64 rng(7);
        instance inst = bounds::work_factory(blob, w)(rng);
        inst.run(inst.ctx);
        inst.run(inst.ctx);
        const bool loads = w == bounds::work::load || w == bounds::work::load_checked;
        EXPECT_EQ(inst.layout.rfind("arena@0x", 0), 0u) << inst.layout;
        EXPECT_EQ(inst.layout.find(";blob@0x") != std::string::npos, loads) << inst.layout;
        EXPECT_EQ(inst.layout.find(";out_im@0x") != std::string::npos, !loads) << inst.layout;
        // A run draws an offset for each buffer, the two work buffers among them, and a load draws
        // none: so the two builds' buffers are placed alike.
        ref::SplitMix64 same(7);
        for (int i = 0; i < (loads ? 0 : 6); ++i) {
            same.below(kOffsetSlots);
        }
        EXPECT_EQ(rng.next(), same.next());
        timed.insert(inst.run);
        inst.release();
        EXPECT_EQ(bounds::work_named(bounds::name(w)), w);
    }
    EXPECT_EQ(timed.size(), bounds::kWorks.size());
    EXPECT_FALSE(bounds::work_named("").has_value());
    EXPECT_FALSE(bounds::work_named("run-").has_value());

    ref::SplitMix64 rng(7);
    const auto bad = std::make_shared<const bytes>(bytes(64, 0));
    const auto in_place = std::make_shared<const bytes>(planner::plan_blob(1024, false, true));
    for (const bounds::work w : bounds::kWorks) {
        EXPECT_THROW(bounds::work_factory(bad, w)(rng), std::runtime_error);
    }
    EXPECT_THROW(bounds::work_factory(in_place, bounds::work::run)(rng), std::runtime_error);
    EXPECT_THROW(bounds::work_factory(in_place, bounds::work::run_checked)(rng),
                 std::runtime_error);
}

} // namespace
