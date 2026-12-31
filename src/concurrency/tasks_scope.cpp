#include <tianshu/tasks/scope.hpp>

#include <array>
#include <atomic>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <utility>
#include <vector>

namespace TianShu::Tasks {

namespace detail {

namespace {

struct ActiveScopeStack
{
    static constexpr std::size_t kCapacity = 128;
    std::array<const void*, kCapacity> items{};
    std::size_t size = 0;

    void push(const void* ctrl) noexcept
    {
        if (size < kCapacity) {
            items[size++] = ctrl;
        }
    }

    void pop(const void* ctrl) noexcept
    {
        for (std::size_t i = size; i > 0; --i) {
            if (items[i - 1] == ctrl) {
                for (std::size_t j = i; j < size; ++j) {
                    items[j - 1] = items[j];
                }
                --size;
                return;
            }
        }
    }

    [[nodiscard]] bool contains(const void* ctrl) const noexcept
    {
        for (std::size_t i = 0; i < size; ++i) {
            if (items[i] == ctrl) {
                return true;
            }
        }
        return false;
    }
};

ActiveScopeStack& activeScopeCallbackStack() noexcept
{
    thread_local ActiveScopeStack stack;
    return stack;
}

void pushActiveScope(const void* ctrl) noexcept
{
    activeScopeCallbackStack().push(ctrl);
}

void popActiveScope(const void* ctrl) noexcept
{
    activeScopeCallbackStack().pop(ctrl);
}

bool isInsideScopeCallback(const void* ctrl) noexcept
{
    return activeScopeCallbackStack().contains(ctrl);
}

} // namespace

struct ScopeControlBlock
{
    mutable std::mutex mutex;
    std::condition_variable cv;
    std::stop_source stopSource;
    ScopeState state = ScopeState::Open;
    std::size_t pendingSubmissions = 0;
    std::size_t inFlightJobs = 0;
    std::size_t inFlightStopNotifications = 0;
    std::size_t trackedRegistrations = 0;

    bool isDrainedLocked() const noexcept
    {
        return state != ScopeState::Open &&
               pendingSubmissions == 0 &&
               inFlightJobs == 0 &&
               inFlightStopNotifications == 0 &&
               trackedRegistrations == 0;
    }

    void updateDrainedAndNotifyLocked() noexcept
    {
        if (isDrainedLocked()) {
            state = ScopeState::Drained;
            cv.notify_all();
        }
    }

    DrainResult waitDrainedImpl(
        std::optional<std::chrono::steady_clock::time_point> deadline) noexcept
    {
        if (isInsideScopeCallback(this)) {
            std::scoped_lock lock{mutex};
            return DrainResult{
                DrainStatus::SelfWaitRejected,
                pendingSubmissions,
                inFlightJobs,
                inFlightStopNotifications,
                trackedRegistrations};
        }

        std::unique_lock lock{mutex};
        auto pred = [this] { return state == ScopeState::Drained; };
        if (pred()) {
            return DrainResult{DrainStatus::Drained, 0, 0, 0, 0};
        }

        if (!deadline.has_value()) {
            cv.wait(lock, pred);
            return DrainResult{DrainStatus::Drained, 0, 0, 0, 0};
        }

        // Always re-check drained predicate first; use absolute deadline without drifting!
        while (!pred()) {
            const auto now = std::chrono::steady_clock::now();
            if (remaining_until(now, *deadline) == std::chrono::steady_clock::duration::zero()) {
                return DrainResult{
                    DrainStatus::TimedOut,
                    pendingSubmissions,
                    inFlightJobs,
                    inFlightStopNotifications,
                    trackedRegistrations};
            }
            (void)cv.wait_until(lock, *deadline, pred);
        }
        return DrainResult{DrainStatus::Drained, 0, 0, 0, 0};
    }
};

} // namespace detail

struct TrackedStopRegistration::Impl
{
    struct CallbackWrapper
    {
        std::shared_ptr<detail::ScopeControlBlock> control;
        std::shared_ptr<std::move_only_function<void() noexcept>> fn;

        void operator()() const noexcept
        {
            detail::pushActiveScope(control.get());
            if (fn && *fn) {
                (*fn)();
            }
            detail::popActiveScope(control.get());
        }
    };

    std::shared_ptr<detail::ScopeControlBlock> control;
    std::shared_ptr<std::move_only_function<void() noexcept>> userFn;
    std::mutex mutex;
    std::optional<std::stop_callback<CallbackWrapper>> reg;
    bool released = false;

    void releaseTrack() noexcept
    {
        bool shouldDec = false;
        std::optional<std::stop_callback<CallbackWrapper>> toDestroy;
        {
            std::scoped_lock lock{mutex};
            if (released) {
                return;
            }
            released = true;
            shouldDec = true;
            // Destroy stop_callback OUTSIDE mutex if possible (cannot hold reg mutex during cross-thread wait).
        }
        // Reset stop_callback outside control->mutex so cross-thread deregister waits cleanly for in-flight callback!
        reg.reset();
        userFn.reset();
        if (shouldDec && control) {
            std::scoped_lock lock{control->mutex};
            if (control->trackedRegistrations > 0) {
                --control->trackedRegistrations;
            }
            control->updateDrainedAndNotifyLocked();
        }
        (void)toDestroy;
    }

    ~Impl() noexcept
    {
        releaseTrack();
    }
};

TrackedStopRegistration::TrackedStopRegistration(std::shared_ptr<Impl> impl) noexcept
    : m_impl(std::move(impl))
{
}

TrackedStopRegistration::TrackedStopRegistration(TrackedStopRegistration&& other) noexcept
    : m_impl(std::move(other.m_impl))
{
}

TrackedStopRegistration::~TrackedStopRegistration() noexcept
{
    unregister();
}

bool TrackedStopRegistration::active() const noexcept
{
    if (!m_impl) {
        return false;
    }
    std::scoped_lock lock{m_impl->mutex};
    return !m_impl->released;
}

void TrackedStopRegistration::unregister() noexcept
{
    if (m_impl) {
        auto keep = std::move(m_impl);
        keep->releaseTrack();
    }
}

ScopeWaitHandle::ScopeWaitHandle(std::shared_ptr<detail::ScopeControlBlock> control) noexcept
    : m_control(std::move(control))
{
}

DrainResult ScopeWaitHandle::waitDrained(
    std::optional<std::chrono::steady_clock::time_point> deadline) const noexcept
{
    if (!m_control) {
        return DrainResult{DrainStatus::Drained, 0, 0, 0, 0};
    }
    return m_control->waitDrainedImpl(deadline);
}

ScopeState ScopeWaitHandle::state() const noexcept
{
    if (!m_control) {
        return ScopeState::Drained;
    }
    std::scoped_lock lock{m_control->mutex};
    return m_control->state;
}

Scope::Scope()
    : m_control(std::make_shared<detail::ScopeControlBlock>())
{
}

Scope::Scope(Scope&& other) noexcept
    : m_control(std::move(other.m_control))
{
}

Scope::~Scope() noexcept
{
    // Last external Scope owner requests close without blocking on itself or waiting indefinitely (X11).
    if (m_control) {
        requestClose();
    }
}

std::stop_token Scope::stopToken() const noexcept
{
    return m_control ? m_control->stopSource.get_token() : std::stop_token{};
}

ScopeWaitHandle Scope::waitHandle() const noexcept
{
    return ScopeWaitHandle{m_control};
}

ScopeState Scope::state() const noexcept
{
    if (!m_control) {
        return ScopeState::Drained;
    }
    std::scoped_lock lock{m_control->mutex};
    return m_control->state;
}

std::move_only_function<void() noexcept> Scope::makeExitConfirmation()
{
    if (!m_control) {
        return nullptr;
    }
    auto ctrl = m_control;
    // Ensures exit confirmation executes AT MOST ONCE (idempotent guard).
    auto confirmed = std::make_shared<std::atomic<bool>>(false);
    return [ctrl = std::move(ctrl), confirmed = std::move(confirmed)]() noexcept {
        if (confirmed->exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        std::scoped_lock lock{ctrl->mutex};
        if (ctrl->inFlightJobs > 0) {
            --ctrl->inFlightJobs;
        }
        ctrl->updateDrainedAndNotifyLocked();
    };
}

bool Scope::tryBeginPendingSubmit() noexcept
{
    if (!m_control) {
        return false;
    }
    std::scoped_lock lock{m_control->mutex};
    if (m_control->state != ScopeState::Open) {
        return false;
    }
    // Atomically register BOTH pendingSubmissions and inFlightJobs so there is never a false-zero drain gap!
    ++m_control->pendingSubmissions;
    ++m_control->inFlightJobs;
    return true;
}

void Scope::endPendingSubmit(bool accepted) noexcept
{
    if (!m_control) {
        return;
    }
    std::scoped_lock lock{m_control->mutex};
    if (m_control->pendingSubmissions > 0) {
        --m_control->pendingSubmissions;
    }
    if (!accepted && m_control->inFlightJobs > 0) {
        --m_control->inFlightJobs;
    }
    m_control->updateDrainedAndNotifyLocked();
}

std::expected<TrackedStopRegistration, SubmitError> Scope::registerStopCallback(
    std::move_only_function<void() noexcept> callback) noexcept
{
    if (!m_control) {
        return std::unexpected(SubmitError{SubmitErrc::Closed});
    }

    std::shared_ptr<TrackedStopRegistration::Impl> impl;
    try {
        impl = std::make_shared<TrackedStopRegistration::Impl>();
        impl->control = m_control;
        impl->userFn = std::make_shared<std::move_only_function<void() noexcept>>(std::move(callback));
    } catch (...) {
        return std::unexpected(SubmitError{SubmitErrc::PreparationFailed});
    }

    // Reserve trackedRegistrations BEFORE constructing stop_callback outside lock (X12).
    {
        std::scoped_lock lock{m_control->mutex};
        if (m_control->state != ScopeState::Open) {
            return std::unexpected(SubmitError{SubmitErrc::Closed});
        }
        ++m_control->trackedRegistrations;
    }

    // Construct std::stop_callback OUTSIDE control->mutex (may run synchronously if stop already requested).
    impl->reg.emplace(
        m_control->stopSource.get_token(),
        TrackedStopRegistration::Impl::CallbackWrapper{m_control, impl->userFn});
    return TrackedStopRegistration{std::move(impl)};
}

void Scope::requestClose() noexcept
{
    if (!m_control) {
        return;
    }
    bool firstClose = false;
    {
        std::scoped_lock lock{m_control->mutex};
        if (m_control->state == ScopeState::Open) {
            m_control->state = ScopeState::Closing;
            ++m_control->inFlightStopNotifications;
            firstClose = true;
        }
    }
    if (!firstClose) {
        // Repeated calls never re-dispatch or block waiting on the first notification (X11).
        return;
    }

    // Invoke request_stop() outside lock; track scope on current thread to reject self-wait inside callbacks!
    detail::pushActiveScope(m_control.get());
    (void)m_control->stopSource.request_stop();
    detail::popActiveScope(m_control.get());

    {
        std::scoped_lock lock{m_control->mutex};
        if (m_control->inFlightStopNotifications > 0) {
            --m_control->inFlightStopNotifications;
        }
        m_control->updateDrainedAndNotifyLocked();
    }
}

DrainResult Scope::waitDrained(
    std::optional<std::chrono::steady_clock::time_point> deadline) const noexcept
{
    if (!m_control) {
        return DrainResult{DrainStatus::Drained, 0, 0, 0, 0};
    }
    return m_control->waitDrainedImpl(deadline);
}

} // namespace TianShu::Tasks
