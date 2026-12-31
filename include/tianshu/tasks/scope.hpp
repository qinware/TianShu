#ifndef TIANSHU_TASKS_SCOPE_HPP
#define TIANSHU_TASKS_SCOPE_HPP

#include <tianshu/tasks/contract.hpp>

#include <chrono>
#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <utility>

namespace TianShu::Tasks {

namespace detail {
struct ScopeControlBlock;
} // namespace detail

enum class ScopeState
{
    Open,
    Closing,
    Drained
};

enum class DrainStatus
{
    Drained,
    TimedOut,
    SelfWaitRejected
};

struct DrainResult
{
    DrainStatus status = DrainStatus::Drained;
    std::size_t pendingSubmissions = 0;
    std::size_t inFlightJobs = 0;
    std::size_t inFlightStopNotifications = 0;
    std::size_t trackedRegistrations = 0;
};

// Tracked stop callback registration counted in Scope drain until callback exits & deregisters (X12).
class TrackedStopRegistration
{
public:
    TrackedStopRegistration(const TrackedStopRegistration&) = delete;
    TrackedStopRegistration& operator=(const TrackedStopRegistration&) = delete;
    TrackedStopRegistration(TrackedStopRegistration&& other) noexcept;
    TrackedStopRegistration& operator=(TrackedStopRegistration&&) = delete;
    ~TrackedStopRegistration() noexcept;

    [[nodiscard]] bool active() const noexcept;
    void unregister() noexcept;

private:
    friend class Scope;
    struct Impl;
    explicit TrackedStopRegistration(std::shared_ptr<Impl> impl) noexcept;

    std::shared_ptr<Impl> m_impl;
};

// Independent wait handle allowing callers to observe drain even after closing or moving Scope.
class ScopeWaitHandle
{
public:
    ScopeWaitHandle(const ScopeWaitHandle&) noexcept = default;
    ScopeWaitHandle& operator=(const ScopeWaitHandle&) noexcept = default;
    ScopeWaitHandle(ScopeWaitHandle&&) noexcept = default;
    ScopeWaitHandle& operator=(ScopeWaitHandle&&) noexcept = default;
    ~ScopeWaitHandle() noexcept = default;

    [[nodiscard]] DrainResult waitDrained(
        std::optional<std::chrono::steady_clock::time_point> deadline = std::nullopt) const noexcept;

    [[nodiscard]] ScopeState state() const noexcept;

private:
    friend class Scope;
    explicit ScopeWaitHandle(std::shared_ptr<detail::ScopeControlBlock> control) noexcept;

    std::shared_ptr<detail::ScopeControlBlock> m_control;
};

class Scope
{
public:
    Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    Scope(Scope&& other) noexcept;
    Scope& operator=(Scope&&) = delete;
    ~Scope() noexcept;

    [[nodiscard]] std::stop_token stopToken() const noexcept;
    [[nodiscard]] ScopeWaitHandle waitHandle() const noexcept;
    [[nodiscard]] ScopeState state() const noexcept;

    // Submits ONLY to TrackedExecutor (never silently falls back to untracked Executor::submit! M05).
    template<class E, class J>
        requires TrackedExecutor<E, J>
    [[nodiscard]] std::expected<void, SubmitError> submit(
        E& executor,
        J& job,
        std::optional<std::chrono::steady_clock::time_point> deadline = std::nullopt) noexcept
    {
        std::move_only_function<void() noexcept> exitConfirm;
        try {
            exitConfirm = makeExitConfirmation();
        } catch (...) {
            return std::unexpected(SubmitError{SubmitErrc::PreparationFailed});
        }
        if (!exitConfirm) {
            return std::unexpected(SubmitError{SubmitErrc::PreparationFailed});
        }

        if (!tryBeginPendingSubmit()) {
            return std::unexpected(SubmitError{SubmitErrc::Closed});
        }

        const auto token = stopToken();
        const auto res = executor.submitTracked(job, token, deadline, exitConfirm);
        endPendingSubmit(res.has_value());
        return res;
    }

    // Explicitly rejects executors that lack submitTracked (M05).
    template<class E, class J>
        requires (Executor<E, J> && !TrackedExecutor<E, J>)
    [[nodiscard]] std::expected<void, SubmitError> submit(
        E&, J&, std::optional<std::chrono::steady_clock::time_point> = std::nullopt) noexcept
    {
        return std::unexpected(SubmitError{SubmitErrc::Unsupported});
    }

    // Registers a tracked stop callback counted in drain (rejects after close; covers synchronous invocation; X12).
    [[nodiscard]] std::expected<TrackedStopRegistration, SubmitError> registerStopCallback(
        std::move_only_function<void() noexcept> callback) noexcept;

    // Atomically stops admission, records in-flight stop notification, and invokes request_stop() outside lock (X11).
    void requestClose() noexcept;

    // Pure observer: waits for drain or deadline timeout without triggering stop notifications or self-waiting (X11).
    [[nodiscard]] DrainResult waitDrained(
        std::optional<std::chrono::steady_clock::time_point> deadline = std::nullopt) const noexcept;

private:
    [[nodiscard]] std::move_only_function<void() noexcept> makeExitConfirmation();
    [[nodiscard]] bool tryBeginPendingSubmit() noexcept;
    void endPendingSubmit(bool accepted) noexcept;

    std::shared_ptr<detail::ScopeControlBlock> m_control;
};

} // namespace TianShu::Tasks

#endif
