#include <tianshu/buffers.hpp>
#include <tianshu/io/buffered.hpp>
#include <tianshu/io/reader.hpp>
#include <tianshu/memory/arena.hpp>
#include <tianshu/memory/budgeted.hpp>
#include <tianshu/resources/budget.hpp>
#include <tianshu/resources/hierarchy.hpp>
#include <tianshu/tasks/contract.hpp>
#include <tianshu/tasks/scope.hpp>
#include <tianshu/text/utf.hpp>
#include "io/memory_reader.hpp"
#include "diagnostics/diagnostics.hpp"
#include "memory_tracked/memory_tracked.hpp"
#include "test_assert.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <memory_resource>
#include <new>
#include <optional>
#include <span>
#include <stop_token>
#include <vector>

namespace {

thread_local bool g_countAllocs = false;
thread_local std::size_t g_allocCount = 0;

struct ScopedAllocCounter
{
    ScopedAllocCounter() noexcept
    {
        g_allocCount = 0;
        g_countAllocs = true;
    }
    ~ScopedAllocCounter() noexcept { g_countAllocs = false; }
    [[nodiscard]] std::size_t count() const noexcept
    {
        (void)g_countAllocs;
        return g_allocCount;
    }
};

class CountingResource final : public std::pmr::memory_resource
{
public:
    std::size_t allocCalls = 0;
    std::size_t deallocCalls = 0;
    std::size_t activeBytes = 0;
    std::size_t peakBytes = 0;

private:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        ++allocCalls;
        activeBytes += bytes;
        if (activeBytes > peakBytes) {
            peakBytes = activeBytes;
        }
        return std::pmr::new_delete_resource()->allocate(bytes, alignment);
    }

    void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override
    {
        ++deallocCalls;
        activeBytes -= bytes;
        std::pmr::new_delete_resource()->deallocate(p, bytes, alignment);
    }

    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
    {
        return this == &other;
    }
};

enum class ExtErr
{
    Insufficient,
    Invalid
};

struct ExternalNoQueryTicket
{
    std::size_t* usedPtr = nullptr;
    std::size_t amount = 0;
    bool active = false;

    ExternalNoQueryTicket(std::size_t* u, std::size_t a) noexcept
        : usedPtr(u), amount(a), active(true)
    {
    }
    ExternalNoQueryTicket(const ExternalNoQueryTicket&) = delete;
    ExternalNoQueryTicket& operator=(const ExternalNoQueryTicket&) = delete;
    ExternalNoQueryTicket(ExternalNoQueryTicket&& o) noexcept
        : usedPtr(o.usedPtr), amount(o.amount), active(o.active)
    {
        o.active = false;
    }
    ExternalNoQueryTicket& operator=(ExternalNoQueryTicket&&) = delete;
    ~ExternalNoQueryTicket() noexcept = default;

    void release() noexcept
    {
        if (active && usedPtr) {
            *usedPtr -= amount;
            active = false;
        }
    }
};

struct ExternalNoQueryReservation
{
    std::size_t* usedPtr = nullptr;
    std::size_t amount = 0;
    bool active = false;

    ExternalNoQueryReservation(std::size_t* u, std::size_t a) noexcept
        : usedPtr(u), amount(a), active(true)
    {
    }
    ExternalNoQueryReservation(const ExternalNoQueryReservation&) = delete;
    ExternalNoQueryReservation& operator=(const ExternalNoQueryReservation&) = delete;
    ExternalNoQueryReservation(ExternalNoQueryReservation&& o) noexcept
        : usedPtr(o.usedPtr), amount(o.amount), active(o.active)
    {
        o.active = false;
    }
    ExternalNoQueryReservation& operator=(ExternalNoQueryReservation&&) = delete;
    ~ExternalNoQueryReservation() noexcept { revoke(); }

    [[nodiscard]] std::expected<ExternalNoQueryTicket, ExtErr> commit(std::size_t actual) noexcept
    {
        if (!active || actual == 0 || actual > amount) {
            return std::unexpected(ExtErr::Invalid);
        }
        *usedPtr -= (amount - actual);
        active = false;
        return ExternalNoQueryTicket{usedPtr, actual};
    }

    void revoke() noexcept
    {
        if (active && usedPtr) {
            *usedPtr -= amount;
            active = false;
        }
    }
};

struct ExternalProvider
{
    std::size_t limit = 0;
    std::size_t used = 0;

    [[nodiscard]] std::expected<ExternalNoQueryReservation, ExtErr> reserve(std::size_t amount) noexcept
    {
        if (amount == 0 || amount > limit - used) {
            return std::unexpected(ExtErr::Insufficient);
        }
        used += amount;
        return ExternalNoQueryReservation{&used, amount};
    }
};

void testP01ScalarZeroAlloc(TianShu::TestSupport::TestCounter& t)
{
    const char8_t validUtf8[] = u8"TianShu-P01";
    const char8_t invalidUtf8[] = {char8_t{0xFF}, char8_t{0xFE}};
    char16_t outBuf[32]{};

    ScopedAllocCounter ac;
    const auto rOk = TianShu::Text::Utf::transcode(
        std::span<const char8_t>(validUtf8, 11),
        std::span<char16_t>(outBuf),
        true);
    const auto rBad = TianShu::Text::Utf::transcode(
        std::span<const char8_t>(invalidUtf8, 2),
        std::span<char16_t>(outBuf),
        true);
    TS_REQUIRE(t, rOk.status() == TianShu::Text::Utf::TranscodeStatus::Completed);
    TS_REQUIRE(t, rBad.status() == TianShu::Text::Utf::TranscodeStatus::InvalidEncoding);
    TS_REQUIRE(t, ac.count() == 0);
}

void testP02ArenaInBlockZeroUpstream(TianShu::TestSupport::TestCounter& t)
{
    CountingResource upstream;
    TianShu::Memory::Arena arena(TianShu::Memory::ArenaOptions{
        .upstream = &upstream,
        .blockSize = 4096,
        .maxRetainedBytes = 4096});

    auto p0 = arena.allocate(64, 16);
    TS_REQUIRE(t, p0.has_value());
    const std::size_t callsAfterFirstBlock = upstream.allocCalls;
    TS_REQUIRE(t, callsAfterFirstBlock == 1);

    auto mark = arena.mark();
    TS_REQUIRE(t, mark.has_value());
    for (int i = 0; i < 32; ++i) {
        auto p = arena.allocate(64, 16);
        TS_REQUIRE(t, p.has_value());
    }
    // Zero upstream calls during in-block allocations!
    TS_REQUIRE(t, upstream.allocCalls == callsAfterFirstBlock);
    TS_REQUIRE(t, arena.rewind(*mark).has_value());
    TS_REQUIRE(t, upstream.allocCalls == callsAfterFirstBlock);
}

void testP03BudgetComparisonAndZeroAllocRollback(TianShu::TestSupport::TestCounter& t)
{
    CountingResource upstream;
    TianShu::Resources::Budget budget(256);
    TianShu::Memory::BudgetedResource<TianShu::Resources::Budget> budgeted(budget, upstream);

    // Budget-rejected request MUST make 0 upstream calls!
    const auto rejected = budgeted.tryAllocate(512, 8);
    TS_REQUIRE(t, !rejected.has_value());
    TS_REQUIRE(t, upstream.allocCalls == 0);

    // Valid allocation + zero-allocation release!
    auto ok = budgeted.tryAllocate(64, 8);
    TS_REQUIRE(t, ok.has_value());
    TS_REQUIRE(t, upstream.allocCalls == 1);
    {
        ScopedAllocCounter ac;
        budgeted.deallocate(*ok, 64, 8);
        TS_REQUIRE(t, ac.count() == 0);
    }
    TS_REQUIRE(t, budget.snapshot().occupied == 0);
    TS_REQUIRE(t, upstream.deallocCalls == 1);

    // External no-query provider with zero built-in ledger dependency
    ExternalProvider ext{256, 0};
    TianShu::Memory::BudgetedResource<ExternalProvider> extRes(ext, upstream);
    auto extOk = extRes.tryAllocate(64, 8);
    TS_REQUIRE(t, extOk.has_value() && ext.used >= 64);
    extRes.deallocate(*extOk, 64, 8);
    TS_REQUIRE(t, ext.used == 0);

    // Hierarchy depth 3 comparison
    auto root = TianShu::Resources::BudgetNode::createRoot(512);
    TS_REQUIRE(t, root.has_value());
    auto mid = root->createChild(256);
    TS_REQUIRE(t, mid.has_value());
    auto leaf = mid->createChild(128);
    TS_REQUIRE(t, leaf.has_value());
    TianShu::Memory::BudgetedResource<TianShu::Resources::BudgetNode> hierRes(*leaf, upstream);
    auto hOk = hierRes.tryAllocate(32, 8);
    TS_REQUIRE(t, hOk.has_value());
    hierRes.deallocate(*hOk, 32, 8);
    TS_REQUIRE(t, root->snapshot().occupied == 0);

    // P03: Failing/throwing event sink during TrackedResource deallocation MUST NOT block refund!
    struct ThrowingSink
    {
        int calls = 0;
        bool operator()(const TianShu::Diagnostics::EventView&)
        {
            ++calls;
            throw std::bad_alloc();
        }
    };
    ThrowingSink sink;
    TianShu::Memory::TrackedResource<ThrowingSink> tracked(budgeted, sink);
    void* tp = tracked.allocate(32, 8);
    TS_REQUIRE(t, tp != nullptr);
    tracked.deallocate(tp, 32, 8);
    TS_REQUIRE(t, budget.snapshot().occupied == 0);
    TS_REQUIRE(t, sink.calls >= 2);
}

void testP04BufferZeroCopySliceAndReadExactZeroTempAlloc(TianShu::TestSupport::TestCounter& t)
{
    const std::byte data[] = {
        std::byte{0}, std::byte{1}, std::byte{2}, std::byte{3},
        std::byte{4}, std::byte{5}, std::byte{6}, std::byte{7}};
    auto buf = TianShu::Buffers::Buffer::copyFrom(data);
    TS_REQUIRE(t, buf.has_value());

    {
        ScopedAllocCounter ac;
        auto s1 = buf->slice(1, 6);
        auto s2 = s1->slice(1, 4);
        auto s3 = s2->slice(1, 2);
        auto emptySlice = s3->slice(0, 0);
        TS_REQUIRE(t, s3.has_value() && s3->size() == 2);
        TS_REQUIRE(t, emptySlice.has_value() && emptySlice->hasStorage());

        auto reader = TianShu::IO::MemoryReader::fromBuffer(std::move(*s3));
        TS_REQUIRE(t, reader.has_value());
        std::byte out[2]{};
        auto rr = TianShu::IO::read_exact(*reader, 0, out);
        TS_REQUIRE(t, rr.has_value());
        TS_REQUIRE(t, out[0] == std::byte{3} && out[1] == std::byte{4});
        TS_REQUIRE(t, ac.count() == 0);
    }
}

void testP05BufferedWindowExactReadAmplification(TianShu::TestSupport::TestCounter& t)
{
    // Exact P05 spec scenario:
    // Stable 8-byte source, window cap 4, reads 1 byte at offsets 0, 2, 4 ->
    // MUST do EXACTLY 2 underlying reads fetching 8 bytes total, delivering 3 bytes!
    // With cap 0 -> 3 direct reads fetching 3 bytes total!
    struct Stable8Source
    {
        std::byte bytes[8] = {
            std::byte{10}, std::byte{11}, std::byte{12}, std::byte{13},
            std::byte{14}, std::byte{15}, std::byte{16}, std::byte{17}};
        std::size_t readCalls = 0;
        std::size_t underlyingBytesReturned = 0;

        [[nodiscard]] std::expected<TianShu::IO::ReadResult, TianShu::IO::ReadError> readAt(
            std::uint64_t offset, std::span<std::byte> target) noexcept
        {
            ++readCalls;
            if (offset >= 8) {
                return TianShu::IO::ReadResult{0, true};
            }
            const std::size_t avail = static_cast<std::size_t>(8 - offset);
            const std::size_t take = std::min(avail, target.size());
            std::memcpy(target.data(), bytes + offset, take);
            underlyingBytesReturned += take;
            return TianShu::IO::ReadResult{take, (offset + take) >= 8};
        }
    };

    struct StableGuard
    {
        struct Retention
        {
            std::uint64_t version = 1;
        };
        struct Proof
        {
            std::size_t reqLen = 0;
            std::size_t maxLen = 0;
            bool isDirect = false;

            [[nodiscard]] bool direct() const noexcept { return isDirect; }
            [[nodiscard]] std::size_t prefix() const noexcept { return reqLen; }
            [[nodiscard]] std::size_t limit() const noexcept { return maxLen; }
            [[nodiscard]] std::optional<Retention> retention() const noexcept { return Retention{1}; }
        };

        [[nodiscard]] std::expected<Proof, TianShu::IO::ReadError> acquire(
            std::uint64_t, std::size_t n, std::size_t cap) noexcept
        {
            return Proof{n, std::max(n, cap), cap == 0};
        }

        [[nodiscard]] std::expected<void, TianShu::IO::ReadError> check(const Proof&) noexcept
        {
            return {};
        }

        [[nodiscard]] std::expected<bool, TianShu::IO::ReadError> matches(
            const Proof&, const Retention& saved) noexcept
        {
            return saved.version == 1;
        }
    };

    // Capacity 4 with explicit authorization & version guard
    {
        Stable8Source src;
        StableGuard guard;
        TianShu::IO::BufferedReader<Stable8Source, StableGuard> reader(src, guard, 4);
        std::byte out{};
        TS_REQUIRE(t, TianShu::IO::read_exact(reader, 0, std::span(&out, 1)).has_value() && out == std::byte{10});
        TS_REQUIRE(t, TianShu::IO::read_exact(reader, 2, std::span(&out, 1)).has_value() && out == std::byte{12});
        TS_REQUIRE(t, TianShu::IO::read_exact(reader, 4, std::span(&out, 1)).has_value() && out == std::byte{14});
        TS_REQUIRE(t, src.readCalls == 2);
        TS_REQUIRE(t, src.underlyingBytesReturned == 8);
    }

    // Capacity 0 direct passthrough
    {
        Stable8Source src;
        StableGuard guard;
        TianShu::IO::BufferedReader<Stable8Source, StableGuard> reader(src, guard, 0);
        std::byte out{};
        TS_REQUIRE(t, TianShu::IO::read_exact(reader, 0, std::span(&out, 1)).has_value() && out == std::byte{10});
        TS_REQUIRE(t, TianShu::IO::read_exact(reader, 2, std::span(&out, 1)).has_value() && out == std::byte{12});
        TS_REQUIRE(t, TianShu::IO::read_exact(reader, 4, std::span(&out, 1)).has_value() && out == std::byte{14});
        TS_REQUIRE(t, src.readCalls == 3);
        TS_REQUIRE(t, src.underlyingBytesReturned == 3);
    }
}

void testP06PreallocatedBoundedHandoffZeroQueueAlloc(TianShu::TestSupport::TestCounter& t)
{
    struct Job
    {
        int* completedCounter = nullptr;
        void run() noexcept { ++(*completedCounter); }
        void cancel() noexcept { ++(*completedCounter); }
        void fail() noexcept { ++(*completedCounter); }
    };

    struct BoundedExecutor
    {
        struct Slot
        {
            std::optional<Job> job;
            std::move_only_function<void() noexcept> exit;
        };
        std::vector<Slot> ring;
        std::size_t head = 0;
        std::size_t count = 0;

        explicit BoundedExecutor(std::size_t cap) : ring(cap) {}

        [[nodiscard]] std::expected<void, TianShu::Tasks::SubmitError> submit(
            Job& job,
            std::stop_token,
            std::optional<std::chrono::steady_clock::time_point>) noexcept
        {
            if (count >= ring.size()) {
                return std::unexpected(TianShu::Tasks::SubmitError{TianShu::Tasks::SubmitErrc::Full});
            }
            const std::size_t idx = (head + count) % ring.size();
            ring[idx].job.emplace(std::move(job));
            ring[idx].exit = {};
            ++count;
            return {};
        }

        [[nodiscard]] std::expected<void, TianShu::Tasks::SubmitError> submitTracked(
            Job& job,
            std::stop_token,
            std::optional<std::chrono::steady_clock::time_point>,
            std::move_only_function<void() noexcept>& exit) noexcept
        {
            if (count >= ring.size()) {
                return std::unexpected(TianShu::Tasks::SubmitError{TianShu::Tasks::SubmitErrc::Full});
            }
            const std::size_t idx = (head + count) % ring.size();
            ring[idx].job.emplace(std::move(job));
            ring[idx].exit = std::move(exit);
            ++count;
            return {};
        }

        void drainAll() noexcept
        {
            while (count > 0) {
                auto& s = ring[head];
                s.job->run();
                s.job.reset();
                auto fn = std::move(s.exit);
                head = (head + 1) % ring.size();
                --count;
                if (fn) {
                    fn();
                }
            }
        }
    };

    BoundedExecutor exec(2);
    TianShu::Tasks::Scope scope;
    int done = 0;

    Job j1{&done};
    Job j2{&done};
    Job j3{&done};
    TS_REQUIRE(t, scope.submit(exec, j1).has_value());
    TS_REQUIRE(t, scope.submit(exec, j2).has_value());
    const auto fullRes = scope.submit(exec, j3);
    TS_REQUIRE(t, !fullRes.has_value() && fullRes.error().code == TianShu::Tasks::SubmitErrc::Full);
    TS_REQUIRE(t, j3.completedCounter == &done);

    exec.drainAll();
    scope.requestClose();
    TS_REQUIRE(t, scope.waitDrained().status == TianShu::Tasks::DrainStatus::Drained);
    TS_REQUIRE(t, done == 2);
}

} // namespace

#if defined(__has_feature)
#    if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#        define TIANSHU_UNDER_SANITIZER 1
#    endif
#endif
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#    define TIANSHU_UNDER_SANITIZER 1
#endif

#ifndef TIANSHU_UNDER_SANITIZER
void* operator new(std::size_t size)
{
    if (g_countAllocs) {
        ++g_allocCount;
    }
    if (void* p = std::malloc(size == 0 ? 1 : size)) {
        return p;
    }
    throw std::bad_alloc();
}

void operator delete(void* p) noexcept
{
    std::free(p);
}

void operator delete(void* p, std::size_t) noexcept
{
    std::free(p);
}
#endif

int main()
{
    TianShu::TestSupport::TestCounter t;
    testP01ScalarZeroAlloc(t);
    testP02ArenaInBlockZeroUpstream(t);
    testP03BudgetComparisonAndZeroAllocRollback(t);
    testP04BufferZeroCopySliceAndReadExactZeroTempAlloc(t);
    testP05BufferedWindowExactReadAmplification(t);
    testP06PreallocatedBoundedHandoffZeroQueueAlloc(t);
    return t.finish("Perf.P01_P06");
}
