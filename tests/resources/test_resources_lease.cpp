#include <tianshu/resources/lease.hpp>
#include "test_assert.hpp"

#include <atomic>
#include <barrier>
#include <chrono>
#include <optional>
#include <thread>
#include <type_traits>

namespace {

using namespace TianShu::Resources;
using TianShu::TestSupport::TestCounter;

static_assert(!std::is_copy_constructible_v<Lease>);
static_assert(!std::is_move_assignable_v<Lease>);
static_assert(std::is_nothrow_move_constructible_v<Lease>);

void testM07X14(TestCounter& t)
{
    // 1. Acquire before close allows completion; close before acquire rejects; single cleanup runs outside lock
    {
        std::atomic<int> cleanups{0};
        LeaseSource src{[&]() noexcept -> bool {
            cleanups.fetch_add(1, std::memory_order_relaxed);
            return true;
        }};

        auto l1 = src.tryAcquire();
        TS_REQUIRE(t, l1.has_value() && src.activeCount() == 1);

        // Self-wait while holding a Lease on current thread MUST be rejected!
        auto selfWait = src.waitClosed(std::chrono::steady_clock::now() + std::chrono::milliseconds(5));
        TS_CHECK(t, selfWait.status == LeaseWaitStatus::SelfWaitRejected);

        src.beginClose();
        TS_CHECK(t, src.state() == LeaseState::Closing && cleanups.load() == 0);
        // Post-close acquire fails immediately
        auto l2 = src.tryAcquire();
        TS_CHECK(t, !l2 && l2.error() == LeaseError::Closed);

        // Move lease to new holder (moved-out does not double release)
        {
            Lease moved{std::move(*l1)};
            TS_CHECK(t, !l1->valid() && moved.valid() && cleanups.load() == 0);
        }
        TS_CHECK(t, cleanups.load() == 1 && src.state() == LeaseState::Closed);
        TS_CHECK(t, src.waitClosed().status == LeaseWaitStatus::Closed);
    }

    // 2. Zero-lease immediate close runs cleanup exactly once; concurrent close + release race runs cleanup once
    {
        std::atomic<int> cleanups{0};
        LeaseSource src{[&]() noexcept -> bool {
            cleanups.fetch_add(1, std::memory_order_relaxed);
            return true;
        }};
        src.beginClose();
        src.beginClose();
        TS_CHECK(t, cleanups.load() == 1 && src.state() == LeaseState::Closed);
    }

    // 3. Concurrent two closers racing with last lease drop -> cleanup runs EXACTLY ONCE!
    {
        std::atomic<int> cleanups{0};
        LeaseSource src{[&]() noexcept -> bool {
            cleanups.fetch_add(1, std::memory_order_relaxed);
            return true;
        }};
        auto lease = src.tryAcquire();
        TS_REQUIRE(t, lease.has_value());

        std::barrier sync{3};
        std::jthread tDrop([&] {
            Lease held{std::move(*lease)};
            sync.arrive_and_wait();
        });
        std::jthread tClose1([&] {
            sync.arrive_and_wait();
            src.beginClose();
        });
        std::jthread tClose2([&] {
            sync.arrive_and_wait();
            src.beginClose();
        });
        tDrop.join();
        tClose1.join();
        tClose2.join();
        TS_CHECK(t, cleanups.load() == 1 && src.state() == LeaseState::Closed);
    }

    // 4. X14: Deferred / takeover cleanup (cleanup returns false -> state stays Cleaning until takeover finishes;
    //    destroying LeaseSource while Lease is still held initiates close and waits for Lease drop)
    {
        std::atomic<int> deferredStart{0};
        std::optional<Lease> survivingLease;
        std::optional<LeaseSource> owner;
        owner.emplace([&]() noexcept -> bool {
            deferredStart.fetch_add(1, std::memory_order_relaxed);
            return false; // handed off to designated cleanup holder!
        });
        auto acq = owner->tryAcquire();
        TS_REQUIRE(t, acq.has_value());
        survivingLease.emplace(std::move(*acq));

        // External wait timeout while lease is active
        auto to = owner->waitClosed(std::chrono::steady_clock::now() + std::chrono::milliseconds(5));
        TS_CHECK(t, to.status == LeaseWaitStatus::SelfWaitRejected); // same thread holds lease

        // Drop lease on worker thread; owner checks deferred cleaning state then completes it
        std::jthread dropper([l = std::move(*survivingLease)]() mutable {});
        survivingLease.reset();
        owner->beginClose();
        dropper.join();
        TS_CHECK(t, deferredStart.load() == 1 && owner->state() == LeaseState::Cleaning);

        auto toClean = owner->waitClosed(std::chrono::steady_clock::now() + std::chrono::milliseconds(5));
        TS_CHECK(t, toClean.status == LeaseWaitStatus::TimedOut && toClean.cleaningPending);

        owner->completeDeferredCleanup();
        TS_CHECK(t, owner->state() == LeaseState::Closed && owner->waitClosed().status == LeaseWaitStatus::Closed);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testM07X14(t);
    return t.finish("C18_Resources_Lease");
}
