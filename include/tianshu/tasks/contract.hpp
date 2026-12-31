#ifndef TIANSHU_TASKS_CONTRACT_HPP
#define TIANSHU_TASKS_CONTRACT_HPP

#include <chrono>
#include <concepts>
#include <condition_variable>
#include <cstddef>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <type_traits>
#include <utility>

namespace TianShu::Tasks {

enum class SubmitErrc
{
    Closed,
    Full,
    PreparationFailed,
    Unsupported,
    InvalidState
};

struct SubmitError
{
    SubmitErrc code;

    [[nodiscard]] constexpr bool operator==(const SubmitError&) const noexcept = default;
};

// Closed set of terminal task outcomes after acceptance.
enum class TaskStatus
{
    Succeeded,
    Failed,
    Cancelled
};

namespace detail {

template<class T>
concept UnqualifiedClass = std::is_class_v<T> && !std::is_const_v<T> && !std::is_volatile_v<T>;

} // namespace detail

// Host executor handoff concept:
// - submit(job, token, deadline) takes J& so rejection preserves job & captured inputs!
// - job requires only nothrow move-construct & destruct (NO copy, default-ctor, or move-assign!).
// - run/cancel/fail are noexcept terminal entries (exactly one invoked after acceptance).
template<class E, class J>
concept Executor =
    detail::UnqualifiedClass<E> &&
    detail::UnqualifiedClass<J> &&
    std::is_nothrow_move_constructible_v<J> &&
    std::is_nothrow_destructible_v<J> &&
    requires(
        E& executor,
        J& job,
        std::stop_token token,
        std::optional<std::chrono::steady_clock::time_point> deadline) {
        { executor.submit(
            job,
            std::stop_token{token},
            std::optional<std::chrono::steady_clock::time_point>{deadline}) }
            noexcept -> std::same_as<std::expected<void, SubmitError>>;
        { job.run() } noexcept -> std::same_as<void>;
        { job.cancel() } noexcept -> std::same_as<void>;
        { job.fail() } noexcept -> std::same_as<void>;
    };

// Extended executor concept explicitly required by Tasks.Scope for independent exit confirmation.
template<class E, class J>
concept TrackedExecutor =
    Executor<E, J> &&
    requires(
        E& executor,
        J& job,
        std::stop_token token,
        std::optional<std::chrono::steady_clock::time_point> deadline,
        std::move_only_function<void() noexcept>& exitConfirm) {
        { executor.submitTracked(
            job,
            std::stop_token{token},
            std::optional<std::chrono::steady_clock::time_point>{deadline},
            exitConfirm) }
            noexcept -> std::same_as<std::expected<void, SubmitError>>;
    };

// Checked remaining duration calculation against a monotonic clock deadline (zero overflow / wrap).
[[nodiscard]] std::chrono::steady_clock::duration remaining_until(
    std::chrono::steady_clock::time_point now,
    std::chrono::steady_clock::time_point deadline) noexcept;

enum class ClaimError
{
    NotReady,
    NoValueTerminal,
    AlreadyClaimed,
    Abandoned
};

// Single-claim asynchronous result handoff channel separating publication, claim, and abandonment.
// Value destruction always happens outside internal locks.
template<class T>
    requires std::is_nothrow_move_constructible_v<T> && std::is_nothrow_destructible_v<T>
class ResultChannel
{
    struct Shared
    {
        mutable std::mutex mutex;
        std::condition_variable cv;
        std::optional<TaskStatus> status;
        std::optional<T> value;
        bool claimed = false;
        bool abandoned = false;
    };

public:
    class Publisher
    {
    public:
        Publisher(const Publisher&) = delete;
        Publisher& operator=(const Publisher&) = delete;
        Publisher(Publisher&&) noexcept = default;
        Publisher& operator=(Publisher&&) = delete;
        ~Publisher() noexcept = default;

        // Publishes Succeeded + value; if consumer already abandoned, destroys value outside lock!
        void publishValue(T&& value) noexcept
        {
            std::optional<T> dropOutsideLock;
            if (!m_shared) {
                return;
            }
            {
                std::scoped_lock lock{m_shared->mutex};
                if (m_shared->status.has_value()) {
                    return;
                }
                m_shared->status = TaskStatus::Succeeded;
                if (m_shared->abandoned) {
                    dropOutsideLock.emplace(std::move(value));
                } else {
                    m_shared->value.emplace(std::move(value));
                }
                m_shared->cv.notify_all();
            }
        }

        // Publishes Failed or Cancelled terminal status (no value).
        void publishTerminal(TaskStatus status) noexcept
        {
            if (!m_shared) {
                return;
            }
            std::scoped_lock lock{m_shared->mutex};
            if (m_shared->status.has_value()) {
                return;
            }
            m_shared->status = status;
            m_shared->cv.notify_all();
        }

    private:
        friend class ResultChannel;
        explicit Publisher(std::shared_ptr<Shared> shared) noexcept
            : m_shared(std::move(shared))
        {
        }
        std::shared_ptr<Shared> m_shared;
    };

    class Claim
    {
    public:
        Claim(const Claim&) = delete;
        Claim& operator=(const Claim&) = delete;
        Claim(Claim&& other) noexcept
            : m_shared(std::move(other.m_shared))
        {
        }
        Claim& operator=(Claim&&) = delete;

        ~Claim() noexcept
        {
            abandon();
        }

        [[nodiscard]] bool valid() const noexcept { return m_shared != nullptr; }

        void abandon() noexcept
        {
            if (!m_shared) {
                return;
            }
            std::optional<T> dropOutsideLock;
            {
                std::scoped_lock lock{m_shared->mutex};
                m_shared->abandoned = true;
                if (m_shared->value.has_value()) {
                    dropOutsideLock.emplace(std::move(*m_shared->value));
                    m_shared->value.reset();
                }
            }
            m_shared.reset();
        }

        [[nodiscard]] std::optional<TaskStatus> status() const noexcept
        {
            if (!m_shared) {
                return std::nullopt;
            }
            std::scoped_lock lock{m_shared->mutex};
            return m_shared->status;
        }

        [[nodiscard]] std::optional<TaskStatus> waitStatus(
            std::optional<std::chrono::steady_clock::time_point> deadline = std::nullopt) const noexcept
        {
            if (!m_shared) {
                return std::nullopt;
            }
            std::unique_lock lock{m_shared->mutex};
            auto pred = [this] { return m_shared->status.has_value(); };
            if (!pred()) {
                if (!deadline.has_value()) {
                    m_shared->cv.wait(lock, pred);
                } else {
                    (void)m_shared->cv.wait_until(lock, *deadline, pred);
                }
            }
            return m_shared->status;
        }

        [[nodiscard]] std::expected<T, ClaimError> take() noexcept
        {
            if (!m_shared) {
                return std::unexpected(ClaimError::Abandoned);
            }
            std::scoped_lock lock{m_shared->mutex};
            if (m_shared->abandoned) {
                return std::unexpected(ClaimError::Abandoned);
            }
            if (m_shared->claimed) {
                return std::unexpected(ClaimError::AlreadyClaimed);
            }
            if (!m_shared->status.has_value()) {
                return std::unexpected(ClaimError::NotReady);
            }
            if (!m_shared->value.has_value()) {
                return std::unexpected(ClaimError::NoValueTerminal);
            }
            m_shared->claimed = true;
            T out{std::move(*m_shared->value)};
            m_shared->value.reset();
            return out;
        }

    private:
        friend class ResultChannel;
        explicit Claim(std::shared_ptr<Shared> shared) noexcept
            : m_shared(std::move(shared))
        {
        }
        std::shared_ptr<Shared> m_shared;
    };

    [[nodiscard]] static std::pair<Publisher, Claim> create()
    {
        auto shared = std::make_shared<Shared>();
        return {Publisher{shared}, Claim{shared}};
    }
};

} // namespace TianShu::Tasks

#endif
