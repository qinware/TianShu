#include <tianshu/resources/hierarchy.hpp>
#include "test_assert.hpp"

#include <atomic>
#include <barrier>
#include <optional>
#include <thread>
#include <type_traits>

namespace {

using namespace TianShu::Resources;
using TianShu::TestSupport::TestCounter;

static_assert(!std::is_copy_constructible_v<PathReservation>);
static_assert(!std::is_move_assignable_v<PathReservation>);
static_assert(std::is_nothrow_move_constructible_v<PathReservation>);
static_assert(!std::is_copy_constructible_v<PathCharge>);
static_assert(!std::is_move_assignable_v<PathCharge>);
static_assert(std::is_nothrow_move_constructible_v<PathCharge>);

void testB08X01X13(TestCounter& t)
{
    // B08: root=100, childA=80, childB=80 -> A takes 70, B asks 40 rejected (root stays 70, B stays 0);
    // A releases 10 -> B takes 40 succeeds!
    auto root = BudgetNode::createRoot(100);
    TS_REQUIRE(t, root.has_value());
    auto childA = root->createChild(80);
    auto childB = root->createChild(80);
    TS_REQUIRE(t, childA.has_value() && childB.has_value() && childA->depth() == 2);

    auto rA = childA->reserve(70);
    TS_REQUIRE(t, rA.has_value());
    auto cA = rA->commit(70);
    TS_REQUIRE(t, cA.has_value());
    TS_CHECK(t, root->snapshot().occupied == 70 && childA->snapshot().occupied == 70);

    auto rB1 = childB->reserve(40);
    TS_CHECK(t, !rB1 && rB1.error() == PathBudgetError::Insufficient);
    TS_CHECK(t, root->snapshot().occupied == 70 && childB->snapshot().occupied == 0);

    // X13: over-partial release fails without changing path
    auto badPartial = cA->releasePartial(71);
    TS_CHECK(t, !badPartial && badPartial.error() == PathBudgetError::AmountExceedsRemaining &&
        root->snapshot().occupied == 70);

    TS_CHECK(t, cA->releasePartial(10).has_value());
    TS_CHECK(t, root->snapshot().occupied == 60 && childA->snapshot().occupied == 60);

    auto rB2 = childB->reserve(40);
    TS_REQUIRE(t, rB2.has_value());
    auto cB = rB2->commit(40);
    TS_REQUIRE(t, cB.has_value());
    TS_CHECK(t, root->snapshot().occupied == 100 && childB->snapshot().occupied == 40);

    // X13: lowering limit below committed fails preserving limit
    auto badLower = root->setHardLimit(99);
    TS_CHECK(t, !badLower && badLower.error() == PathBudgetError::LimitBelowCommitted &&
        root->snapshot().limit == 100);

    cA->release();
    cB->release();
    TS_CHECK(t, root->snapshot().occupied == 0 && childA->snapshot().occupied == 0 && childB->snapshot().occupied == 0);

    // Anti-example: root=100, leaf=10; concurrent leaf reserve(60) MUST NEVER cause root reserve(100) to spuriously fail!
    {
        auto rNode = BudgetNode::createRoot(100);
        auto lNode = rNode->createChild(10);
        TS_REQUIRE(t, rNode.has_value() && lNode.has_value());
        std::barrier sync{2};
        std::atomic<bool> rootEverFailed{false};
        std::jthread tLeaf([&] {
            for (int i = 0; i < 200; ++i) {
                sync.arrive_and_wait();
                auto fail = lNode->reserve(60);
                (void)fail;
                sync.arrive_and_wait();
            }
        });
        std::jthread tRoot([&] {
            for (int i = 0; i < 200; ++i) {
                sync.arrive_and_wait();
                auto ok = rNode->reserve(100);
                if (!ok) {
                    rootEverFailed.store(true);
                } else {
                    ok->revoke();
                }
                sync.arrive_and_wait();
            }
        });
        tLeaf.join();
        tRoot.join();
        TS_CHECK(t, !rootEverFailed.load() && rNode->snapshot().reserved == 0);
    }

    // X01: Destroying external leaf & root owners while PathCharge is still held -> refunds cleanly once along original path!
    {
        std::optional<PathCharge> orphanCharge;
        {
            auto rTmp = BudgetNode::createRoot(100);
            auto lTmp = rTmp->createChild(50);
            auto res = lTmp->reserve(40);
            TS_REQUIRE(t, res.has_value());
            auto chg = res->commit(40);
            TS_REQUIRE(t, chg.has_value());
            orphanCharge.emplace(std::move(*chg));
        }
        // Both rTmp and lTmp external owners are gone; PathCharge still refunds safely!
        orphanCharge->release();
        TS_CHECK(t, !orphanCharge->valid());
    }
}

} // namespace

int main()
{
    TestCounter t;
    testB08X01X13(t);
    return t.finish("C17_Resources_Hierarchy");
}
