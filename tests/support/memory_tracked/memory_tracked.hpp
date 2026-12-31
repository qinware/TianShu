#ifndef TIANSHU_SUPPORT_MEMORY_TRACKED_HPP
#define TIANSHU_SUPPORT_MEMORY_TRACKED_HPP

// C12 observability support (depends ONLY on C11 Diagnostics + standard library; NOT installed).
#include "diagnostics/diagnostics.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory_resource>
#include <mutex>
#include <type_traits>
#include <utility>

namespace TianShu::Memory {

struct TrackedStats
{
    std::uint64_t allocations = 0;
    std::uint64_t deallocations = 0;
    std::uint64_t failedAllocations = 0;
    std::size_t currentBytes = 0;
    std::size_t peakBytes = 0;
    std::uint64_t droppedEvents = 0;
};

// Observability PMR wrapper recording allocations, real releases, and peak in registration order.
// Never modifies allocation outcomes or blocks deallocation when sink rejects/throws/closes (M08, B05, X08).
template<Diagnostics::EventSink Sink>
class TrackedResource final : public std::pmr::memory_resource
{
public:
    TrackedResource(std::pmr::memory_resource& upstream, Sink& sink) noexcept
        : m_upstream(&upstream)
        , m_dispatcher(sink)
    {
    }

    TrackedResource(std::pmr::memory_resource&, Sink&&) = delete;
    TrackedResource(const TrackedResource&) = delete;
    TrackedResource& operator=(const TrackedResource&) = delete;
    TrackedResource(TrackedResource&&) = delete;
    TrackedResource& operator=(TrackedResource&&) = delete;
    ~TrackedResource() override = default;

    // Typed pass-through observing move-only results and non-copyable errors without calling unchecked value().
    template<class Fn>
    auto observeTyped(std::size_t bytes, Fn&& allocateFn) noexcept(noexcept(allocateFn()))
    {
        auto result = allocateFn();
        if (result.has_value()) {
            recordAllocAndNotify(bytes);
        } else {
            recordFailAndNotify(bytes);
        }
        return result;
    }

    void closeNotifications() noexcept
    {
        m_dispatcher.close();
    }

    [[nodiscard]] TrackedStats stats() const noexcept
    {
        std::scoped_lock lock{m_mutex};
        TrackedStats s = m_stats;
        s.droppedEvents = m_dispatcher.droppedCount();
        return s;
    }

protected:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        void* ptr = nullptr;
        try {
            ptr = m_upstream->allocate(bytes, alignment);
        } catch (...) {
            recordFailAndNotify(bytes);
            throw;
        }
        recordAllocAndNotify(bytes);
        return ptr;
    }

    void do_deallocate(void* ptr, std::size_t bytes, std::size_t alignment) override
    {
        // Always execute real upstream deallocation first, regardless of sink state!
        m_upstream->deallocate(ptr, bytes, alignment);
        recordDeallocAndNotify(bytes);
    }

    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
    {
        return this == &other;
    }

private:
    void recordAllocAndNotify(std::size_t bytes) noexcept
    {
        std::size_t live = 0;
        std::size_t peak = 0;
        {
            std::scoped_lock lock{m_mutex};
            ++m_stats.allocations;
            m_stats.currentBytes += bytes;
            if (m_stats.currentBytes > m_stats.peakBytes) {
                m_stats.peakBytes = m_stats.currentBytes;
            }
            live = m_stats.currentBytes;
            peak = m_stats.peakBytes;
        }
        const std::array<Diagnostics::EventField, 3> fields{
            Diagnostics::EventField{"bytes", static_cast<std::int64_t>(bytes), {}},
            Diagnostics::EventField{"current", static_cast<std::int64_t>(live), {}},
            Diagnostics::EventField{"peak", static_cast<std::int64_t>(peak), {}}
        };
        (void)m_dispatcher.emit("memory.allocate", fields);
    }

    void recordDeallocAndNotify(std::size_t bytes) noexcept
    {
        std::size_t live = 0;
        {
            std::scoped_lock lock{m_mutex};
            ++m_stats.deallocations;
            m_stats.currentBytes = m_stats.currentBytes >= bytes ? (m_stats.currentBytes - bytes) : 0;
            live = m_stats.currentBytes;
        }
        const std::array<Diagnostics::EventField, 2> fields{
            Diagnostics::EventField{"bytes", static_cast<std::int64_t>(bytes), {}},
            Diagnostics::EventField{"current", static_cast<std::int64_t>(live), {}}
        };
        (void)m_dispatcher.emit("memory.deallocate", fields);
    }

    void recordFailAndNotify(std::size_t bytes) noexcept
    {
        {
            std::scoped_lock lock{m_mutex};
            ++m_stats.failedAllocations;
        }
        const std::array<Diagnostics::EventField, 1> fields{
            Diagnostics::EventField{"bytes", static_cast<std::int64_t>(bytes), {}}
        };
        (void)m_dispatcher.emit("memory.allocate_failed", fields);
    }

    std::pmr::memory_resource* m_upstream = nullptr;
    mutable std::mutex m_mutex;
    TrackedStats m_stats{};
    Diagnostics::EventDispatcher<Sink> m_dispatcher;
};

} // namespace TianShu::Memory

#endif
