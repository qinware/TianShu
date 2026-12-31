#ifndef TIANSHU_RESOURCES_LEASE_HPP
#define TIANSHU_RESOURCES_LEASE_HPP

#include <chrono>
#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <optional>

namespace TianShu::Resources {

namespace detail {
struct LeaseControl;
} // namespace detail

enum class LeaseState
{
    Open,
    Closing,
    Cleaning,
    Closed
};

enum class LeaseError
{
    Closed,
    CountOverflow,
    AllocationFailed,
    InvalidState
};

enum class LeaseWaitStatus
{
    Closed,
    TimedOut,
    SelfWaitRejected
};

struct LeaseWaitResult
{
    LeaseWaitStatus status = LeaseWaitStatus::Closed;
    std::size_t activeLeases = 0;
    bool cleaningPending = false;
};

// Move-construct-only active usage guard (no copy, no move-assign; M07).
class Lease
{
public:
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    Lease(Lease&& other) noexcept;
    Lease& operator=(Lease&&) = delete;
    ~Lease() noexcept;

    [[nodiscard]] bool valid() const noexcept { return m_control != nullptr; }

private:
    friend class LeaseSource;
    Lease(std::shared_ptr<detail::LeaseControl> control, std::uint64_t leaseId) noexcept;

    std::shared_ptr<detail::LeaseControl> m_control;
    std::uint64_t m_leaseId = 0;
};

// Admission and shutdown coordinator. Cleanup runs once outside lock after admission closes and active count hits 0.
class LeaseSource
{
public:
    // Cleanup handler returns true if cleanup finished synchronously; false if handed off / requires deferred completion.
    using CleanupCallback = std::move_only_function<bool() noexcept>;

    explicit LeaseSource(CleanupCallback cleanup = nullptr);

    LeaseSource(const LeaseSource&) = delete;
    LeaseSource& operator=(const LeaseSource&) = delete;
    LeaseSource(LeaseSource&& other) noexcept;
    LeaseSource& operator=(LeaseSource&&) = delete;
    ~LeaseSource() noexcept;

    [[nodiscard]] std::expected<Lease, LeaseError> tryAcquire() noexcept;

    // Transitions Open -> Closing atomically; triggers cleanup immediately outside lock if active == 0.
    void beginClose() noexcept;

    // Called by designated executor/takeover holder once deferred/retried cleanup completes (X14).
    void completeDeferredCleanup() noexcept;

    // Waits until Closed or deadline expires; rejects self-wait from inside a held Lease or cleanup callback.
    [[nodiscard]] LeaseWaitResult waitClosed(
        std::optional<std::chrono::steady_clock::time_point> deadline = std::nullopt) const noexcept;

    [[nodiscard]] LeaseState state() const noexcept;
    [[nodiscard]] std::size_t activeCount() const noexcept;

private:
    std::shared_ptr<detail::LeaseControl> m_control;
};

} // namespace TianShu::Resources

#endif
