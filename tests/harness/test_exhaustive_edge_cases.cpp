#include <tianshu/buffers.hpp>
#include <tianshu/concurrency/threads.hpp>
#include <tianshu/dynamic_library.hpp>
#include <tianshu/handles.hpp>
#include <tianshu/io/buffered.hpp>
#include <tianshu/io/file_mapping.hpp>
#include <tianshu/io/file_publication.hpp>
#include <tianshu/io/file_reader.hpp>
#include <tianshu/io/file_staging.hpp>
#include <tianshu/io/files.hpp>
#include <tianshu/io/reader.hpp>
#include <tianshu/io/staging.hpp>
#include <tianshu/io/writer.hpp>
#include <tianshu/ipc.hpp>
#include <tianshu/memory/arena.hpp>
#include <tianshu/memory/budgeted.hpp>
#include <tianshu/memory/virtual.hpp>
#include <tianshu/process.hpp>
#include <tianshu/resources/budget.hpp>
#include <tianshu/resources/hierarchy.hpp>
#include <tianshu/resources/lease.hpp>
#include <tianshu/system_info.hpp>
#include <tianshu/tasks/contract.hpp>
#include <tianshu/tasks/scope.hpp>
#include <tianshu/text/utf.hpp>

#include "slots_internal.hpp"
#include "test_assert.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

using TianShu::TestSupport::TestCounter;

// Controllable 1..N allocation-failure PMR resource for exhaustive E01-E07 verification!
class FaultInjectingResource final : public std::pmr::memory_resource
{
public:
    std::size_t failOnCall = 0; // 0 = never fail; k = fail on k-th allocate() call
    bool throwRuntimeInsteadOfBadAlloc = false;
    std::size_t allocCalls = 0;
    std::size_t deallocCalls = 0;
    std::size_t liveBytes = 0;

    void reset(std::size_t failAt = 0, bool customThrow = false) noexcept
    {
        failOnCall = failAt;
        throwRuntimeInsteadOfBadAlloc = customThrow;
        allocCalls = 0;
        deallocCalls = 0;
    }

private:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        ++allocCalls;
        if (failOnCall != 0 && allocCalls == failOnCall) {
            if (throwRuntimeInsteadOfBadAlloc) {
                throw std::runtime_error("injected upstream non-bad_alloc failure");
            }
            throw std::bad_alloc{};
        }
        void* p = std::pmr::new_delete_resource()->allocate(bytes, alignment);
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

struct E01ThrowCounter
{
    inline static int liveObjects = 0;
    inline static int throwOnCtorCountdown = 0;
    int id = 0;

    explicit E01ThrowCounter(int v) : id(v)
    {
        if (throwOnCtorCountdown > 0 && --throwOnCtorCountdown == 0) {
            throw std::runtime_error("slot ctor throw");
        }
        ++liveObjects;
    }
    E01ThrowCounter(const E01ThrowCounter& o) : id(o.id)
    {
        if (throwOnCtorCountdown > 0 && --throwOnCtorCountdown == 0) {
            throw std::runtime_error("slot copy throw");
        }
        ++liveObjects;
    }
    E01ThrowCounter(E01ThrowCounter&& o) : id(o.id)
    {
        if (throwOnCtorCountdown > 0 && --throwOnCtorCountdown == 0) {
            throw std::runtime_error("slot move throw");
        }
        ++liveObjects;
    }
    ~E01ThrowCounter() noexcept { --liveObjects; }
};

// 1. E01: SlotTable throwing construction during slot reuse & throwing move/copy during growth!
void testE01SlotTableExhaustiveExceptions(TestCounter& t)
{
    E01ThrowCounter::liveObjects = 0;
    E01ThrowCounter::throwOnCtorCountdown = 0;
    {
        TianShu::Collections::SlotTable<E01ThrowCounter, std::uint32_t> table;
        auto k1 = table.emplace(10);
        auto k2 = table.emplace(20);
        TS_REQUIRE(t, k1.has_value() && k2.has_value());
        TS_CHECK(t, table.erase(*k1));
        TS_CHECK(t, table.size() == 1);

        // Reuse freed slot with throwing constructor -> old key k2 stays intact, free slot restored!
        E01ThrowCounter::throwOnCtorCountdown = 1;
        bool threw = false;
        try {
            (void)table.emplace(30);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        E01ThrowCounter::throwOnCtorCountdown = 0;
        TS_CHECK(t, threw);
        TS_CHECK(t, table.size() == 1);
        TS_CHECK(t, table.find(*k2) != nullptr && table.find(*k2)->id == 20);
        TS_CHECK(t, table.find(*k1) == nullptr);

        // Subsequent reuse succeeds cleanly
        auto k3 = table.emplace(31);
        TS_REQUIRE(t, k3.has_value());
        TS_CHECK(t, k3->index == k1->index && k3->generation != k1->generation);

        // Force table growth (vector grows from 2 -> 4 -> 8 -> 16) with throwing copy migration!
        while (table.slotCount() < 8) {
            TS_REQUIRE(t, table.emplace(100).has_value());
        }
        E01ThrowCounter::throwOnCtorCountdown = 3; // fail mid-reallocation migration on growth past 8!
        threw = false;
        try {
            (void)table.emplace(999);
        } catch (const std::runtime_error&) {
            threw = true;
        }
        E01ThrowCounter::throwOnCtorCountdown = 0;
        TS_CHECK(t, threw);
        TS_CHECK(t, table.find(*k2) != nullptr && table.find(*k2)->id == 20);
        TS_CHECK(t, table.find(*k3) != nullptr && table.find(*k3)->id == 31);
    }
    TS_CHECK(t, E01ThrowCounter::liveObjects == 0);

    // HandleTable throwing emplace returns AllocationFailed without leaking or mutating liveCount.
    TianShu::HandleTable ht;
    E01ThrowCounter::throwOnCtorCountdown = 1;
    auto hFail = ht.emplace<E01ThrowCounter>(77);
    E01ThrowCounter::throwOnCtorCountdown = 0;
    TS_CHECK(t, !hFail.has_value() && hFail.error() == TianShu::HandleError::AllocationFailed);
    TS_CHECK(t, ht.liveCount() == 0 && E01ThrowCounter::liveObjects == 0);
}

// 2. E02 / E06 / E07: Exhaustive 1..N allocation failure sweeps across Buffers, Arena, BudgetedResource
void testAllocationExhaustionAndBufferLifecycle(TestCounter& t)
{
    using namespace TianShu::Buffers;
    using namespace TianShu::Memory;
    using namespace TianShu::Resources;

    // 2a. Buffers::copyFrom 1..N allocation failure sweep + full copy/move/self-assign/empty checks
    {
        const std::byte data[] = {std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
        FaultInjectingResource upstream;

        // First count successful allocations N
        auto baseline = Buffer::copyFrom(data, &upstream);
        TS_REQUIRE(t, baseline.has_value());
        const std::size_t nAllocs = upstream.allocCalls;
        TS_REQUIRE(t, nAllocs >= 1);
        baseline = Buffer{};
        TS_CHECK(t, upstream.liveBytes == 0);

        // Exhaustively fail 1..N
        for (std::size_t failIdx = 1; failIdx <= nAllocs; ++failIdx) {
            upstream.reset(failIdx);
            auto res = Buffer::copyFrom(data, &upstream);
            TS_CHECK(t, !res.has_value() && res.error() == BufferError::AllocationFailed);
            TS_CHECK(t, upstream.liveBytes == 0);
        }

        // Null resource & empty copyFrom
        TS_CHECK(t, !Buffer::copyFrom(data, nullptr).has_value());
        upstream.reset(0);
        auto emptyBuf = Buffer::copyFrom(std::span<const std::byte>{}, &upstream);
        TS_REQUIRE(t, emptyBuf.has_value() && emptyBuf->empty());

        // Copy-assign, self-assign, move-assign, out-of-range slice, empty slice on empty buffer
        auto b1 = Buffer::copyFrom(data, &upstream);
        TS_REQUIRE(t, b1.has_value());
        Buffer b2;
        b2 = *b1; // copy-assign
        TS_CHECK(t, b2.size() == 4 && b2.view()[3] == std::byte{4});
        Buffer& b2Ref = b2;
        b2 = b2Ref; // self copy-assign
        TS_CHECK(t, b2.size() == 4);
        Buffer b3;
        b3 = std::move(b2); // move-assign
        TS_CHECK(t, b3.size() == 4 && b2.empty() && !b2.hasStorage());
        Buffer& b3Ref = b3;
        b3 = std::move(b3Ref); // self move-assign
        TS_CHECK(t, b3.size() == 4);
        TS_CHECK(t, !b3.slice(3, 2).has_value()); // out-of-range
        TS_CHECK(t, !b2.slice(0, 1).has_value()); // moved-out non-empty slice
        auto zEmpty = b2.slice(0, 0);
        TS_CHECK(t, !zEmpty.has_value() && zEmpty.error() == BufferError::EmptyOwner);
        auto zLive = b3.slice(0, 0);
        TS_CHECK(t, zLive.has_value() && zLive->empty() && zLive->hasStorage());

        // E06: adopt control-block allocation failure leaves owner intact and never calls deleter!
        int releaseCalls = 0;
        struct Own
        {
            int token = 42;
        } own{42};
        upstream.reset(1);
        auto adoptFail = Buffer::adopt(
            own,
            std::span<const std::byte>(data),
            [&](Own&& o) noexcept {
                ++releaseCalls;
                o.token = 0;
            },
            true,
            &upstream);
        TS_CHECK(t, !adoptFail.has_value() && adoptFail.error() == BufferError::AllocationFailed);
        TS_CHECK(t, own.token == 42 && releaseCalls == 0);
        TS_CHECK(t, !Buffer::adopt(own, data, [](Own&&) noexcept {}, true, nullptr).has_value());
    }

    // 2b. Arena 1..N allocation failure sweep (block + mark + oversized block)
    {
        FaultInjectingResource upstream;
        auto runArenaScenario = [&](std::size_t failAt) -> bool {
            upstream.reset(failAt);
            Arena arena(ArenaOptions{.upstream = &upstream, .blockSize = 128, .maxRetainedBytes = 256});
            auto a1 = arena.allocate(64, 16);
            if (!a1) return false;
            auto m1 = arena.mark();
            if (!m1) return false;
            auto a2 = arena.allocate(256, 16); // oversized block!
            if (!a2) return false;
            auto a3 = arena.allocate(100, 16); // second normal block!
            if (!a3) return false;
            (void)arena.commit(*m1);
            arena.reset();
            return true;
        };

        TS_REQUIRE(t, runArenaScenario(0));
        const std::size_t nAllocs = upstream.allocCalls;
        TS_CHECK(t, upstream.liveBytes == 0 && nAllocs >= 3);
        for (std::size_t k = 1; k <= nAllocs; ++k) {
            (void)runArenaScenario(k);
            TS_CHECK(t, upstream.liveBytes == 0);
        }
    }

    // 2c. BudgetedResource E02 (non-bad_alloc exception -> UpstreamFailure, not BudgetInsufficient) + E07
    {
        FaultInjectingResource upstream;
        Budget b1(4096);
        Budget b2(4096);
        BudgetedResource<Budget> res1(b1, upstream);
        BudgetedResource<Budget> res2(b2, upstream);
        TS_CHECK(t, res1.is_equal(res1) && !res1.is_equal(res2)); // E07

        upstream.reset(1, /*customThrow=*/true);
        auto nonBadAlloc = res1.tryAllocate(64, 8);
        TS_REQUIRE(t, !nonBadAlloc.has_value());
        TS_CHECK(t, nonBadAlloc.error().stage == AllocationStage::UpstreamAllocate);
        TS_CHECK(t, nonBadAlloc.error().code == AllocationErrc::UpstreamFailure);
        TS_CHECK(t, b1.snapshot().occupied == 0 && b1.snapshot().reserved == 0);

        upstream.reset(1, /*customThrow=*/false);
        auto badAlloc = res1.tryAllocate(64, 8);
        TS_REQUIRE(t, !badAlloc.has_value());
        TS_CHECK(t, badAlloc.error().code == AllocationErrc::AllocationFailed);
        TS_CHECK(t, b1.snapshot().occupied == 0 && b1.snapshot().reserved == 0);
    }
}

// 3. Text.Utf: All 9 UTF-8/16/32 transcoding pairs + all 3 validate() overloads + mapping!
void testAll9TextUtfPairs(TestCounter& t)
{
    using namespace TianShu::Text::Utf;
    const char8_t u8[] = u8"A\u00E9\u4E2D\U0001F600";
    const std::span<const char8_t> s8(u8, sizeof(u8) - 1);

    std::array<char16_t, 16> b16{};
    std::array<char32_t, 16> b32{};
    std::array<char8_t, 16> b8{};
    std::array<OffsetMapping, 16> maps{};

    // Validate all 3 encodings
    TS_CHECK(t, validate(s8, true).status() == TranscodeStatus::Completed);

    // 8 -> 16 (with & without maps)
    auto r8_16 = transcode(s8, b16, maps, true);
    TS_REQUIRE(t, r8_16.status() == TranscodeStatus::Completed && r8_16.mappingsWritten() == 4);
    const std::span<const char16_t> s16(b16.data(), r8_16.written());
    TS_CHECK(t, validate(s16, true).status() == TranscodeStatus::Completed);
    TS_CHECK(t, transcode(s8, b16, true).written() == s16.size());

    // 8 -> 32 (with & without maps)
    auto r8_32 = transcode(s8, b32, maps, true);
    TS_REQUIRE(t, r8_32.status() == TranscodeStatus::Completed && r8_32.written() == 4);
    const std::span<const char32_t> s32(b32.data(), r8_32.written());
    TS_CHECK(t, validate(s32, true).status() == TranscodeStatus::Completed);
    TS_CHECK(t, transcode(s8, b32, true).written() == s32.size());

    // 8 -> 8 (with & without maps)
    TS_CHECK(t, transcode(s8, b8, true).written() == s8.size());
    TS_CHECK(t, transcode(s8, b8, maps, true).mappingsWritten() == 4);

    // 16 -> 8, 16 -> 16, 16 -> 32 (with & without maps)
    TS_CHECK(t, transcode(s16, b8, true).written() == s8.size());
    TS_CHECK(t, transcode(s16, b8, maps, true).mappingsWritten() == 4);
    std::array<char16_t, 16> b16b{};
    TS_CHECK(t, transcode(s16, b16b, true).written() == s16.size());
    TS_CHECK(t, transcode(s16, b16b, maps, true).mappingsWritten() == 4);
    std::array<char32_t, 16> b32b{};
    TS_CHECK(t, transcode(s16, b32b, true).written() == s32.size());
    TS_CHECK(t, transcode(s16, b32b, maps, true).mappingsWritten() == 4);

    // 32 -> 8, 32 -> 16, 32 -> 32 (with & without maps)
    TS_CHECK(t, transcode(s32, b8, true).written() == s8.size());
    TS_CHECK(t, transcode(s32, b8, maps, true).mappingsWritten() == 4);
    TS_CHECK(t, transcode(s32, b16b, true).written() == s16.size());
    TS_CHECK(t, transcode(s32, b16b, maps, true).mappingsWritten() == 4);
    TS_CHECK(t, transcode(s32, b32b, true).written() == s32.size());
    TS_CHECK(t, transcode(s32, b32b, maps, true).mappingsWritten() == 4);

    // Invalid UTF-32 surrogate & > 0x10FFFF
    const char32_t bad32[] = {char32_t{0xD800u}};
    TS_CHECK(t, validate(std::span<const char32_t>(bad32, 1), true).status() == TranscodeStatus::InvalidEncoding);
    const char32_t huge32[] = {char32_t{0x110000u}};
    TS_CHECK(t, validate(std::span<const char32_t>(huge32, 1), true).status() == TranscodeStatus::InvalidEncoding);
}

// 4. Resources.Hierarchy & Budget inline getters + moved-from edge cases
void testHierarchyAndBudgetEdges(TestCounter& t)
{
    using namespace TianShu::Resources;
    auto root = BudgetNode::createRoot(500);
    TS_REQUIRE(t, root.has_value());
    TS_CHECK(t, root->depth() == 1 && root->snapshot().available() == 500);

    auto child = root->createChild(300);
    TS_REQUIRE(t, child.has_value());
    TS_CHECK(t, child->depth() == 2 && child->snapshot().available() == 300);

    auto r = child->reserve(100);
    TS_REQUIRE(t, r.has_value() && r->valid() && r->amount() == 100);
    auto rMoved = std::move(*r);
    TS_CHECK(t, !r->valid() && rMoved.valid());

    auto c = rMoved.commit(80);
    TS_REQUIRE(t, c.has_value() && c->valid() && c->remaining() == 80);
    TS_CHECK(t, !rMoved.valid());
    TS_CHECK(t, c->releasePartial(0).has_value() && c->remaining() == 80);
    TS_CHECK(t, !c->releasePartial(999).has_value() && c->remaining() == 80);
    TS_CHECK(t, c->releasePartial(30).has_value() && c->remaining() == 50);

    auto cMoved = std::move(*c);
    TS_CHECK(t, !c->valid() && cMoved.valid() && cMoved.remaining() == 50);
    TS_CHECK(t, !child->setHardLimit(40).has_value());
    TS_CHECK(t, child->setHardLimit(200).has_value() && child->snapshot().available() == 150);
    cMoved.release();
    TS_CHECK(t, !cMoved.valid() && root->snapshot().available() == 500);

    // Budget inline getters
    Budget b(200);
    auto br = b.reserve(50);
    TS_REQUIRE(t, br.has_value() && br->valid() && br->amount() == 50);
    auto bc = br->commit(50);
    TS_REQUIRE(t, bc.has_value() && bc->valid() && bc->remaining() == 50);
    TS_CHECK(t, b.snapshot().available() == 150);
    bc->release();
    TS_CHECK(t, !bc->valid() && b.snapshot().available() == 200);
}

// 5. IO.Buffered throwing guard & edge paths
void testBufferedReaderEdgePaths(TestCounter& t)
{
    using namespace TianShu::IO;
    struct SmallSource
    {
        std::array<std::byte, 4> data{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
        std::expected<ReadResult, ReadError> readAt(std::uint64_t off, std::span<std::byte> out) noexcept
        {
            if (off >= data.size()) return ReadResult{0, true};
            const std::size_t n = std::min<std::size_t>(data.size() - static_cast<std::size_t>(off), out.size());
            std::memcpy(out.data(), data.data() + off, n);
            return ReadResult{n, off + n == data.size()};
        }
    };

    struct FaultGuard
    {
        struct Retention { int v = 1; };
        struct Proof
        {
            std::size_t p = 0, l = 0;
            bool d = false;
            bool direct() const noexcept { return d; }
            std::size_t prefix() const noexcept { return p; }
            std::size_t limit() const noexcept { return l; }
            std::optional<Retention> retention() const noexcept { return Retention{1}; }
        };
        int mode = 0; // 0=ok, 1=throw acquire, 2=incomplete acquire, 3=throw matches, 4=throw check

        std::expected<Proof, ReadError> acquire(std::uint64_t, std::size_t n, std::size_t cap)
        {
            if (mode == 1) throw std::runtime_error("acquire throw");
            if (mode == 2) return std::unexpected(ReadError{ReadErrc::Incomplete});
            return Proof{n, std::max(n, cap), false};
        }
        std::expected<void, ReadError> check(const Proof&)
        {
            if (mode == 4) throw std::runtime_error("check throw");
            return {};
        }
        std::expected<bool, ReadError> matches(const Proof&, const Retention&)
        {
            if (mode == 3) throw std::runtime_error("matches throw");
            return true;
        }
    };

    SmallSource src;
    FaultGuard guard;
    BufferedReader<SmallSource, FaultGuard> br(src, guard, 4);
    std::array<std::byte, 2> out{};

    // Zero-length read & offset overflow
    TS_CHECK(t, br.readAt(0, std::span<std::byte>{}).has_value());
    TS_CHECK(t, br.readAt(std::numeric_limits<std::uint64_t>::max(), out).error().code == ReadErrc::InvalidRange);

    // Fill cache
    TS_REQUIRE(t, br.readAt(0, std::span<std::byte>(out.data(), 1)).has_value());
    TS_CHECK(t, br.hasValidWindow());

    // Hit EOF boundary from cached window
    auto eof = br.readAt(4, std::span<std::byte>(out.data(), 1));
    TS_CHECK(t, eof.has_value() && eof->end && eof->count == 0);

    // Throwing matches invalidates window and returns SourceFailure
    guard.mode = 3;
    TS_CHECK(t, br.readAt(1, std::span<std::byte>(out.data(), 1)).error().code == ReadErrc::SourceFailure);
    TS_CHECK(t, !br.hasValidWindow());

    // Throwing acquire returns SourceFailure
    guard.mode = 1;
    TS_CHECK(t, br.readAt(0, std::span<std::byte>(out.data(), 1)).error().code == ReadErrc::SourceFailure);

    // Guard returning reserved Incomplete normalizes to InvalidResponse
    guard.mode = 2;
    TS_CHECK(t, br.readAt(0, std::span<std::byte>(out.data(), 1)).error().code == ReadErrc::InvalidResponse);

    // Throwing check after fill invalidates window
    guard.mode = 4;
    TS_CHECK(t, br.readAt(0, std::span<std::byte>(out.data(), 1)).error().code == ReadErrc::SourceFailure);
    TS_CHECK(t, !br.hasValidWindow());

    // Explicit invalidate()
    guard.mode = 0;
    TS_CHECK(t, br.readAt(0, std::span<std::byte>(out.data(), 1)).has_value());
    br.invalidate();
    TS_CHECK(t, !br.hasValidWindow());
}

// 6. IO.Files, FileReader, FileMapping, FilePublication, FileStaging full host edge matrix
void testFileFamilyFullEdgeMatrix(TestCounter& t)
{
    using namespace TianShu::IO;
    const auto dir = std::filesystem::temp_directory_path() /
        ("tianshu_edge_files_" + std::to_string(TianShu::TestSupport::currentProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    // Non-ASCII UTF-8 filename AND raw non-UTF-8-roundtrippable native filename!
    const auto utf8Path = dir / std::filesystem::path(u8"测试_文件_λ.bin");
#if defined(_WIN32)
    const auto rawPath = dir / std::filesystem::path(std::wstring(L"\xD800_raw.bin"));
#else
    const auto rawPath = dir / std::filesystem::path(std::string("\xFF\xFE_raw.bin", 10));
#endif
    const auto linkPath = dir / "symlink_to_utf8.bin";

    // CreateNew + WriteOnly -> readAt fails cleanly, writeAt succeeds, CreateNew again -> AlreadyExists!
    {
        auto f = File::open(utf8Path, {.access = FileAccessMode::WriteOnly, .creation = FileCreationMode::CreateNew});
        TS_REQUIRE(t, f.has_value() && f->isOpen());
        const char msg[] = "Hello-Linux-UTF8";
        TS_CHECK(t, f->writeAt(0, std::as_bytes(std::span<const char>(msg, 16))).value().accepted == 16);
        TS_CHECK(t, !f->readAt(0, std::span<std::byte>{}).has_value() || f->readAt(0, std::span<std::byte>{}).value().count == 0);
        std::array<std::byte, 4> rb{};
        TS_CHECK(t, !f->readAt(0, rb).has_value());
        TS_CHECK(t, f->close().ok());
        TS_CHECK(t, !f->isOpen());
        // Operations on closed File return Closed
        TS_CHECK(t, f->readAt(0, rb).error().code == FileErrc::Closed);
        TS_CHECK(t, f->writeAt(0, std::as_bytes(std::span<const char>(msg, 1))).error().code == FileErrc::Closed);
        TS_CHECK(t, f->size().error().code == FileErrc::Closed);
        TS_CHECK(t, f->identity().error().code == FileErrc::Closed);

        auto dup = File::open(utf8Path, {.access = FileAccessMode::WriteOnly, .creation = FileCreationMode::CreateNew});
        TS_CHECK(t, !dup.has_value() && dup.error().code == FileErrc::AlreadyExists);
    }

    // Raw non-UTF-8 POSIX byte filename round-trip (pal.md path verification!)
    {
        auto rf = File::open(rawPath, {.access = FileAccessMode::ReadWrite, .creation = FileCreationMode::OpenOrCreate});
        TS_REQUIRE(t, rf.has_value());
        const std::byte b[2]{std::byte{0xAB}, std::byte{0xCD}};
        TS_CHECK(t, rf->writeAt(0, b).has_value());
        std::byte out[2]{};
        TS_CHECK(t, rf->readAt(0, out).value().count == 2 && out[0] == std::byte{0xAB});
        // Offset overflow rejected cleanly
        TS_CHECK(t, rf->readAt(std::numeric_limits<std::uint64_t>::max(), out).error().code == FileErrc::InvalidRange);
        TS_CHECK(t, rf->writeAt(std::numeric_limits<std::uint64_t>::max(), b).error().code == FileErrc::InvalidRange);
        // Empty write succeeds with 0
        TS_CHECK(t, rf->writeAt(0, std::span<const std::byte>{}).value().accepted == 0);
    }

    // Symlink Follow vs NoFollow + openVerified with TruncateExisting
    std::error_code symEc;
    std::filesystem::create_symlink(utf8Path, linkPath, symEc);
    const bool hasSymlink = !symEc;
    {
        std::optional<File> follow;
        if (hasSymlink) {
            auto noFollow = File::open(linkPath, {.access = FileAccessMode::ReadOnly, .links = FileLinkPolicy::NoFollow});
            TS_CHECK(t, !noFollow.has_value());
            auto f = File::open(linkPath, {.access = FileAccessMode::ReadOnly, .links = FileLinkPolicy::Follow});
            TS_REQUIRE(t, f.has_value());
            follow.emplace(std::move(*f));
        } else {
            auto f = File::open(utf8Path, {.access = FileAccessMode::ReadOnly});
            TS_REQUIRE(t, f.has_value());
            follow.emplace(std::move(*f));
        }

        // Write on ReadOnly returns accepted == 0
        const std::byte one[1]{std::byte{1}};
        auto wrErr = follow->writeAt(0, one);
        TS_REQUIRE(t, !wrErr.has_value() && wrErr.error().accepted == std::size_t{0});

        // openVerified with TruncateExisting succeeds on verified same object
        auto trunc = File::openVerified(
            utf8Path, *follow, {.access = FileAccessMode::ReadWrite, .creation = FileCreationMode::TruncateExisting});
        TS_REQUIRE(t, trunc.has_value());
        TS_CHECK(t, trunc->size().value() == 0);

        // FileMapping zero-length mapping + accessors + out-of-range slice
        auto zmap = FileMapping::mapReadOnly(*follow, 0, 0, {.stability = MappingStability::Unverified});
        TS_REQUIRE(t, zmap.has_value() && zmap->isOpen() && zmap->size() == 0 && zmap->mappedSpanBytes() == 0);
        auto zsl = zmap->slice(0, 0);
        TS_REQUIRE(t, zsl.has_value() && zsl->valid() && zsl->empty());
        auto zslMoved = std::move(*zsl);
        TS_CHECK(t, !zsl->valid() && zslMoved.valid());
        TS_CHECK(t, !zmap->slice(0, 1).has_value());
        zmap->close();
        TS_CHECK(t, !zmap->isOpen() && !zmap->slice(0, 0).has_value());
    }

    // FileReader move-ctor & moved-out read & symlink policy
    {
        auto fr = FileReader::open(rawPath);
        TS_REQUIRE(t, fr.has_value());
        FileReader movedFr = std::move(*fr);
        std::byte buf[2]{};
        TS_CHECK(t, movedFr.readAt(0, buf).has_value());
        TS_CHECK(t, !fr->readAt(0, buf).has_value());
        if (hasSymlink) {
            auto symReject = FileReader::open(linkPath, {.followLinks = false});
            TS_CHECK(t, !symReject.has_value());
            auto symAllow = FileReader::open(linkPath, {.followLinks = true});
            TS_CHECK(t, symAllow.has_value());
        }
    }

    // FilePublication & FileStaging state-machine edges
    {
        auto caps = FilePublication::queryCapabilities(dir / "pub_edge.bin");
        TS_REQUIRE(t, caps.has_value() && caps->createNewAtomic && !caps->conditionalVersionReplaceAtomic);
        TS_CHECK(t, !FilePublication::queryCapabilities(std::filesystem::path(std::string("a\0b", 3))).has_value());

        // ReplacePriorReadVersion rejected on path-only create
        TS_CHECK(t, FilePublication::create(dir / "x", {.policy = PublicationPolicy::ReplacePriorReadVersion}).error() ==
                    PublicationErrc::EvidenceMissing);

        // FileStaging: ReplacePriorReadVersion rejected; abandon; callback throw; write after finish
        TS_CHECK(t, FileStaging::create(dir / "s1", FileStagingPolicy::ReplacePriorReadVersion).error() ==
                    FileStagingCreateErrc::PriorReadRequiresFileHandle);
        TS_CHECK(t, FileStaging::create(std::filesystem::path(std::string("bad\0p", 5))).error() ==
                    FileStagingCreateErrc::InvalidPath);

        auto stg = FileStaging::create(dir / "s_abandon.bin", FileStagingPolicy::CreateNew);
        TS_REQUIRE(t, stg.has_value());
        auto cbFalse = [](FileStagingWriter& w) {
            const std::byte d[2]{std::byte{1}, std::byte{2}};
            (void)w.write(d);
            return false;
        };
        auto recAb = (*stg)->withWriter(cbFalse);
        TS_CHECK(t, recAb.state() == StagingState::Abandoned);
        TS_CHECK(t, (*stg)->commit().rejection() == StagingFailureReason::InvalidState);
        TS_CHECK(t, (*stg)->reconcile().state() == StagingState::Abandoned);

        auto stg2 = FileStaging::create(dir / "s_throw.bin", FileStagingPolicy::CreateNew);
        TS_REQUIRE(t, stg2.has_value());
        auto cbThrow = [](FileStagingWriter&) -> bool { throw std::runtime_error("cb boom"); };
        auto recTh = (*stg2)->withWriter(cbThrow);
        TS_CHECK(t, recTh.state() == StagingState::Abandoned);
        TS_CHECK(t, recTh.failure().reason == StagingFailureReason::CallbackFailed);
    }

    std::filesystem::remove_all(dir);
}

// 7. Concurrency.Threads std::thread& overloads + multi-byte/surrogate truncation + empty CPU list
void testThreadsFullMatrix(TestCounter& t)
{
    using namespace TianShu::Concurrency;

    const auto orig = get_current_thread_name();
#if defined(_WIN32)
    // On Windows (32766 UTF-16 code units), truncating a 32765 ASCII + 4-byte emoji (surrogate pair)
    // must NOT split the UTF-16 surrogate pair -> truncates cleanly to 32765 bytes!
    const std::string surrogateBoundary = std::string(32765, 'a') + "\xF0\x9F\x98\x80";
    const auto truncRes = set_current_thread_name(surrogateBoundary, {.allowTruncation = true});
    TS_REQUIRE(t, truncRes.ok() && truncRes.truncated() && truncRes.name().has_value());
    TS_CHECK(t, truncRes.name()->size() == 32765);
    const std::string utf8Short = "中文线程名称测试";
    const auto okUtf8 = set_current_thread_name(utf8Short);
    TS_REQUIRE(t, okUtf8.ok() && !okUtf8.truncated() && okUtf8.name().has_value() && *okUtf8.name() == utf8Short);
#else
    // Multi-byte UTF-8 name (>15 bytes) with allowTruncation must NOT split a UTF-8 codepoint!
    const std::string utf8Long = "中文线程名称超长测试"; // 30 UTF-8 bytes (10 * 3-byte chars)
    const auto truncRes = set_current_thread_name(utf8Long, {.allowTruncation = true});
    TS_REQUIRE(t, truncRes.ok() && truncRes.truncated() && truncRes.name().has_value());
    // 15 bytes = exact 5 Chinese characters (15 % 3 == 0), valid UTF-8!
    TS_CHECK(t, truncRes.name()->size() == 15);
    const std::string utf8Offset = "a中文线程名称超长"; // 1 + 24 bytes -> 15 bytes would cut 5th char -> must truncate to 13!
    const auto truncRes2 = set_current_thread_name(utf8Offset, {.allowTruncation = true});
    TS_REQUIRE(t, truncRes2.ok() && truncRes2.truncated() && truncRes2.name().has_value());
    TS_CHECK(t, truncRes2.name()->size() == 13);
#endif
    if (orig.name().has_value()) {
        (void)set_current_thread_name(*orig.name(), {.allowTruncation = true});
    }

    // Empty CPU span -> InvalidArgument
    TS_CHECK(t, set_current_thread_affinity(std::span<const CpuTarget>{}).setError() == ThreadOpErrc::InvalidArgument);

    // std::thread& (not just std::jthread&) live & non-joinable tests
    std::mutex m;
    std::condition_variable cv;
    bool ready = false;
    bool stop = false;
    std::thread th([&] {
        {
            std::lock_guard<std::mutex> lk(m);
            ready = true;
        }
        cv.notify_all();
        std::unique_lock<std::mutex> lk(m);
        cv.wait(lk, [&] { return stop; });
    });
    {
        std::unique_lock<std::mutex> lk(m);
        cv.wait(lk, [&] { return ready; });
    }

    TS_CHECK(t, set_thread_name(th, "ts_std_thr").ok());
    const auto gn = get_thread_name(th);
    TS_CHECK(t, gn.ok() && gn.name().has_value() && *gn.name() == "ts_std_thr");
    const auto ga = get_thread_affinity(th);
    TS_REQUIRE(t, ga.setSucceeded() && !ga.effectiveCpus().empty());
    const CpuTarget first[1]{ga.effectiveCpus()[0]};
    TS_CHECK(t, set_thread_affinity(th, first).setSucceeded());

    {
        std::lock_guard<std::mutex> lk(m);
        stop = true;
    }
    cv.notify_all();
    th.join();

    // Non-joinable std::thread rejected cleanly
    TS_CHECK(t, set_thread_name(th, "nope").error() == ThreadOpErrc::TargetNotJoinable);
    TS_CHECK(t, get_thread_name(th).error() == ThreadOpErrc::TargetNotJoinable);
    TS_CHECK(t, set_thread_affinity(th, first).setError() == ThreadOpErrc::TargetNotJoinable);
    TS_CHECK(t, get_thread_affinity(th).setError() == ThreadOpErrc::TargetNotJoinable);
}

// 8. Process terminate() / StillRunning / throwing handoff + IPC ByteStream / error matrix
void testProcessAndIpcFullEdgeMatrix(TestCounter& t, const std::filesystem::path& self)
{
    using namespace TianShu::System;
    using namespace TianShu::IPC;

    // Process: setWorkingDirectory, setArguments, useEmptyEnvironment, tryWait StillRunning,
    // throwing handoff receiver preserves ownership, terminate() -> ProcessExitKind::Terminated(SIGTERM)!
    {
        ProcessStartOptions opts;
        opts.setExecutable(self)
            .setArguments({"--edge-sleep"})
            .setWorkingDirectory(std::filesystem::temp_directory_path())
            .useEmptyEnvironment();
        TS_CHECK(t, opts.cwdPolicy() == ProcessCwdPolicy::Explicit);
        TS_CHECK(t, opts.envPolicy() == ProcessEnvPolicy::Empty);

        auto proc = Process::start(opts);
        TS_REQUIRE(t, proc.has_value());
        TS_CHECK(t, proc->tryWait().error().code == ProcessWaitErrc::StillRunning);

        // Throwing handoff receiver MUST count as rejection and preserve wait ownership!
        auto throwHandoff = proc->handoff([](Process&&) -> bool { throw std::runtime_error("reject throw"); });
        TS_CHECK(t, !throwHandoff.has_value());
        TS_CHECK(t, proc->ownsWaitResponsibility());

        TS_REQUIRE(t, proc->terminate().has_value());
        const auto exitSt = proc->wait(std::chrono::steady_clock::now() + std::chrono::seconds(5));
        TS_REQUIRE(t, exitSt.has_value());
#if defined(_WIN32)
        TS_CHECK(t, exitSt->kind() == ProcessExitKind::Terminated && !exitSt->signal().has_value());
#else
        TS_CHECK(t, exitSt->kind() == ProcessExitKind::Terminated && exitSt->signal() == SIGTERM);
#endif

        // Moved-out Process rejects wait/terminate
        Process moved = std::move(*proc);
        TS_CHECK(t, proc->tryWait().error().code == ProcessWaitErrc::NotOwned);
        TS_CHECK(t, proc->terminate().error().code == ProcessWaitErrc::NotOwned);
        TS_CHECK(t, moved.tryWait().has_value());
    }

    // IPC: ByteStream normal multi-chunk roundtrip, error cases, confirmTransfer(false), closed ops
    {
        TS_CHECK(t, !Endpoint::createPair({.maxPayloadBytes = 0}).has_value());
        TS_CHECK(t, !Endpoint::openInheritedSlot(-1).has_value());

        auto stream = Endpoint::createPair({
            .mode = EndpointMode::ByteStream,
            .maxPayloadBytes = 16,
            .maxAttachments = 2,
            .maxPendingTransfers = 2,
            .enableConfirmationProtocol = true});
        TS_REQUIRE(t, stream.has_value());
        auto& [sA, sB] = *stream;

        // MessageTooLarge rejected
        std::array<std::byte, 32> tooBig{};
        TS_CHECK(t, sA.send(tooBig).error().code == IpcErrc::MessageTooLarge);

        // Empty ByteStream send returns 0
        TS_CHECK(t, sA.send(std::span<const std::byte>{}).value() == 0);

        // Normal stream send + receive + half-close
        const char data[] = "STREAM_OK";
        TS_REQUIRE(t, sA.send(std::as_bytes(std::span<const char>(data, 9))).value() == 9);
        std::array<std::byte, 16> rb{};
        auto r = sB.receive(rb);
        TS_REQUIRE(t, r.has_value() && r->bytesReceived == 9 && std::memcmp(rb.data(), "STREAM_OK", 9) == 0);

        // Empty payload with attachments rejected (InvalidArgument)
        auto attPair = Endpoint::createPair();
        TS_REQUIRE(t, attPair.has_value());
        std::vector<Endpoint> atts;
        atts.push_back(std::move(attPair->second));
        auto emptyAtt = sA.sendWithEndpoints(std::span<const std::byte>{}, atts, TransferMode::Transfer);
        TS_CHECK(t, !emptyAtt.ok() && emptyAtt.error()->code == IpcErrc::InvalidArgument);

        // Self-attachment rejected (InvalidArgument)
        auto selfAtt = sA.sendWithEndpoints(std::as_bytes(std::span<const char>(data, 1)), std::span<Endpoint>(&sA, 1), TransferMode::Duplicate);
        TS_CHECK(t, !selfAtt.ok() && selfAtt.error()->code == IpcErrc::InvalidArgument);

        // confirmTransfer(..., false) -> ConfirmedRejected + unknown transferId -> InvalidArgument
        auto tr = sA.sendWithEndpoints(std::as_bytes(std::span<const char>(data, 2)), atts, TransferMode::Transfer);
        TS_REQUIRE(t, tr.ok() && sA.pendingTransferCount() == 1);
        auto rejConf = sA.confirmTransfer(tr.transferId(), false);
        TS_REQUIRE(t, rejConf.has_value());
        TS_CHECK(t, rejConf->attachments()[0].state == AttachmentTransferState::ConfirmedRejected);
        TS_CHECK(t, sA.confirmTransfer(999999, true).error().code == IpcErrc::InvalidArgument);

        // Close endpoint -> subsequent send/receive/shutdownWrite return Closed
        TS_CHECK(t, sA.close().has_value() && !sA.isOpen());
        TS_CHECK(t, sA.send(std::as_bytes(std::span<const char>(data, 1))).error().code == IpcErrc::Closed);
        TS_CHECK(t, sA.receive(rb).error().code == IpcErrc::Closed);
        TS_CHECK(t, sA.shutdownWrite().error().code == IpcErrc::Closed);
    }
}

} // namespace

int main(int argc, char** argv)
{
    if (argc >= 2 && std::string(argv[1]) == "--edge-sleep") {
        std::this_thread::sleep_for(std::chrono::seconds(10));
        return 0;
    }
    const auto self = std::filesystem::canonical(argv[0]);
    TestCounter t;
    testE01SlotTableExhaustiveExceptions(t);
    testAllocationExhaustionAndBufferLifecycle(t);
    testAll9TextUtfPairs(t);
    testHierarchyAndBudgetEdges(t);
    testBufferedReaderEdgePaths(t);
    testFileFamilyFullEdgeMatrix(t);
    testThreadsFullMatrix(t);
    testProcessAndIpcFullEdgeMatrix(t, self);
    return t.finish("Harness.ExhaustiveEdgeCases");
}
