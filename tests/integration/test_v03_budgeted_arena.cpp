#include <tianshu/memory/arena.hpp>
#include <tianshu/memory/budgeted.hpp>
#include <tianshu/resources/budget.hpp>
#include "memory_tracked/memory_tracked.hpp"
#include "test_assert.hpp"

#include <memory_resource>
#include <vector>

namespace {

using namespace TianShu::Memory;
using namespace TianShu::Resources;
using namespace TianShu::Diagnostics;
using TianShu::TestSupport::TestCounter;

// V03 CASE1: C08 + C09 (BudgetedResource + Budget, verifying B03, B05, B06)
void testCase1BudgetedAndSingleLedger(TestCounter& t)
{
    static_assert(BudgetProvider<Budget>);

    // B05: Swap standard pool and BudgetedResource order!
    // Order A: Pool -> BudgetedResource -> new_delete (budget limits pool retained blocks!)
    {
        Budget budget{16384};
        BudgetedResource<Budget> budgeted{budget, *std::pmr::new_delete_resource()};
        {
            std::pmr::unsynchronized_pool_resource pool{&budgeted};
            // Account for any STL-internal container metadata allocated at construction
            // (e.g. MSVC Debug _Container_proxy for internal pmr::vector<_Pool>).
            const std::size_t baselineOccupied = budget.snapshot().occupied;

            void* p = pool.allocate(128, 16);
            TS_CHECK(t, budget.snapshot().occupied > baselineOccupied);
            pool.deallocate(p, 128, 16);
            // Pool still retains block -> budget remains occupied until pool.release()!
            TS_CHECK(t, budget.snapshot().occupied > baselineOccupied);
            pool.release();
            TS_CHECK(t, budget.snapshot().occupied == baselineOccupied && budget.snapshot().reserved == 0);
        }
        TS_CHECK(t, budget.snapshot().occupied == 0 && budget.snapshot().reserved == 0);
    }

    // Order B: BudgetedResource -> Pool -> new_delete (budget counts caller live requests; pool retains underneath)
    {
        Budget budget{16384};
        std::pmr::unsynchronized_pool_resource pool{std::pmr::new_delete_resource()};
        BudgetedResource<Budget> budgeted{budget, pool};

        void* p = budgeted.allocate(128, 16);
        TS_CHECK(t, budget.snapshot().occupied >= 128);
        budgeted.deallocate(p, 128, 16);
        // Caller returned to pool -> budget drops to 0 immediately even before pool.release()!
        TS_CHECK(t, budget.snapshot().occupied == 0);
        pool.release();
    }
}

// V03 CASE2: C08 + C09 + C10 + C12 (+ C11 Diagnostics), verifying X08 isolated vs shared budget!
void testCase2BudgetedArenaWithTracking(TestCounter& t)
{
    // X08: limit 100: business reserves 60, sink retains 20, business requests 40:
    // Isolated sink budget -> 40 succeeds! Shared budget -> 40 rejected!
    {
        struct BudgetedSink
        {
            Budget* sinkBudget = nullptr;
            std::optional<Charge> retained;
            bool operator()(const EventView&)
            {
                if (sinkBudget != nullptr && !retained.has_value()) {
                    auto r = sinkBudget->reserve(20);
                    if (!r) return false;
                    auto c = r->commit(20);
                    if (!c) return false;
                    retained.emplace(std::move(*c));
                }
                return true;
            }
        };

        // Isolated budgets
        {
            Budget bizBudget{100};
            Budget sinkBudget{100};
            BudgetedSink sink{&sinkBudget, std::nullopt};
            EventDispatcher<BudgetedSink> disp{sink};

            auto r1 = bizBudget.reserve(60);
            auto c1 = r1->commit(60);
            (void)disp.emit("biz.alloc", {});
            TS_CHECK(t, sinkBudget.snapshot().occupied == 20 && bizBudget.snapshot().occupied == 60);
            auto r2 = bizBudget.reserve(40);
            TS_CHECK(t, r2.has_value()); // succeeds when isolated!
            r2->revoke();
            c1->release();
            sink.retained->release();
            TS_CHECK(t, bizBudget.snapshot().occupied == 0 && sinkBudget.snapshot().occupied == 0);
        }

        // Shared budget
        {
            Budget sharedBudget{100};
            BudgetedSink sink{&sharedBudget, std::nullopt};
            EventDispatcher<BudgetedSink> disp{sink};

            auto r1 = sharedBudget.reserve(60);
            auto c1 = r1->commit(60);
            (void)disp.emit("biz.alloc", {});
            TS_CHECK(t, sharedBudget.snapshot().occupied == 80);
            auto r2 = sharedBudget.reserve(40);
            TS_CHECK(t, !r2.has_value() && r2.error() == BudgetError::Insufficient); // rejected when shared!
            c1->release();
            sink.retained->release();
            TS_CHECK(t, sharedBudget.snapshot().occupied == 0);
        }
    }

    // Full 5-component pipeline: Arena -> BudgetedResource<Budget> -> TrackedResource<Sink> -> new_delete
    {
        struct RejectingSink
        {
            int count = 0;
            bool operator()(const EventView&) noexcept
            {
                ++count;
                return false; // reject every notification; must NOT affect arena or budget!
            }
        };

        RejectingSink sink;
        TrackedResource<RejectingSink> tracked{*std::pmr::new_delete_resource(), sink};
        Budget budget{4096};
        BudgetedResource<Budget> budgeted{budget, tracked};

        {
            Arena arena{{&budgeted, 256, 256}};
            auto m = arena.mark();
            TS_REQUIRE(t, m.has_value());
            auto a1 = arena.allocate(128, 16);
            auto a2 = arena.allocate(200, 16);
            TS_REQUIRE(t, a1.has_value() && a2.has_value());
            TS_CHECK(t, budget.snapshot().occupied >= 512);
            TS_CHECK(t, arena.rewind(*m).has_value());
        }

        TS_CHECK(t, budget.snapshot().occupied == 0 && budget.snapshot().reserved == 0);
        const auto st = tracked.stats();
        TS_CHECK(t, st.currentBytes == 0 && st.allocations == st.deallocations && st.droppedEvents > 0);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testCase1BudgetedAndSingleLedger(t);
    testCase2BudgetedArenaWithTracking(t);
    return t.finish("V03_BudgetedArena");
}
