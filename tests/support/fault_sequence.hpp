#ifndef TIANSHU_TESTS_SUPPORT_FAULT_SEQUENCE_HPP
#define TIANSHU_TESTS_SUPPORT_FAULT_SEQUENCE_HPP

#include <cstddef>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace TianShu::TestSupport {

// Deterministic event and fault-injection sequence recorder for H00 and cross-component tests.
class FaultSequence
{
public:
    void record(std::string_view event)
    {
        std::scoped_lock lock{m_mutex};
        m_events.emplace_back(event);
    }

    [[nodiscard]] std::vector<std::string> snapshot() const
    {
        std::scoped_lock lock{m_mutex};
        return m_events;
    }

    [[nodiscard]] std::size_t count(std::string_view event) const
    {
        std::scoped_lock lock{m_mutex};
        std::size_t hits = 0;
        for (const auto& entry : m_events) {
            if (entry == event) {
                ++hits;
            }
        }
        return hits;
    }

    void clear()
    {
        std::scoped_lock lock{m_mutex};
        m_events.clear();
    }

private:
    mutable std::mutex m_mutex;
    std::vector<std::string> m_events;
};

// Deterministic step-based fault injector (1-based failAt triggers on the N-th call).
class StepFaultInjector
{
public:
    explicit StepFaultInjector(std::size_t failAt = 0) noexcept
        : m_failAt(failAt)
    {
    }

    void reset(std::size_t failAt) noexcept
    {
        m_failAt = failAt;
        m_calls = 0;
    }

    [[nodiscard]] bool shouldFail() noexcept
    {
        ++m_calls;
        return m_failAt != 0 && m_calls == m_failAt;
    }

    [[nodiscard]] std::size_t calls() const noexcept
    {
        return m_calls;
    }

private:
    std::size_t m_failAt = 0;
    std::size_t m_calls = 0;
};

} // namespace TianShu::TestSupport

#endif
