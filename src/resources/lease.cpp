#include <tianshu/resources/lease.hpp>

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstdint>
#include <limits>
#include <mutex>
#include <utility>
#include <vector>

namespace TianShu::Resources {

namespace detail {

namespace {

struct ThreadLeaseEntry
{
    const void* control = nullptr;
    std::uint64_t leaseId = 0; // 0 marks active cleanup callback on this thread
};

struct ThreadLeaseStack
{
    static constexpr std::size_t kCapacity = 128;
    std::array<ThreadLeaseEntry, kCapacity> items{};
    std::size_t size = 0;

    void push(ThreadLeaseEntry e) noexcept
    {
        if (size < kCapacity) {
            items[size++] = e;
        }
    }

    void eraseAt(std::size_t idx) noexcept
    {
        for (std::size_t i = idx + 1; i < size; ++i) {
            items[i - 1] = items[i];
        }
        --size;
    }
};

ThreadLeaseStack& threadLeaseStack() noexcept
{
    thread_local ThreadLeaseStack stack;
    return stack;
}

void trackPush(const void* ctrl, std::uint64_t leaseId) noexcept
{
    threadLeaseStack().push({ctrl, leaseId});
}

void trackPop(const void* ctrl, std::uint64_t leaseId) noexcept
{
    auto& st = threadLeaseStack();
    for (std::size_t i = st.size; i > 0; --i) {
        if (st.items[i - 1].control == ctrl && st.items[i - 1].leaseId == leaseId) {
            st.eraseAt(i - 1);
            return;
        }
    }
}

} // namespace

struct LeaseControl
{
    mutable std::mutex mutex;
    std::condition_variable cv;
    LeaseState state = LeaseState::Open;
    std::size_t active = 0;
    std::uint64_t nextLeaseId = 1;
    std::vector<std::uint64_t> liveLeaseIds;
    LeaseSource::CleanupCallback cleanup;

    explicit LeaseControl(LeaseSource::CleanupCallback cb) noexcept
        : cleanup(std::move(cb))
    {
    }

    bool isHeldOrCleaningOnCurrentThreadLocked() const noexcept
    {
        auto& st = threadLeaseStack();
        bool found = false;
        // Prune any entries whose Lease was transferred to another thread and already released!
        for (std::size_t i = st.size; i > 0; --i) {
            const auto& entry = st.items[i - 1];
            if (entry.control != this) {
                continue;
            }
            if (entry.leaseId == 0) {
                found = true; // currently executing cleanup callback on this thread
                continue;
            }
            const bool stillLive = std::ranges::find(liveLeaseIds, entry.leaseId) != liveLeaseIds.end();
            if (stillLive) {
                found = true;
            } else {
                st.eraseAt(i - 1);
            }
        }
        return found;
    }

    void runCleanupOutsideLock(const std::shared_ptr<LeaseControl>& self) noexcept
    {
        LeaseSource::CleanupCallback cb;
        {
            std::scoped_lock lock{mutex};
            cb = std::move(cleanup);
        }

        bool finished = true;
        if (cb) {
            trackPush(this, 0);
            finished = cb();
            trackPop(this, 0);
        }

        if (finished) {
            std::scoped_lock lock{mutex};
            state = LeaseState::Closed;
            cv.notify_all();
        }
        (void)self;
    }
};

} // namespace detail

Lease::Lease(std::shared_ptr<detail::LeaseControl> control, std::uint64_t leaseId) noexcept
    : m_control(std::move(control))
    , m_leaseId(leaseId)
{
    if (m_control && m_leaseId != 0) {
        detail::trackPush(m_control.get(), m_leaseId);
    }
}

Lease::Lease(Lease&& other) noexcept
    : m_control(std::move(other.m_control))
    , m_leaseId(other.m_leaseId)
{
    other.m_leaseId = 0;
}

Lease::~Lease() noexcept
{
    if (!m_control) {
        return;
    }
    const std::uint64_t id = m_leaseId;
    m_leaseId = 0;
    detail::trackPop(m_control.get(), id);

    bool triggerCleanup = false;
    {
        std::scoped_lock lock{m_control->mutex};
        auto it = std::ranges::find(m_control->liveLeaseIds, id);
        if (it != m_control->liveLeaseIds.end()) {
            m_control->liveLeaseIds.erase(it);
        }
        if (m_control->active > 0) {
            --m_control->active;
        }
        if (m_control->state == LeaseState::Closing && m_control->active == 0) {
            m_control->state = LeaseState::Cleaning;
            triggerCleanup = true;
        }
    }
    if (triggerCleanup) {
        auto keep = std::move(m_control);
        keep->runCleanupOutsideLock(keep);
    } else {
        m_control.reset();
    }
}

LeaseSource::LeaseSource(CleanupCallback cleanup)
    : m_control(std::make_shared<detail::LeaseControl>(std::move(cleanup)))
{
}

LeaseSource::LeaseSource(LeaseSource&& other) noexcept
    : m_control(std::move(other.m_control))
{
}

LeaseSource::~LeaseSource() noexcept
{
    if (m_control) {
        beginClose();
    }
}

std::expected<Lease, LeaseError> LeaseSource::tryAcquire() noexcept
{
    if (!m_control) {
        return std::unexpected(LeaseError::Closed);
    }
    std::uint64_t id = 0;
    {
        std::scoped_lock lock{m_control->mutex};
        if (m_control->state != LeaseState::Open) {
            return std::unexpected(LeaseError::Closed);
        }
        if (m_control->active == std::numeric_limits<std::size_t>::max()) {
            return std::unexpected(LeaseError::CountOverflow);
        }
        id = m_control->nextLeaseId++;
        try {
            m_control->liveLeaseIds.push_back(id);
        } catch (...) {
            return std::unexpected(LeaseError::AllocationFailed);
        }
        ++m_control->active;
    }
    return Lease{m_control, id};
}

void LeaseSource::beginClose() noexcept
{
    if (!m_control) {
        return;
    }
    bool triggerCleanup = false;
    {
        std::scoped_lock lock{m_control->mutex};
        if (m_control->state == LeaseState::Open) {
            if (m_control->active == 0) {
                m_control->state = LeaseState::Cleaning;
                triggerCleanup = true;
            } else {
                m_control->state = LeaseState::Closing;
            }
        }
    }
    if (triggerCleanup) {
        auto keep = m_control;
        keep->runCleanupOutsideLock(keep);
    }
}

void LeaseSource::completeDeferredCleanup() noexcept
{
    if (!m_control) {
        return;
    }
    std::scoped_lock lock{m_control->mutex};
    if (m_control->state == LeaseState::Cleaning) {
        m_control->state = LeaseState::Closed;
        m_control->cv.notify_all();
    }
}

LeaseWaitResult LeaseSource::waitClosed(
    std::optional<std::chrono::steady_clock::time_point> deadline) const noexcept
{
    if (!m_control) {
        return LeaseWaitResult{LeaseWaitStatus::Closed, 0, false};
    }

    std::unique_lock lock{m_control->mutex};
    if (m_control->isHeldOrCleaningOnCurrentThreadLocked()) {
        return LeaseWaitResult{
            LeaseWaitStatus::SelfWaitRejected,
            m_control->active,
            m_control->state == LeaseState::Cleaning};
    }

    auto pred = [this] { return m_control->state == LeaseState::Closed; };
    if (pred()) {
        return LeaseWaitResult{LeaseWaitStatus::Closed, 0, false};
    }
    if (!deadline.has_value()) {
        m_control->cv.wait(lock, pred);
        return LeaseWaitResult{LeaseWaitStatus::Closed, 0, false};
    }
    if (m_control->cv.wait_until(lock, *deadline, pred)) {
        return LeaseWaitResult{LeaseWaitStatus::Closed, 0, false};
    }
    return LeaseWaitResult{
        LeaseWaitStatus::TimedOut,
        m_control->active,
        m_control->state == LeaseState::Cleaning};
}

LeaseState LeaseSource::state() const noexcept
{
    if (!m_control) {
        return LeaseState::Closed;
    }
    std::scoped_lock lock{m_control->mutex};
    return m_control->state;
}

std::size_t LeaseSource::activeCount() const noexcept
{
    if (!m_control) {
        return 0;
    }
    std::scoped_lock lock{m_control->mutex};
    return m_control->active;
}

} // namespace TianShu::Resources
