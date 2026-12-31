#include <tianshu/memory/budgeted.hpp>
#include "fault_sequence.hpp"
#include "test_assert.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory_resource>
#include <new>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace TianShu::Memory;
using TianShu::TestSupport::FaultSequence;
using TianShu::TestSupport::TestCounter;

// M13 External Provider 1: single-phase debit-on-reserve, minimal (no default ctor, no copy, no assign, no query)
enum class ExtErr1 { Insufficient, Rejected };

struct ExtProvider1
{
    std::size_t available = 0;
    FaultSequence* log = nullptr;

    struct Charge
    {
        ExtProvider1* owner;
        std::size_t bytes;

        explicit Charge(ExtProvider1* o, std::size_t b) noexcept : owner(o), bytes(b) {}
        Charge() = delete;
        Charge(const Charge&) = delete;
        Charge& operator=(const Charge&) = delete;
        Charge(Charge&& other) noexcept : owner(other.owner), bytes(other.bytes)
        {
            other.owner = nullptr;
            other.bytes = 0;
        }
        Charge& operator=(Charge&&) = delete;
        ~Charge() noexcept = default;

        void release() noexcept
        {
            if (owner != nullptr) {
                owner->available += bytes;
                if (owner->log) {
                    owner->log->record("p1_release");
                }
                owner = nullptr;
                bytes = 0;
            }
        }
    };

    struct Reservation
    {
        ExtProvider1* owner;
        std::size_t bytes;

        explicit Reservation(ExtProvider1* o, std::size_t b) noexcept : owner(o), bytes(b) {}
        Reservation() = delete;
        Reservation(const Reservation&) = delete;
        Reservation& operator=(const Reservation&) = delete;
        Reservation(Reservation&& other) noexcept : owner(other.owner), bytes(other.bytes)
        {
            other.owner = nullptr;
            other.bytes = 0;
        }
        Reservation& operator=(Reservation&&) = delete;
        ~Reservation() noexcept
        {
            if (owner != nullptr) {
                owner->available += bytes;
                if (owner->log) {
                    owner->log->record("p1_revoke");
                }
                owner = nullptr;
                bytes = 0;
            }
        }

        std::expected<Charge, ExtErr1> commit(std::size_t b) noexcept
        {
            if (owner == nullptr || b != bytes) {
                return std::unexpected(ExtErr1::Rejected);
            }
            auto* o = owner;
            owner = nullptr;
            bytes = 0;
            if (o->log) {
                o->log->record("p1_commit");
            }
            return Charge{o, b};
        }
    };

    std::expected<Reservation, ExtErr1> reserve(std::size_t b) noexcept
    {
        if (b == 0 || b > available) {
            return std::unexpected(ExtErr1::Insufficient);
        }
        available -= b;
        if (log) {
            log->record("p1_reserve");
        }
        return Reservation{this, b};
    }
};

// M13 External Provider 2: two-phase provider supporting injected commit failure (B02)
enum class ExtErr2 { Insufficient, CommitDeclined };

struct ExtProvider2
{
    std::size_t limit = 0;
    std::size_t reserved = 0;
    std::size_t occupied = 0;
    bool failCommit = false;
    FaultSequence* log = nullptr;

    struct Charge
    {
        ExtProvider2* owner;
        std::size_t bytes;
        explicit Charge(ExtProvider2* o, std::size_t b) noexcept : owner(o), bytes(b) {}
        Charge() = delete;
        Charge(const Charge&) = delete;
        Charge& operator=(const Charge&) = delete;
        Charge(Charge&& o) noexcept : owner(o.owner), bytes(o.bytes) { o.owner = nullptr; o.bytes = 0; }
        Charge& operator=(Charge&&) = delete;
        ~Charge() noexcept = default;
        void release() noexcept
        {
            if (owner != nullptr) {
                owner->occupied -= bytes;
                if (owner->log) owner->log->record("p2_release");
                owner = nullptr;
                bytes = 0;
            }
        }
    };

    struct Reservation
    {
        ExtProvider2* owner;
        std::size_t bytes;
        explicit Reservation(ExtProvider2* o, std::size_t b) noexcept : owner(o), bytes(b) {}
        Reservation() = delete;
        Reservation(const Reservation&) = delete;
        Reservation& operator=(const Reservation&) = delete;
        Reservation(Reservation&& o) noexcept : owner(o.owner), bytes(o.bytes) { o.owner = nullptr; o.bytes = 0; }
        Reservation& operator=(Reservation&&) = delete;
        ~Reservation() noexcept
        {
            if (owner != nullptr) {
                owner->reserved -= bytes;
                if (owner->log) owner->log->record("p2_revoke");
                owner = nullptr;
                bytes = 0;
            }
        }

        std::expected<Charge, ExtErr2> commit(std::size_t b) noexcept
        {
            if (owner == nullptr || owner->failCommit || b != bytes) {
                if (owner && owner->log) owner->log->record("p2_commit_fail");
                // Failure leaves reservation intact so caller deallocates block BEFORE revoke!
                return std::unexpected(ExtErr2::CommitDeclined);
            }
            auto* o = owner;
            owner = nullptr;
            bytes = 0;
            o->reserved -= b;
            o->occupied += b;
            if (o->log) o->log->record("p2_commit_ok");
            return Charge{o, b};
        }
    };

    std::expected<Reservation, ExtErr2> reserve(std::size_t b) noexcept
    {
        if (b == 0 || b > limit - (reserved + occupied)) {
            return std::unexpected(ExtErr2::Insufficient);
        }
        reserved += b;
        if (log) log->record("p2_reserve");
        return Reservation{this, b};
    }
};

// M13 Negative compile-time checks
struct NarrowParamProvider
{
    struct C { void release() noexcept {} };
    struct R { std::expected<C, ExtErr1> commit(std::size_t) noexcept { return C{}; } };
    std::expected<R, ExtErr1> reserve(std::uint32_t) noexcept { return R{}; }
};

struct ThrowingReleaseProvider
{
    struct C { void release() {} }; // NOT noexcept!
    struct R { std::expected<C, ExtErr1> commit(std::size_t) noexcept { return C{}; } };
    std::expected<R, ExtErr1> reserve(std::size_t) noexcept { return R{}; }
};

struct RvalueOnlyProvider
{
    struct C { void release() && noexcept {} };
    struct R { std::expected<C, ExtErr1> commit(std::size_t) && noexcept { return C{}; } };
    std::expected<R, ExtErr1> reserve(std::size_t) && noexcept { return R{}; }
};

static_assert(BudgetProvider<ExtProvider1>);
static_assert(BudgetProvider<ExtProvider2>);
static_assert(!BudgetProvider<NarrowParamProvider>);
static_assert(!BudgetProvider<ThrowingReleaseProvider>);
static_assert(!BudgetProvider<RvalueOnlyProvider>);
static_assert(!std::is_constructible_v<BudgetedResource<ExtProvider1>, ExtProvider1&&, std::pmr::memory_resource&>);

class InstrumentedUpstream final : public std::pmr::memory_resource
{
public:
    enum class FailMode { None, BadAlloc, RuntimeError };
    FailMode failMode = FailMode::None;
    int allocCalls = 0;
    int deallocCalls = 0;
    std::size_t liveBytes = 0;
    FaultSequence* log = nullptr;

protected:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        ++allocCalls;
        if (log) log->record("upstream_alloc");
        if (failMode == FailMode::BadAlloc) {
            throw std::bad_alloc{};
        }
        if (failMode == FailMode::RuntimeError) {
            throw std::runtime_error("simulated hardware fault");
        }
        void* p = std::pmr::new_delete_resource()->allocate(bytes, alignment);
        liveBytes += bytes;
        return p;
    }

    void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override
    {
        ++deallocCalls;
        if (log) log->record("upstream_dealloc");
        liveBytes -= bytes;
        std::pmr::new_delete_resource()->deallocate(p, bytes, alignment);
    }

    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
    {
        return this == &other;
    }
};

void testB01B02M13P03(TestCounter& t)
{
    // B01: exact boundary B-1 vs B, zero-byte PMR, over-alignment, invalid alignment, overflow
    const auto B = BudgetedResource<ExtProvider1>::totalRequestBytes(16, 16);
    TS_REQUIRE(t, B.has_value() && *B >= 16);

    InstrumentedUpstream up;
    ExtProvider1 pLow{*B - 1, nullptr};
    BudgetedResource<ExtProvider1> resLow{pLow, up};

    // Insufficient budget -> 0 upstream calls (B01, P03)
    auto lowRes = resLow.tryAllocate(16, 16);
    TS_CHECK(t, !lowRes && lowRes.error().stage == AllocationStage::Reserve &&
        lowRes.error().code == AllocationErrc::BudgetInsufficient);
    TS_CHECK(t, up.allocCalls == 0 && pLow.available == *B - 1);

    // Invalid alignment & overflow -> 0 reserve & 0 upstream calls
    auto badAlign = resLow.tryAllocate(16, 3);
    TS_CHECK(t, !badAlign && badAlign.error().stage == AllocationStage::ParameterCheck &&
        badAlign.error().code == AllocationErrc::InvalidAlignment && up.allocCalls == 0);
    auto ov = resLow.tryAllocate(std::numeric_limits<std::size_t>::max(), 16);
    TS_CHECK(t, !ov && ov.error().stage == AllocationStage::ParameterCheck &&
        ov.error().code == AllocationErrc::SizeOverflow && up.allocCalls == 0);

    // Exact budget B succeeds once, over-aligned (128) works, zero-byte PMR charges & frees cleanly
    ExtProvider1 pExact{*B, nullptr};
    BudgetedResource<ExtProvider1> resExact{pExact, up};
    auto ok = resExact.tryAllocate(16, 16);
    TS_REQUIRE(t, ok.has_value() && pExact.available == 0 && up.allocCalls == 1);
    resExact.deallocateBlock(*ok, 16, 16);
    TS_CHECK(t, pExact.available == *B && up.deallocCalls == 1 && up.liveBytes == 0);

    // Over-aligned request (128 bytes) & zero-byte PMR request
    ExtProvider1 pLarge{4096, nullptr};
    BudgetedResource<ExtProvider1> resLarge{pLarge, up};
    void* oa = resLarge.allocate(32, 128);
    TS_CHECK(t, (reinterpret_cast<std::uintptr_t>(oa) % 128) == 0);
    resLarge.deallocate(oa, 32, 128);
    void* zeroPtr = resLarge.allocate(0, 8);
    TS_CHECK(t, zeroPtr != nullptr && pLarge.available < 4096);
    resLarge.deallocate(zeroPtr, 0, 8);
    TS_CHECK(t, pLarge.available == 4096 && up.liveBytes == 0);

    // B02: Upstream failure -> ONLY revoke (0 dealloc); generic exception NOT classified as BudgetInsufficient!
    {
        FaultSequence seq;
        InstrumentedUpstream failUp;
        failUp.log = &seq;
        failUp.failMode = InstrumentedUpstream::FailMode::RuntimeError;
        ExtProvider2 p2{4096, 0, 0, false, &seq};
        BudgetedResource<ExtProvider2> r2{p2, failUp};

        auto err = r2.tryAllocate(64, 16);
        TS_CHECK(t, !err && err.error().stage == AllocationStage::UpstreamAllocate &&
            err.error().code == AllocationErrc::UpstreamFailure);
        TS_CHECK(t, p2.reserved == 0 && p2.occupied == 0 && failUp.deallocCalls == 0);

        // Standard PMR propagates non-bad_alloc exception verbatim after revoking!
        bool caughtRuntime = false;
        try {
            (void)r2.allocate(64, 16);
        } catch (const std::runtime_error&) {
            caughtRuntime = true;
        }
        TS_CHECK(t, caughtRuntime && p2.reserved == 0 && p2.occupied == 0);
    }

    // B02: Commit failure after upstream allocation -> FIRST upstream dealloc, THEN revoke!
    {
        FaultSequence seq;
        InstrumentedUpstream okUp;
        okUp.log = &seq;
        ExtProvider2 p2{4096, 0, 0, /*failCommit=*/true, &seq};
        BudgetedResource<ExtProvider2> r2{p2, okUp};

        auto err = r2.tryAllocate(64, 16);
        TS_CHECK(t, !err && err.error().stage == AllocationStage::Commit &&
            err.error().code == AllocationErrc::CommitFailed);
        TS_CHECK(t, p2.reserved == 0 && p2.occupied == 0 && okUp.liveBytes == 0);
        const auto ev = seq.snapshot();
        TS_CHECK(t, ev.size() == 5 &&
            ev[0] == "p2_reserve" &&
            ev[1] == "upstream_alloc" &&
            ev[2] == "p2_commit_fail" &&
            ev[3] == "upstream_dealloc" &&
            ev[4] == "p2_revoke");
    }

    // E07: Two wrappers sharing same upstream are NOT equal; PMR copy uses default resource unless passed explicitly
    {
        ExtProvider1 pA{4096, nullptr};
        ExtProvider1 pB{4096, nullptr};
        BudgetedResource<ExtProvider1> rA{pA, up};
        BudgetedResource<ExtProvider1> rB{pB, up};
        TS_CHECK(t, rA.is_equal(rA) && !rA.is_equal(rB));

        std::pmr::vector<int> vA(&rA);
        vA.push_back(42);
        std::pmr::vector<int> vDefaultCopy(vA);
        std::pmr::vector<int> vExplicitCopy(vA, &rA);
        TS_CHECK(t, vDefaultCopy.get_allocator().resource() == std::pmr::get_default_resource());
        TS_CHECK(t, vExplicitCopy.get_allocator().resource() == &rA);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testB01B02M13P03(t);
    return t.finish("C08_Memory_Budgeted");
}
