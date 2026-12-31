#include <tianshu/resources/hierarchy.hpp>

#include <mutex>
#include <utility>

namespace TianShu::Resources {

namespace detail {

struct HierarchyNodeState
{
    mutable std::mutex mutex;
    std::size_t limit = 0;
    std::size_t reserved = 0;
    std::size_t occupied = 0;

    explicit HierarchyNodeState(std::size_t hardLimit) noexcept
        : limit(hardLimit)
    {
    }
};

namespace {

// Acquire all locks along root->leaf path in strict top-down order (zero allocation, deadlock-free).
struct PathLockGuard
{
    const NodePath& path;

    explicit PathLockGuard(const NodePath& p) noexcept
        : path(p)
    {
        for (const auto& node : path) {
            node->mutex.lock();
        }
    }

    ~PathLockGuard() noexcept
    {
        for (std::size_t i = path.size(); i > 0; --i) {
            path[i - 1]->mutex.unlock();
        }
    }

    PathLockGuard(const PathLockGuard&) = delete;
    PathLockGuard& operator=(const PathLockGuard&) = delete;
};

} // namespace
} // namespace detail

PathCharge::PathCharge(std::shared_ptr<const detail::NodePath> path, std::size_t amount) noexcept
    : m_path(std::move(path))
    , m_remaining(amount)
{
}

PathCharge::PathCharge(PathCharge&& other) noexcept
    : m_path(std::move(other.m_path))
    , m_remaining(other.m_remaining)
{
    other.m_remaining = 0;
}

PathCharge::~PathCharge() noexcept
{
    // Dropping an unreleased charge does NOT auto-refund occupancy.
    m_path.reset();
    m_remaining = 0;
}

void PathCharge::release() noexcept
{
    if (!m_path || m_remaining == 0) {
        m_path.reset();
        m_remaining = 0;
        return;
    }
    {
        detail::PathLockGuard lock{*m_path};
        for (const auto& node : *m_path) {
            node->occupied -= m_remaining;
        }
    }
    m_remaining = 0;
    m_path.reset();
}

std::expected<void, PathBudgetError> PathCharge::releasePartial(std::size_t amount) noexcept
{
    if (amount == 0) {
        return {};
    }
    if (!m_path || m_remaining == 0) {
        return std::unexpected(PathBudgetError::InvalidTicket);
    }
    if (amount > m_remaining) {
        return std::unexpected(PathBudgetError::AmountExceedsRemaining);
    }
    {
        detail::PathLockGuard lock{*m_path};
        for (const auto& node : *m_path) {
            node->occupied -= amount;
        }
    }
    m_remaining -= amount;
    if (m_remaining == 0) {
        m_path.reset();
    }
    return {};
}

PathReservation::PathReservation(
    std::shared_ptr<const detail::NodePath> path, std::size_t amount) noexcept
    : m_path(std::move(path))
    , m_amount(amount)
{
}

PathReservation::PathReservation(PathReservation&& other) noexcept
    : m_path(std::move(other.m_path))
    , m_amount(other.m_amount)
{
    other.m_amount = 0;
}

PathReservation::~PathReservation() noexcept
{
    revoke();
}

void PathReservation::revoke() noexcept
{
    if (!m_path || m_amount == 0) {
        m_path.reset();
        m_amount = 0;
        return;
    }
    {
        detail::PathLockGuard lock{*m_path};
        for (const auto& node : *m_path) {
            node->reserved -= m_amount;
        }
    }
    m_amount = 0;
    m_path.reset();
}

std::expected<PathCharge, PathBudgetError> PathReservation::commit(std::size_t actual) noexcept
{
    if (!m_path || m_amount == 0) {
        return std::unexpected(PathBudgetError::InvalidTicket);
    }
    if (actual == 0 || actual > m_amount) {
        return std::unexpected(PathBudgetError::InvalidArgument);
    }
    {
        detail::PathLockGuard lock{*m_path};
        for (const auto& node : *m_path) {
            node->reserved -= m_amount;
            node->occupied += actual;
        }
    }
    auto path = std::move(m_path);
    m_amount = 0;
    return PathCharge{std::move(path), actual};
}

BudgetNode::BudgetNode(std::shared_ptr<const detail::NodePath> path) noexcept
    : m_path(std::move(path))
{
}

BudgetNode::BudgetNode(BudgetNode&& other) noexcept
    : m_path(std::move(other.m_path))
{
}

std::expected<BudgetNode, PathBudgetError> BudgetNode::createRoot(std::size_t hardLimit) noexcept
{
    try {
        auto node = std::make_shared<detail::HierarchyNodeState>(hardLimit);
        auto path = std::make_shared<detail::NodePath>();
        path->reserve(1);
        path->push_back(std::move(node));
        return BudgetNode{std::move(path)};
    } catch (...) {
        return std::unexpected(PathBudgetError::AllocationFailed);
    }
}

std::expected<BudgetNode, PathBudgetError> BudgetNode::createChild(
    std::size_t hardLimit) const noexcept
{
    if (!m_path || m_path->empty()) {
        return std::unexpected(PathBudgetError::InvalidTicket);
    }
    try {
        auto node = std::make_shared<detail::HierarchyNodeState>(hardLimit);
        auto path = std::make_shared<detail::NodePath>();
        path->reserve(m_path->size() + 1);
        for (const auto& ancestor : *m_path) {
            path->push_back(ancestor);
        }
        path->push_back(std::move(node));
        return BudgetNode{std::move(path)};
    } catch (...) {
        return std::unexpected(PathBudgetError::AllocationFailed);
    }
}

std::expected<PathReservation, PathBudgetError> BudgetNode::reserve(std::size_t amount) noexcept
{
    if (amount == 0) {
        return std::unexpected(PathBudgetError::InvalidArgument);
    }
    if (!m_path || m_path->empty()) {
        return std::unexpected(PathBudgetError::InvalidTicket);
    }
    {
        // All-or-nothing path transaction: check EVERY node before modifying ANY node!
        detail::PathLockGuard lock{*m_path};
        for (const auto& node : *m_path) {
            const std::size_t committed = node->reserved + node->occupied;
            const std::size_t avail = node->limit - committed;
            if (amount > avail) {
                return std::unexpected(PathBudgetError::Insufficient);
            }
        }
        for (const auto& node : *m_path) {
            node->reserved += amount;
        }
    }
    return PathReservation{m_path, amount};
}

std::expected<void, PathBudgetError> BudgetNode::setHardLimit(std::size_t newLimit) noexcept
{
    if (!m_path || m_path->empty()) {
        return std::unexpected(PathBudgetError::InvalidTicket);
    }
    auto& self = m_path->back();
    std::scoped_lock lock{self->mutex};
    if (newLimit < self->reserved + self->occupied) {
        return std::unexpected(PathBudgetError::LimitBelowCommitted);
    }
    self->limit = newLimit;
    return {};
}

BudgetNodeSnapshot BudgetNode::snapshot() const noexcept
{
    if (!m_path || m_path->empty()) {
        return {};
    }
    const auto& self = m_path->back();
    std::scoped_lock lock{self->mutex};
    return BudgetNodeSnapshot{self->limit, self->reserved, self->occupied};
}

std::size_t BudgetNode::depth() const noexcept
{
    return m_path ? m_path->size() : 0;
}

} // namespace TianShu::Resources
