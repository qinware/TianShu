#include <tianshu/buffers.hpp>
#include <tianshu/io/file_reader.hpp>
#include <tianshu/io/reader.hpp>
#include <tianshu/memory/budgeted.hpp>
#include <tianshu/resources/budget.hpp>
#include <tianshu/resources/lease.hpp>
#include <tianshu/tasks/scope.hpp>
#include "io/memory_reader.hpp"
#include "test_assert.hpp"

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <memory_resource>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace TianShu::Buffers;
using namespace TianShu::IO;
using namespace TianShu::Memory;
using namespace TianShu::Resources;
using namespace TianShu::Tasks;
using TianShu::TestSupport::TestCounter;

// 4096-byte async read job following docs/architecture/read-operation.md walkthrough!
template<Reader R>
struct AsyncReadJob
{
    std::shared_ptr<R> reader;
    std::optional<Lease> readLease; // omitted in CASE4 when owner holds lifetime directly!
    std::pmr::memory_resource* allocator = nullptr;
    std::uint64_t offset = 0;
    std::size_t length = 4096;
    std::optional<ResultChannel<Buffer>::Publisher> publisher;
    std::stop_token token;

    AsyncReadJob(
        std::shared_ptr<R> r,
        std::optional<Lease> l,
        std::pmr::memory_resource* alloc,
        std::uint64_t off,
        std::size_t len,
        ResultChannel<Buffer>::Publisher pub,
        std::stop_token tok) noexcept
        : reader(std::move(r))
        , readLease(std::move(l))
        , allocator(alloc)
        , offset(off)
        , length(len)
        , publisher(std::move(pub))
        , token(std::move(tok))
    {
    }

    AsyncReadJob(const AsyncReadJob&) = delete;
    AsyncReadJob& operator=(const AsyncReadJob&) = delete;
    AsyncReadJob(AsyncReadJob&&) noexcept = default;
    AsyncReadJob& operator=(AsyncReadJob&&) = delete;
    ~AsyncReadJob() noexcept = default;

    void run() noexcept
    {
        if (token.stop_requested()) {
            cancel();
            return;
        }
        // Allocate target block via budgeted allocator, read 4096 bytes, freeze into Buffer, release lease!
        void* raw = nullptr;
        try {
            raw = allocator->allocate(length, alignof(std::max_align_t));
        } catch (...) {
            readLease.reset();
            if (publisher) publisher->publishTerminal(TaskStatus::Failed);
            return;
        }

        auto targetSpan = std::span<std::byte>{static_cast<std::byte*>(raw), length};
        const auto rr = read_exact(*reader, offset, targetSpan);
        readLease.reset(); // release reading lease as soon as reading ends!
        if (!rr) {
            allocator->deallocate(raw, length, alignof(std::max_align_t));
            if (publisher) publisher->publishTerminal(TaskStatus::Failed);
            return;
        }

        struct RawBlockOwner
        {
            void* ptr;
            std::size_t bytes;
            std::pmr::memory_resource* alloc;
        };
        RawBlockOwner owner{raw, length, allocator};
        auto frozen = Buffer::adopt(
            owner,
            targetSpan,
            [](RawBlockOwner&& b) noexcept {
                if (b.ptr != nullptr && b.alloc != nullptr) {
                    b.alloc->deallocate(b.ptr, b.bytes, alignof(std::max_align_t));
                    b.ptr = nullptr;
                }
            },
            /*writableAliasesRevoked=*/true);
        if (!frozen) {
            allocator->deallocate(raw, length, alignof(std::max_align_t));
            if (publisher) publisher->publishTerminal(TaskStatus::Failed);
            return;
        }
        if (publisher) {
            publisher->publishValue(std::move(*frozen));
        }
    }

    void cancel() noexcept
    {
        readLease.reset();
        if (publisher) publisher->publishTerminal(TaskStatus::Cancelled);
    }

    void fail() noexcept
    {
        readLease.reset();
        if (publisher) publisher->publishTerminal(TaskStatus::Failed);
    }
};

template<class Job>
struct TrackedTestExecutor
{
    bool rejectNext = false;
    bool inlineMode = false;

    std::expected<void, SubmitError> submit(
        Job&, std::stop_token, std::optional<std::chrono::steady_clock::time_point>) noexcept
    {
        return {};
    }

    std::expected<void, SubmitError> submitTracked(
        Job& job,
        std::stop_token,
        std::optional<std::chrono::steady_clock::time_point>,
        std::move_only_function<void() noexcept>& exitConfirm) noexcept
    {
        if (rejectNext) {
            rejectNext = false;
            return std::unexpected(SubmitError{SubmitErrc::Full});
        }
        if (inlineMode) {
            Job local{std::move(job)};
            auto exitFn = std::move(exitConfirm);
            local.run();
            exitFn();
            return {};
        }
        try {
            std::thread([j = std::move(job), ex = std::move(exitConfirm)]() mutable noexcept {
                j.run();
                // Destroy job captures BEFORE exit confirmation!
                { Job drop = std::move(j); }
                ex();
            }).detach();
        } catch (...) {
            return std::unexpected(SubmitError{SubmitErrc::PreparationFailed});
        }
        return {};
    }
};

// External budget provider for CASE2 (closure 8 without built-in ledger)
enum class ExtReadErr { Insufficient, Rejected };
struct ExtReadProvider
{
    std::atomic<std::size_t> avail{65536};
    struct Charge
    {
        ExtReadProvider* p;
        std::size_t b;
        Charge(ExtReadProvider* x, std::size_t n) noexcept : p(x), b(n) {}
        Charge(const Charge&) = delete;
        Charge(Charge&& o) noexcept : p(o.p), b(o.b) { o.p = nullptr; o.b = 0; }
        Charge& operator=(Charge&&) = delete;
        void release() noexcept { if (p) { p->avail.fetch_add(b); p = nullptr; b = 0; } }
    };
    struct Reservation
    {
        ExtReadProvider* p;
        std::size_t b;
        Reservation(ExtReadProvider* x, std::size_t n) noexcept : p(x), b(n) {}
        Reservation(const Reservation&) = delete;
        Reservation(Reservation&& o) noexcept : p(o.p), b(o.b) { o.p = nullptr; o.b = 0; }
        Reservation& operator=(Reservation&&) = delete;
        ~Reservation() noexcept { if (p) { p->avail.fetch_add(b); p = nullptr; b = 0; } }
        std::expected<Charge, ExtReadErr> commit(std::size_t n) noexcept
        {
            auto* x = p; p = nullptr; b = 0;
            return Charge{x, n};
        }
    };
    std::expected<Reservation, ExtReadErr> reserve(std::size_t n) noexcept
    {
        auto cur = avail.load();
        while (true) {
            if (n == 0 || n > cur) return std::unexpected(ExtReadErr::Insufficient);
            if (avail.compare_exchange_weak(cur, cur - n)) {
                return Reservation{this, n};
            }
        }
    }
};

void testV09AllFourConfigurations(TestCounter& t)
{
    const auto dir = std::filesystem::temp_directory_path() /
        ("tianshu_test_v09_" + std::to_string(TianShu::TestSupport::currentProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const auto filePath = dir / "data4096.bin";
    std::vector<std::byte> payload(4096);
    for (std::size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<std::byte>((i * 31 + 7) & 0xFFu);
    }
    {
        std::ofstream ofs(filePath, std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char*>(payload.data()), 4096);
    }

    // CASE1: C03 + C06 + C08 + C09 + C18 + C22 (closure 9 — FileReader + Budget + Lease + Scope)
    // Tests async completion, slice outliving closed session, rejection, and abandoned claim!
    {
        Budget budget{65536};
        BudgetedResource<Budget> budgeted{budget, *std::pmr::new_delete_resource()};
        auto fr = FileReader::open(filePath);
        TS_REQUIRE(t, fr.has_value());
        auto readerPtr = std::make_shared<FileReader>(std::move(*fr));
        LeaseSource leaseSrc;
        Scope scope;
        TrackedTestExecutor<AsyncReadJob<FileReader>> exec;

        // 1a. Normal 4096-byte async read -> claim once, keep slice, close session, THEN drop slice to refund!
        auto [pub, claim] = ResultChannel<Buffer>::create();
        auto lease = leaseSrc.tryAcquire();
        TS_REQUIRE(t, lease.has_value());
        AsyncReadJob<FileReader> job{readerPtr, std::move(*lease), &budgeted, 0, 4096, std::move(pub), scope.stopToken()};
        TS_REQUIRE(t, scope.submit(exec, job).has_value());

        TS_CHECK(t, claim.waitStatus() == TaskStatus::Succeeded);
        auto outBuf = claim.take();
        TS_REQUIRE(t, outBuf.has_value() && outBuf->size() == 4096);
        TS_CHECK(t, !claim.take().has_value()); // single-claim enforced!
        auto tailSlice = outBuf->slice(4092, 4);
        TS_REQUIRE(t, tailSlice.has_value());
        outBuf = Buffer{};

        // Close session & drain scope: output slice STILL lives and budget stays occupied!
        scope.requestClose();
        leaseSrc.beginClose();
        TS_CHECK(t, scope.waitDrained().status == DrainStatus::Drained);
        TS_CHECK(t, leaseSrc.waitClosed().status == LeaseWaitStatus::Closed);
        TS_CHECK(t, budget.snapshot().occupied >= 4096);
        TS_CHECK(t, tailSlice->view()[0] == payload[4092] && tailSlice->view()[3] == payload[4095]);

        // Drop final slice -> budget returns to 0!
        tailSlice = Buffer{};
        TS_CHECK(t, budget.snapshot().occupied == 0 && budget.snapshot().reserved == 0);

        // 1b. Abandon claim before publish + rejection retains job!
        Scope scope2;
        exec.rejectNext = true;
        auto [pubRej, claimRej] = ResultChannel<Buffer>::create();
        AsyncReadJob<FileReader> rejJob{readerPtr, std::nullopt, &budgeted, 0, 4096, std::move(pubRej), scope2.stopToken()};
        TS_CHECK(t, !scope2.submit(exec, rejJob).has_value() && rejJob.reader != nullptr);

        exec.inlineMode = true;
        auto [pubAb, claimAb] = ResultChannel<Buffer>::create();
        claimAb.abandon();
        AsyncReadJob<FileReader> abJob{readerPtr, std::nullopt, &budgeted, 0, 4096, std::move(pubAb), scope2.stopToken()};
        TS_CHECK(t, scope2.submit(exec, abJob).has_value());
        scope2.requestClose();
        TS_CHECK(t, scope2.waitDrained().status == DrainStatus::Drained);
        TS_CHECK(t, budget.snapshot().occupied == 0);
    }

    // CASE2: C03 + C06 + C08 + C18 + C22 (closure 8 — external budget provider replaces built-in Budget!)
    {
        ExtReadProvider extProv;
        BudgetedResource<ExtReadProvider> budgeted{extProv, *std::pmr::new_delete_resource()};
        auto fr = FileReader::open(filePath);
        auto readerPtr = std::make_shared<FileReader>(std::move(*fr));
        LeaseSource leaseSrc;
        Scope scope;
        TrackedTestExecutor<AsyncReadJob<FileReader>> exec;
        exec.inlineMode = true;

        auto [pub, claim] = ResultChannel<Buffer>::create();
        auto lease = leaseSrc.tryAcquire();
        AsyncReadJob<FileReader> job{readerPtr, std::move(*lease), &budgeted, 0, 4096, std::move(pub), scope.stopToken()};
        TS_REQUIRE(t, scope.submit(exec, job).has_value());
        auto outBuf = claim.take();
        TS_REQUIRE(t, outBuf.has_value() && extProv.avail.load() < 65536);
        outBuf = Buffer{};
        TS_CHECK(t, extProv.avail.load() == 65536);
        scope.requestClose();
        leaseSrc.beginClose();
        TS_CHECK(t, scope.waitDrained().status == DrainStatus::Drained);
    }

    // CASE3: C03 + C04 + C08 + C09 + C18 + C22 (closure 8 — MemoryReader replaces FileReader!)
    {
        Budget budget{65536};
        BudgetedResource<Budget> budgeted{budget, *std::pmr::new_delete_resource()};
        auto srcBuf = Buffer::copyFrom(payload);
        auto mr = MemoryReader::fromBuffer(std::move(*srcBuf));
        auto readerPtr = std::make_shared<MemoryReader>(std::move(*mr));
        LeaseSource leaseSrc;
        Scope scope;
        TrackedTestExecutor<AsyncReadJob<MemoryReader>> exec;
        exec.inlineMode = true;

        auto [pub, claim] = ResultChannel<Buffer>::create();
        auto lease = leaseSrc.tryAcquire();
        AsyncReadJob<MemoryReader> job{readerPtr, std::move(*lease), &budgeted, 0, 4096, std::move(pub), scope.stopToken()};
        TS_REQUIRE(t, scope.submit(exec, job).has_value());
        auto outBuf = claim.take();
        TS_REQUIRE(t, outBuf.has_value() && std::memcmp(outBuf->view().data(), payload.data(), 4096) == 0);
        outBuf = Buffer{};
        TS_CHECK(t, budget.snapshot().occupied == 0);
        scope.requestClose();
        leaseSrc.beginClose();
        TS_CHECK(t, scope.waitDrained().status == DrainStatus::Drained);
    }

    // CASE4: C03 + C04 + C08 + C09 + C22 (closure 7 — MemoryReader without Lease!)
    {
        Budget budget{65536};
        BudgetedResource<Budget> budgeted{budget, *std::pmr::new_delete_resource()};
        auto srcBuf = Buffer::copyFrom(payload);
        auto mr = MemoryReader::fromBuffer(std::move(*srcBuf));
        auto readerPtr = std::make_shared<MemoryReader>(std::move(*mr));
        Scope scope;
        TrackedTestExecutor<AsyncReadJob<MemoryReader>> exec;
        exec.inlineMode = true;

        auto [pub, claim] = ResultChannel<Buffer>::create();
        AsyncReadJob<MemoryReader> job{readerPtr, std::nullopt, &budgeted, 0, 4096, std::move(pub), scope.stopToken()};
        TS_REQUIRE(t, scope.submit(exec, job).has_value());
        auto outBuf = claim.take();
        TS_REQUIRE(t, outBuf.has_value() && outBuf->size() == 4096);
        outBuf = Buffer{};
        TS_CHECK(t, budget.snapshot().occupied == 0);
        scope.requestClose();
        TS_CHECK(t, scope.waitDrained().status == DrainStatus::Drained);
    }

    std::filesystem::remove_all(dir);
}

} // namespace

int main()
{
    TestCounter t;
    testV09AllFourConfigurations(t);
    return t.finish("V09_AsyncRead");
}
