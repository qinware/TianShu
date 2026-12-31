#include <tianshu/memory/arena.hpp>
#include "test_assert.hpp"

#include <cstddef>
#include <memory_resource>
#include <new>

namespace {

using namespace TianShu::Memory;
using TianShu::TestSupport::TestCounter;

class CountingFailUpstream final : public std::pmr::memory_resource
{
public:
    bool failNext = false;
    int allocCalls = 0;
    int successAllocCalls = 0;
    int deallocCalls = 0;
    std::size_t liveBytes = 0;

protected:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        ++allocCalls;
        if (failNext) {
            failNext = false;
            throw std::bad_alloc{};
        }
        void* p = std::pmr::new_delete_resource()->allocate(bytes, alignment);
        ++successAllocCalls;
        liveBytes += bytes;
        return p;
    }

    void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override
    {
        ++deallocCalls;
        liveBytes -= bytes;
        std::pmr::new_delete_resource()->deallocate(p, bytes, alignment);
    }

    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
    {
        return this == &other;
    }
};

void testNestedMarksRetainedCapAndSameAddressReconstruct(TestCounter& t)
{
    CountingFailUpstream up;
    {
        Arena arena{{&up, /*blockSize=*/256, /*maxRetainedBytes=*/256}};

        // Invalid alignment rejected before touching upstream
        auto badAlign = arena.allocate(16, 3);
        TS_CHECK(t, !badAlign && badAlign.error() == ArenaError::InvalidAlignment && up.allocCalls == 0);

        // Zero-byte allocation succeeds without upstream call
        auto zero = arena.allocate(0, 8);
        TS_CHECK(t, zero.has_value() && zero->empty() && up.allocCalls == 0);

        // P02: in-block allocations incur 0 additional upstream calls
        auto p1 = arena.allocate(64, 16);
        TS_REQUIRE(t, p1.has_value() && up.allocCalls == 1);
        auto p2 = arena.allocate(64, 16);
        TS_REQUIRE(t, p2.has_value() && up.allocCalls == 1);

        // Take two marks A, B at identical offset -> rewinding A before B must fail (LIFO)!
        auto markA = arena.mark();
        auto markB = arena.mark();
        TS_REQUIRE(t, markA.has_value() && markB.has_value());
        auto wrongOrder = arena.rewind(*markA);
        TS_CHECK(t, !wrongOrder && wrongOrder.error() == ArenaError::InvalidMark);

        // Commit B preserves inner allocation; duplicate B copy cannot be consumed twice (M07)
        ArenaMark markBCopy = *markB;
        auto innerB = arena.allocate(64, 16);
        TS_REQUIRE(t, innerB.has_value());
        innerB->front() = std::byte{0x77};
        TS_CHECK(t, arena.commit(*markB).has_value());
        TS_CHECK(t, !arena.commit(markBCopy).has_value());
        TS_CHECK(t, innerB->front() == std::byte{0x77});

        // Take mark C, trigger second regular block + oversized block + failed growth (X13)
        auto markC = arena.mark();
        TS_REQUIRE(t, markC.has_value());
        auto block2Alloc = arena.allocate(200, 16); // allocates 2nd 256B block
        auto oversized = arena.allocate(1024, 16);  // allocates oversized block
        TS_REQUIRE(t, block2Alloc.has_value() && oversized.has_value());
        TS_CHECK(t, arena.oversizedBlockCount() == 1);

        // Inject growth failure -> existing addresses & mark C intact!
        up.failNext = true;
        auto failedGrow = arena.allocate(200, 16);
        TS_CHECK(t, !failedGrow && failedGrow.error() == ArenaError::AllocationFailed);
        TS_CHECK(t, innerB->front() == std::byte{0x77});

        // Rewind C: oversized block freed immediately, empty 2nd regular block retained up to 256B cap
        TS_CHECK(t, arena.rewind(*markC).has_value());
        TS_CHECK(t, arena.oversizedBlockCount() == 0 && arena.retainedEmptyBytes() == 256);
        TS_CHECK(t, innerB->front() == std::byte{0x77});

        // X13: reusing retained empty block incurs ZERO upstream allocations!
        const int callsBeforeReuse = up.allocCalls;
        auto reused = arena.allocate(200, 16);
        TS_REQUIRE(t, reused.has_value() && up.allocCalls == callsBeforeReuse && arena.retainedEmptyBytes() == 0);

        // Rewind A reclaims everything after A (including B's committed allocation!)
        TS_CHECK(t, arena.rewind(*markA).has_value());
        TS_CHECK(t, arena.retainedEmptyBytes() <= 256);
    }
    TS_CHECK(t, up.liveBytes == 0 && up.successAllocCalls == up.deallocCalls && up.allocCalls == up.deallocCalls + 1);

    // X02: same-address Arena reconstruction via placement-new MUST reject old mark even with sequence 1!
    alignas(Arena) std::byte storage[sizeof(Arena)];
    Arena* a1 = ::new (static_cast<void*>(storage)) Arena{{&up, 128, 0}};
    auto oldMark = a1->mark();
    TS_REQUIRE(t, oldMark.has_value());
    a1->~Arena();

    Arena* a2 = ::new (static_cast<void*>(storage)) Arena{{&up, 128, 0}};
    auto newMark = a2->mark();
    TS_REQUIRE(t, newMark.has_value());
    auto staleRes = a2->rewind(*oldMark);
    TS_CHECK(t, !staleRes && staleRes.error() == ArenaError::InvalidMark);
    TS_CHECK(t, a2->rewind(*newMark).has_value());
    a2->~Arena();
    TS_CHECK(t, up.liveBytes == 0);
}

} // namespace

int main()
{
    TestCounter t;
    testNestedMarksRetainedCapAndSameAddressReconstruct(t);
    return t.finish("C10_Memory_Arena");
}
