#include <tianshu/resources/budget.hpp>
#include "test_assert.hpp"

#include <atomic>
#include <barrier>
#include <thread>
#include <type_traits>

namespace {

using namespace TianShu::Resources;
using TianShu::TestSupport::TestCounter;

// M07: Reservation & Charge are move-construct-only (no copy, no move assignment)
static_assert(!std::is_copy_constructible_v<Reservation>);
static_assert(!std::is_copy_assignable_v<Reservation>);
static_assert(std::is_nothrow_move_constructible_v<Reservation>);
static_assert(!std::is_move_assignable_v<Reservation>);
static_assert(!std::is_copy_constructible_v<Charge>);
static_assert(!std::is_copy_assignable_v<Charge>);
static_assert(std::is_nothrow_move_constructible_v<Charge>);
static_assert(!std::is_move_assignable_v<Charge>);

void testB03B07X13(TestCounter& t)
{
    // B03: limit 100, reserve 64 -> before & after commit, requesting 37 fails!
    {
        Budget budget{100};
        auto r1 = budget.reserve(64);
        TS_REQUIRE(t, r1.has_value());
        TS_CHECK(t, !budget.reserve(37).has_value());

        // Zero reserve & invalid commit rejected while preserving reservation
        auto z = budget.reserve(0);
        TS_CHECK(t, !z && z.error() == BudgetError::InvalidArgument);
        auto bad0 = r1->commit(0);
        auto badOver = r1->commit(65);
        TS_CHECK(t, !bad0 && bad0.error() == BudgetError::InvalidArgument && r1->valid());
        TS_CHECK(t, !badOver && badOver.error() == BudgetError::InvalidArgument && r1->valid());

        // Commit 64 atomically
        auto c1 = r1->commit(64);
        TS_REQUIRE(t, c1.has_value() && !r1->valid());
        TS_CHECK(t, !budget.reserve(37).has_value());
        const auto s = budget.snapshot();
        TS_CHECK(t, s.limit == 100 && s.reserved == 0 && s.occupied == 64 && s.available() == 36);

        // X13: over-partial release fails without altering remaining or balance
        auto overRel = c1->releasePartial(65);
        TS_CHECK(t, !overRel && overRel.error() == BudgetError::AmountExceedsRemaining);
        TS_CHECK(t, c1->remaining() == 64 && budget.snapshot().occupied == 64);

        TS_CHECK(t, c1->releasePartial(0).has_value() && c1->remaining() == 64);
        TS_CHECK(t, c1->releasePartial(16).has_value() && c1->remaining() == 48 &&
            budget.snapshot().occupied == 48);
        c1->release();
        TS_CHECK(t, !c1->valid() && budget.snapshot().occupied == 0);
    }

    // B07: hard limit 100, occupied 60 + reserved 20 -> setHardLimit(70) rejected, 80 succeeds;
    // external admission policy target 70 blocks new 1 at 80 and 70, allows 1 at 69.
    {
        Budget budget{100};
        auto rOcc = budget.reserve(60);
        auto cOcc = rOcc->commit(60);
        auto rPend = budget.reserve(20);
        TS_REQUIRE(t, cOcc.has_value() && rPend.has_value());

        auto failLower = budget.setHardLimit(70);
        TS_CHECK(t, !failLower && failLower.error() == BudgetError::LimitBelowCommitted);
        TS_CHECK(t, budget.snapshot().limit == 100);

        // External policy gate (separate from hard limit)
        std::size_t softTarget = 70;
        auto tryAdmit = [&](std::size_t n) -> std::expected<Reservation, BudgetError> {
            const auto snap = budget.snapshot();
            const std::size_t committed = snap.reserved + snap.occupied;
            if (committed > softTarget || n > softTarget - committed) {
                return std::unexpected(BudgetError::Insufficient);
            }
            return budget.reserve(n);
        };

        // Original pending 20 still commits cleanly!
        auto cPend = rPend->commit(20);
        TS_REQUIRE(t, cPend.has_value());
        TS_CHECK(t, !tryAdmit(1).has_value()); // committed 80 > 70

        TS_CHECK(t, cPend->releasePartial(10).has_value()); // committed 70 == 70
        TS_CHECK(t, !tryAdmit(1).has_value());

        TS_CHECK(t, cPend->releasePartial(1).has_value()); // committed 69 < 70
        auto rOne = tryAdmit(1);
        TS_CHECK(t, rOne.has_value());
        rOne->revoke();
        cPend->release();
        cOcc->release();
        TS_CHECK(t, budget.snapshot().occupied == 0 && budget.snapshot().reserved == 0);
    }

    // Concurrent contention: two threads race to reserve 60 out of 100 across 200 rounds -> at most 1 wins each round
    {
        Budget budget{100};
        std::barrier syncPoint{2};
        std::atomic<int> roundWins{0};
        std::atomic<bool> invariantOk{true};

        auto worker = [&](int id) {
            (void)id;
            for (int r = 0; r < 200; ++r) {
                syncPoint.arrive_and_wait();
                auto res = budget.reserve(60);
                if (res.has_value()) {
                    roundWins.fetch_add(1, std::memory_order_relaxed);
                }
                syncPoint.arrive_and_wait();
                const auto snap = budget.snapshot();
                if (snap.reserved + snap.occupied > snap.limit) {
                    invariantOk.store(false);
                }
                if (roundWins.load(std::memory_order_relaxed) != 1) {
                    invariantOk.store(false);
                }
                if (res.has_value()) {
                    res->revoke();
                }
                syncPoint.arrive_and_wait();
                if (id == 0) {
                    roundWins.store(0, std::memory_order_relaxed);
                }
            }
        };

        std::jthread t0(worker, 0);
        std::jthread t1(worker, 1);
        t0.join();
        t1.join();
        TS_CHECK(t, invariantOk.load() && budget.snapshot().reserved == 0);
    }

    // X01: Charge safely refunds even after external Budget handle is destroyed
    {
        auto optCharge = [&]() {
            Budget temp{128};
            auto r = temp.reserve(64);
            return r->commit(64);
        }();
        TS_REQUIRE(t, optCharge.has_value());
        optCharge->release();
        TS_CHECK(t, !optCharge->valid());
    }
}

} // namespace

int main()
{
    TestCounter t;
    testB03B07X13(t);
    return t.finish("C09_Resources_Budget");
}
