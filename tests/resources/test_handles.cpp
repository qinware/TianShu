#include <tianshu/handles.hpp>
#include "test_assert.hpp"

#include <atomic>
#include <barrier>
#include <memory>
#include <new>
#include <thread>
#include <type_traits>
#include <vector>

namespace {

using namespace TianShu;
using TianShu::TestSupport::TestCounter;

struct BaseObj { virtual ~BaseObj() = default; int b = 1; };
struct DerivedObj : BaseObj { int d = 2; };
struct OtherObj { int x = 3; };

// M07: AcquiredHandle is move-construct-only and forbids borrowing from temporaries
static_assert(!std::is_copy_constructible_v<AcquiredHandle<DerivedObj>>);
static_assert(!std::is_move_assignable_v<AcquiredHandle<DerivedObj>>);
static_assert(std::is_nothrow_move_constructible_v<AcquiredHandle<DerivedObj>>);
template<class A>
concept CanGetTemp = requires(A&& a) { std::move(a).get(); };
static_assert(!CanGetTemp<AcquiredHandle<DerivedObj>>);
static_assert(!CanGetTemp<const AcquiredHandle<DerivedObj>>);

void testA10M07X03X14(TestCounter& t)
{
    // 1. Cross-table isolation: two tables both allocate index 0, gen 1 -> swapping handles fails WrongInstance!
    {
        HandleTable t1;
        HandleTable t2;
        auto h1 = t1.emplace<int>(111);
        auto h2 = t2.emplace<int>(222);
        TS_REQUIRE(t, h1.has_value() && h2.has_value());

        auto cross = t1.acquire<int>(*h2);
        TS_CHECK(t, !cross && cross.error() == HandleError::WrongInstance);
        auto ok = t1.acquire<int>(*h1);
        TS_CHECK(t, ok.has_value() && ok->get() == 111);
    }

    // 2. M07: Exact type matching & constness enforcement (no implicit base conversion, no stripping const!)
    {
        HandleTable tbl;
        auto hMut = tbl.emplace<DerivedObj>();
        auto hConst = tbl.emplaceConst<DerivedObj>();
        TS_REQUIRE(t, hMut.has_value() && hConst.has_value());

        // Mutable object can be acquired as T or const T
        TS_CHECK(t, tbl.acquire<DerivedObj>(*hMut).has_value());
        TS_CHECK(t, tbl.acquire<const DerivedObj>(*hMut).has_value());
        // Base class and unrelated type rejected BEFORE acquiring lease!
        auto asBase = tbl.acquire<BaseObj>(*hMut);
        auto asOther = tbl.acquire<OtherObj>(*hMut);
        TS_CHECK(t, !asBase && asBase.error() == HandleError::WrongType);
        TS_CHECK(t, !asOther && asOther.error() == HandleError::WrongType);

        // Const object allows const T, REJECTS mutable T!
        TS_CHECK(t, tbl.acquire<const DerivedObj>(*hConst).has_value());
        auto stripConst = tbl.acquire<DerivedObj>(*hConst);
        TS_CHECK(t, !stripConst && stripConst.error() == HandleError::ConstViolation);
    }

    // 3. X03: Same-address HandleTable reconstruction rejects old handle!
    {
        alignas(HandleTable) std::byte buf[sizeof(HandleTable)];
        HandleTable* pt1 = ::new (static_cast<void*>(buf)) HandleTable{};
        auto hOld = pt1->emplace<int>(42);
        TS_REQUIRE(t, hOld.has_value());
        pt1->~HandleTable();

        HandleTable* pt2 = ::new (static_cast<void*>(buf)) HandleTable{};
        auto hNew = pt2->emplace<int>(99);
        TS_REQUIRE(t, hNew.has_value());
        auto stale = pt2->acquire<int>(*hOld);
        TS_CHECK(t, !stale && stale.error() == HandleError::WrongInstance);
        TS_CHECK(t, pt2->acquire<int>(*hNew).has_value() && pt2->acquire<int>(*hNew)->get() == 99);
        pt2->~HandleTable();
    }

    // 4. X03 + X14: Small generation exhaustion retires slot permanently; slot NOT reused while lease held!
    {
        HandleTable tbl{/*generationBits=*/8};
        auto hFirst = tbl.emplace<int>(1);
        TS_REQUIRE(t, hFirst.has_value());
        Handle cur = *hFirst;

        // Hold active lease during remove: new acquire rejected, existing lease keeps object alive,
        // slot stays occupied (liveCount==1) until lease drops!
        {
            auto guard = tbl.acquire<int>(cur);
            TS_REQUIRE(t, guard.has_value());
            TS_CHECK(t, tbl.remove(cur).has_value());
            auto late = tbl.acquire<int>(cur);
            TS_CHECK(t, !late && late.error() == HandleError::Closed);
            TS_CHECK(t, guard->get() == 1 && tbl.liveCount() == 1);
        }
        TS_CHECK(t, tbl.liveCount() == 0);

        // Exhaust generations 2..255 on slot 0
        for (int g = 2; g <= 255; ++g) {
            auto h = tbl.emplace<int>(g);
            TS_REQUIRE(t, h.has_value());
            TS_CHECK(t, tbl.remove(*h).has_value());
        }
        TS_CHECK(t, tbl.retiredSlotCount() == 1);
        auto afterRetire = tbl.emplace<int>(777);
        TS_REQUIRE(t, afterRetire.has_value());
        TS_CHECK(t, !tbl.acquire<int>(*hFirst).has_value());
    }

    // 5. Concurrent acquire vs remove + growth keeps live leased objects completely valid
    {
        HandleTable tbl;
        auto target = tbl.emplace<std::atomic<int>>(55);
        TS_REQUIRE(t, target.has_value());

        std::barrier sync{2};
        std::atomic<bool> ok{true};
        std::jthread reader([&] {
            sync.arrive_and_wait();
            for (int i = 0; i < 100; ++i) {
                auto g = tbl.acquire<std::atomic<int>>(*target);
                if (g.has_value()) {
                    if (g->get().load() != 55) {
                        ok.store(false);
                    }
                }
            }
        });
        std::jthread remover([&] {
            sync.arrive_and_wait();
            // Trigger growth concurrently while reader acquires & releases target
            std::vector<Handle> extra;
            for (int i = 0; i < 32; ++i) {
                if (auto h = tbl.emplace<int>(i)) {
                    extra.push_back(*h);
                }
            }
            (void)tbl.remove(*target);
        });
        reader.join();
        remover.join();
        TS_CHECK(t, ok.load());
    }
}

} // namespace

int main()
{
    TestCounter t;
    testA10M07X03X14(t);
    return t.finish("C21_Handles");
}
