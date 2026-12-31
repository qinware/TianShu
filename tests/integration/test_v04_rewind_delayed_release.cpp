#include <tianshu/buffers.hpp>
#include <tianshu/io/reader.hpp>
#include <tianshu/memory/arena.hpp>
#include <tianshu/memory/budgeted.hpp>
#include <tianshu/resources/budget.hpp>
#include "io/memory_reader.hpp"
#include "test_assert.hpp"

#include <array>
#include <cstring>
#include <memory_resource>
#include <optional>
#include <thread>

namespace {

using namespace TianShu::Buffers;
using namespace TianShu::IO;
using namespace TianShu::Memory;
using namespace TianShu::Resources;
using TianShu::TestSupport::TestCounter;

// V04: Arena rewindable block cannot be adopted directly; copy to budgeted independent block,
// rewind arena, switch active provider, and perform delayed cross-thread release (B04, X02, X13).
void testV04RewindAndDelayedRelease(TestCounter& t)
{
    Budget ledgerA{4096};
    Budget ledgerB{4096};
    BudgetedResource<Budget> budgetedA{ledgerA, *std::pmr::new_delete_resource()};
    BudgetedResource<Budget> budgetedB{ledgerB, *std::pmr::new_delete_resource()};

    // Active provider pointer starts on A, will later switch to B
    std::pmr::memory_resource* activeProvider = &budgetedA;

    Arena arena{{std::pmr::new_delete_resource(), 512, 512}};
    auto mark = arena.mark();
    TS_REQUIRE(t, mark.has_value());

    auto scratch = arena.allocate(5, 1);
    TS_REQUIRE(t, scratch.has_value());
    std::memcpy(scratch->data(), "HELLO", 5);

    // X02: direct adoption of rewindable arena block MUST be rejected (writable/rewindable aliases not revoked!)
    int dummyOwner = 1;
    auto rejectDirect = Buffer::adopt(
        dummyOwner,
        *scratch,
        [](int&&) noexcept {},
        /*writableAliasesRevoked=*/false);
    TS_CHECK(t, !rejectDirect && rejectDirect.error() == BufferError::WritableAliasPresent);

    // Explicitly copy into budgeted independent block (charged to ledgerA)
    auto stableBuf = Buffer::copyFrom(*scratch, activeProvider);
    TS_REQUIRE(t, stableBuf.has_value());
    const std::size_t chargedOnA = ledgerA.snapshot().occupied;
    TS_CHECK(t, chargedOnA > 0 && ledgerB.snapshot().occupied == 0);

    // Rewind arena immediately; overwrite arena memory to prove independence
    TS_CHECK(t, arena.rewind(*mark).has_value());
    auto overwrite = arena.allocate(5, 1);
    TS_REQUIRE(t, overwrite.has_value());
    std::memset(overwrite->data(), 0xFF, 5);

    // Build MemoryReader on slice [1, 4) -> "ELL" and destroy original stableBuf
    auto slice = stableBuf->slice(1, 3);
    TS_REQUIRE(t, slice.has_value());
    auto reader = MemoryReader::fromBuffer(std::move(*slice));
    TS_REQUIRE(t, reader.has_value());
    stableBuf = Buffer{};

    // B04: switch active provider to ledgerB before cross-thread delayed release!
    activeProvider = &budgetedB;
    auto otherBuf = Buffer::copyFrom(std::as_bytes(std::span{"XYZ", 3}), activeProvider);
    TS_REQUIRE(t, otherBuf.has_value());
    TS_CHECK(t, ledgerB.snapshot().occupied > 0 && ledgerA.snapshot().occupied == chargedOnA);

    // Hand off reader to another thread, read "ELL", and drop it there -> ledgerA refunds ONCE!
    bool threadReadOk = false;
    std::jthread worker([r = std::move(*reader), &threadReadOk]() mutable {
        std::array<std::byte, 3> dst{};
        auto res = read_exact(r, 0, dst);
        threadReadOk = res.has_value() && std::memcmp(dst.data(), "ELL", 3) == 0;
    });
    worker.join();

    TS_CHECK(t, threadReadOk);
    TS_CHECK(t, ledgerA.snapshot().occupied == 0 && ledgerA.snapshot().reserved == 0);
    TS_CHECK(t, ledgerB.snapshot().occupied > 0);
    otherBuf = Buffer{};
    TS_CHECK(t, ledgerB.snapshot().occupied == 0);
}

} // namespace

int main()
{
    TestCounter t;
    testV04RewindAndDelayedRelease(t);
    return t.finish("V04_RewindDelayedRelease");
}
