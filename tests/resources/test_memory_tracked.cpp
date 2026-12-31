#include "memory_tracked/memory_tracked.hpp"
#include "test_assert.hpp"

#include <expected>
#include <memory>
#include <memory_resource>
#include <stdexcept>

namespace {

using namespace TianShu::Memory;
using namespace TianShu::Diagnostics;
using TianShu::TestSupport::TestCounter;

struct MoveOnlyError
{
    int code = 0;
    explicit MoveOnlyError(int c) noexcept : code(c) {}
    MoveOnlyError(const MoveOnlyError&) = delete;
    MoveOnlyError& operator=(const MoveOnlyError&) = delete;
    MoveOnlyError(MoveOnlyError&&) noexcept = default;
    MoveOnlyError& operator=(MoveOnlyError&&) noexcept = default;
};

struct ReentrantSink
{
    std::pmr::memory_resource* tracker = nullptr;
    bool reject = false;
    bool throwErr = false;
    int notifications = 0;

    bool operator()(const EventView&)
    {
        ++notifications;
        if (tracker != nullptr) {
            // Reentrant allocation through same tracker: stats MUST still update, nested notification dropped!
            void* nested = tracker->allocate(16, 8);
            tracker->deallocate(nested, 16, 8);
        }
        if (throwErr) {
            throw std::runtime_error("sink failure");
        }
        return !reject;
    }
};

void testM08B05X08(TestCounter& t)
{
    // 1. Reentrant sink updates stats, drops nested notifications once each, and never blocks dealloc
    {
        ReentrantSink sink;
        TrackedResource<ReentrantSink> tracked{*std::pmr::new_delete_resource(), sink};
        sink.tracker = &tracked;

        void* p = tracked.allocate(64, 16);
        TS_REQUIRE(t, p != nullptr);
        // Outer alloc(64) + nested alloc(16) + nested dealloc(16) -> live=64, peak=80, allocs=2, deallocs=1, dropped=2!
        auto st = tracked.stats();
        TS_CHECK(t, st.allocations == 2 && st.deallocations == 1 &&
            st.currentBytes == 64 && st.peakBytes == 80 && st.droppedEvents == 2);

        // Sink rejects & throws during dealloc -> real deallocation still completes!
        sink.tracker = nullptr;
        sink.reject = true;
        sink.throwErr = true;
        tracked.deallocate(p, 64, 16);
        st = tracked.stats();
        TS_CHECK(t, st.deallocations == 2 && st.currentBytes == 0 && st.droppedEvents == 3);
    }

    // 2. M08: move-only result AND non-copyable error pass through observeTyped without copying!
    {
        ReentrantSink sink;
        sink.reject = true;
        TrackedResource<ReentrantSink> tracked{*std::pmr::new_delete_resource(), sink};

        auto ok = tracked.observeTyped(32, []() -> std::expected<std::unique_ptr<int>, MoveOnlyError> {
            return std::make_unique<int>(99);
        });
        TS_CHECK(t, ok.has_value() && **ok == 99);

        auto fail = tracked.observeTyped(32, []() -> std::expected<std::unique_ptr<int>, MoveOnlyError> {
            return std::unexpected(MoveOnlyError{7});
        });
        TS_CHECK(t, !fail.has_value() && fail.error().code == 7);
        TS_CHECK(t, tracked.stats().allocations == 1 && tracked.stats().failedAllocations == 1);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testM08B05X08(t);
    return t.finish("C12_Memory_Tracked");
}
