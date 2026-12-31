#include "../../src/storage/slots_internal.hpp"
#include "test_assert.hpp"

#include <cstdint>
#include <stdexcept>
#include <vector>

namespace {

using namespace TianShu::Collections;
using TianShu::TestSupport::TestCounter;

// E01: throwing element testing strong exception guarantee on empty-slot reuse AND table growth!
struct ThrowOnTrigger
{
    static inline int copyFailAt = 0;
    static inline int copyCount = 0;
    static inline int liveCount = 0;

    int value = 0;

    explicit ThrowOnTrigger(int v, bool throwNow = false)
        : value(v)
    {
        if (throwNow) {
            throw std::runtime_error("ctor fail");
        }
        ++liveCount;
    }

    ThrowOnTrigger(const ThrowOnTrigger& other)
        : value(other.value)
    {
        ++copyCount;
        if (copyFailAt > 0 && copyCount == copyFailAt) {
            throw std::runtime_error("growth copy fail");
        }
        ++liveCount;
    }

    ~ThrowOnTrigger() noexcept { --liveCount; }
};

void testX03X14E01(TestCounter& t)
{
    // 1. Small 8-bit generation exhaustion: reuse slot 0 through gen 255 -> delete permanently retires slot 0!
    {
        SlotTable<int, std::uint8_t> table;
        auto first = table.emplace(100);
        TS_REQUIRE(t, first.has_value() && first->index == 0 && first->generation == 1);

        SlotKey<std::uint8_t> cur = *first;
        for (int gen = 1; gen < 255; ++gen) {
            TS_CHECK(t, table.find(cur) != nullptr && *table.find(cur) == 100 + gen - 1);
            TS_CHECK(t, table.erase(cur));
            // Old key MUST immediately fail lookup!
            TS_CHECK(t, table.find(cur) == nullptr);
            auto next = table.emplace(100 + gen);
            TS_REQUIRE(t, next.has_value() && next->index == 0 && next->generation == static_cast<std::uint8_t>(gen + 1));
            // Stale first key never matches newly reused slot!
            TS_CHECK(t, table.find(*first) == nullptr);
            cur = *next;
        }

        // Generation 255 is STILL lookup-able, then erasing retires slot 0 permanently!
        TS_CHECK(t, cur.generation == 255 && table.find(cur) != nullptr);
        TS_CHECK(t, table.erase(cur));
        TS_CHECK(t, table.retiredCount() == 1 && table.freeCount() == 0);
        // Next insert MUST allocate slot 1, NEVER recycling retired slot 0 back to generation 1!
        auto afterRetire = table.emplace(999);
        TS_REQUIRE(t, afterRetire.has_value() && afterRetire->index == 1 && afterRetire->generation == 1);
        TS_CHECK(t, table.find(*first) == nullptr && table.find(cur) == nullptr);
    }

    // 2. E01: Strong exception safety on empty-slot reuse AND growth copy failure!
    {
        ThrowOnTrigger::copyFailAt = 0;
        ThrowOnTrigger::copyCount = 0;
        ThrowOnTrigger::liveCount = 0;
        {
            SlotTable<ThrowOnTrigger> table;
            std::vector<SlotKey<std::uint32_t>> keys;
            // Fill initial capacity (8)
            for (int i = 0; i < 8; ++i) {
                auto k = table.emplace(i * 10);
                TS_REQUIRE(t, k.has_value());
                keys.push_back(*k);
            }
            TS_CHECK(t, ThrowOnTrigger::liveCount == 8);

            // Erase slot 2 -> free list has slot 2 (gen 2)
            TS_CHECK(t, table.erase(keys[2]));
            TS_CHECK(t, table.freeCount() == 1 && ThrowOnTrigger::liveCount == 7);

            // Reuse slot 2 with throwing ctor -> slot 2 stays in free list with gen 2, no key published!
            bool caughtReuse = false;
            try {
                (void)table.emplace(999, /*throwNow=*/true);
            } catch (const std::runtime_error&) {
                caughtReuse = true;
            }
            TS_CHECK(t, caughtReuse && table.freeCount() == 1 && ThrowOnTrigger::liveCount == 7);

            // Re-insert into slot 2 cleanly -> gets exact gen 2
            auto kReuse = table.emplace(20);
            TS_REQUIRE(t, kReuse.has_value() && kReuse->index == 2 && kReuse->generation == 2);
            keys[2] = *kReuse;
            TS_CHECK(t, ThrowOnTrigger::liveCount == 8);

            // Trigger growth (9th element) with copy failure on 3rd migrated element -> all 8 originals preserved!
            ThrowOnTrigger::copyCount = 0;
            ThrowOnTrigger::copyFailAt = 3;
            bool caughtGrow = false;
            try {
                (void)table.emplace(80);
            } catch (const std::runtime_error&) {
                caughtGrow = true;
            }
            ThrowOnTrigger::copyFailAt = 0;
            TS_CHECK(t, caughtGrow && table.size() == 8 && ThrowOnTrigger::liveCount == 8);
            for (int i = 0; i < 8; ++i) {
                auto* ptr = table.find(keys[static_cast<std::size_t>(i)]);
                TS_CHECK(t, ptr != nullptr && ptr->value == i * 10);
            }
        }
        // Every single constructed object destroyed symmetrically!
        TS_CHECK(t, ThrowOnTrigger::liveCount == 0);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testX03X14E01(t);
    return t.finish("C19_Collections_Slots");
}
