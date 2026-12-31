#ifndef TIANSHU_SUPPORT_DIAGNOSTICS_HPP
#define TIANSHU_SUPPORT_DIAGNOSTICS_HPP

// C11 observability support (kept under tests/support/, never installed as a public library).
#include <atomic>
#include <concepts>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <optional>
#include <span>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>

namespace TianShu::Diagnostics {

struct EventField
{
    std::string_view key;
    std::int64_t intValue = 0;
    std::string_view textValue{};
};

// Temporarily borrowed read-only event view (no aggregate decomposition promised; extensible fields).
class EventView
{
public:
    EventView(
        std::string_view category,
        std::uint64_t sequence,
        std::optional<std::uint64_t> correlationId,
        std::span<const EventField> fields) noexcept
        : m_category(category)
        , m_sequence(sequence)
        , m_correlationId(correlationId)
        , m_fields(fields)
    {
    }

    [[nodiscard]] std::string_view category() const noexcept { return m_category; }
    [[nodiscard]] std::uint64_t sequence() const noexcept { return m_sequence; }
    [[nodiscard]] std::optional<std::uint64_t> correlationId() const noexcept { return m_correlationId; }
    [[nodiscard]] std::span<const EventField> fields() const noexcept { return m_fields; }

    [[nodiscard]] std::optional<EventField> findField(std::string_view key) const noexcept
    {
        for (const auto& f : m_fields) {
            if (f.key == key) {
                return f;
            }
        }
        return std::nullopt;
    }

private:
    std::string_view m_category;
    std::uint64_t m_sequence;
    std::optional<std::uint64_t> m_correlationId;
    std::span<const EventField> m_fields;
};

// Receiving protocol: mutable lvalue sink invoked as sink(const EventView&) -> exact bool.
template<class S>
concept EventSink =
    std::is_class_v<S> && !std::is_const_v<S> && !std::is_volatile_v<S> &&
    requires(S& sink, const EventView& event) {
        { sink(event) } -> std::same_as<bool>;
    };

namespace detail {

// Per-thread reentrancy guard tracking active sink instances on the current call stack.
inline std::vector<const void*>& activeSinkStack() noexcept
{
    thread_local std::vector<const void*> stack;
    return stack;
}

inline bool isSinkActiveOnCurrentThread(const void* sinkAddr) noexcept
{
    const auto& stack = activeSinkStack();
    for (const void* p : stack) {
        if (p == sinkAddr) {
            return true;
        }
    }
    return false;
}

} // namespace detail

// Per-emitter dispatcher isolating reentrancy, exceptions, saturated drop counts, and safe close.
template<EventSink Sink>
class EventDispatcher
{
public:
    explicit EventDispatcher(Sink& sink) noexcept
        : m_sink(&sink)
    {
    }

    EventDispatcher(Sink&&) = delete;
    EventDispatcher(const EventDispatcher&) = delete;
    EventDispatcher& operator=(const EventDispatcher&) = delete;
    EventDispatcher(EventDispatcher&&) = delete;
    EventDispatcher& operator=(EventDispatcher&&) = delete;

    ~EventDispatcher() noexcept
    {
        close();
    }

    // Emits an event outside locks. Reentrancy, closed state, rejection, or thrown exception
    // each increments the saturated drop counter AT MOST ONCE per suppressed event (M06, X08).
    bool emit(
        std::string_view category,
        std::span<const EventField> fields,
        std::optional<std::uint64_t> correlationId = std::nullopt) noexcept
    {
        const void* sinkAddr = static_cast<const void*>(m_sink);
        std::uint64_t seq = 0;

        {
            std::scoped_lock lock{m_mutex};
            if (m_closed ||
                m_sequenceExhausted ||
                detail::isSinkActiveOnCurrentThread(sinkAddr) ||
                detail::isSinkActiveOnCurrentThread(this)) {
                saturateIncrementDropLocked();
                return false;
            }
            seq = m_nextSequence;
            if (m_nextSequence == std::numeric_limits<std::uint64_t>::max()) {
                m_sequenceExhausted = true;
            } else {
                ++m_nextSequence;
            }
            ++m_inFlight;
        }

        // Track both sink instance AND dispatcher instance on the thread call stack.
        auto& stack = detail::activeSinkStack();
        const std::size_t markSize = stack.size();
        bool pushed = false;
        try {
            stack.push_back(sinkAddr);
            stack.push_back(this);
            pushed = true;
        } catch (...) {
            stack.resize(markSize);
            std::scoped_lock lock{m_mutex};
            --m_inFlight;
            saturateIncrementDropLocked();
            if (m_inFlight == 0 && m_closed) {
                m_cv.notify_all();
            }
            return false;
        }

        bool accepted = false;
        try {
            const EventView view{category, seq, correlationId, fields};
            accepted = (*m_sink)(view);
        } catch (...) {
            accepted = false;
        }

        if (pushed) {
            stack.resize(markSize);
        }

        {
            std::scoped_lock lock{m_mutex};
            if (!accepted) {
                saturateIncrementDropLocked();
            }
            --m_inFlight;
            if (m_inFlight == 0 && m_closed) {
                m_cv.notify_all();
            }
        }
        return accepted;
    }

    // Stops accepting new notifications. If called from inside a callback on this dispatcher/sink,
    // closes admission immediately without self-deadlock; external callers wait for in-flight exit.
    void close() noexcept
    {
        const bool inOwnCallback =
            detail::isSinkActiveOnCurrentThread(this) ||
            detail::isSinkActiveOnCurrentThread(static_cast<const void*>(m_sink));

        std::unique_lock lock{m_mutex};
        m_closed = true;
        if (inOwnCallback) {
            return;
        }
        m_cv.wait(lock, [this] { return m_inFlight == 0; });
    }

    [[nodiscard]] bool isClosed() const noexcept
    {
        std::scoped_lock lock{m_mutex};
        return m_closed;
    }

    [[nodiscard]] std::uint64_t droppedCount() const noexcept
    {
        std::scoped_lock lock{m_mutex};
        return m_dropped;
    }

    [[nodiscard]] std::uint64_t nextSequence() const noexcept
    {
        std::scoped_lock lock{m_mutex};
        return m_nextSequence;
    }

private:
    void saturateIncrementDropLocked() noexcept
    {
        if (m_dropped < std::numeric_limits<std::uint64_t>::max()) {
            ++m_dropped;
        }
    }

    Sink* m_sink = nullptr;
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_closed = false;
    bool m_sequenceExhausted = false;
    std::uint64_t m_nextSequence = 1;
    std::uint64_t m_dropped = 0;
    std::size_t m_inFlight = 0;
};

} // namespace TianShu::Diagnostics

#endif
