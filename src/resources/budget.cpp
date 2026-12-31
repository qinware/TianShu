#include <tianshu/resources/budget.hpp>

#include <mutex>
#include <utility>

namespace TianShu::Resources {

namespace detail {

struct BudgetState
{
    mutable std::mutex mutex;
    std::size_t limit = 0;
    std::size_t reserved = 0;
    std::size_t occupied = 0;

    explicit BudgetState(std::size_t hardLimit) noexcept
        : limit(hardLimit)
    {
    }
};

} // namespace detail

Charge::Charge(std::shared_ptr<detail::BudgetState> state, std::size_t amount) noexcept
    : m_state(std::move(state))
    , m_remaining(amount)
{
}

Charge::Charge(Charge&& other) noexcept
    : m_state(std::move(other.m_state))
    , m_remaining(other.m_remaining)
{
    other.m_remaining = 0;
}

Charge::~Charge() noexcept
{
    // Per contract: dropping an unreleased Charge does NOT silently refund occupancy.
    m_state.reset();
    m_remaining = 0;
}

void Charge::release() noexcept
{
    if (!m_state || m_remaining == 0) {
        m_state.reset();
        m_remaining = 0;
        return;
    }
    {
        std::scoped_lock lock{m_state->mutex};
        m_state->occupied -= m_remaining;
    }
    m_remaining = 0;
    m_state.reset();
}

std::expected<void, BudgetError> Charge::releasePartial(std::size_t amount) noexcept
{
    if (amount == 0) {
        return {};
    }
    if (!m_state || m_remaining == 0) {
        return std::unexpected(BudgetError::InvalidTicket);
    }
    if (amount > m_remaining) {
        return std::unexpected(BudgetError::AmountExceedsRemaining);
    }
    {
        std::scoped_lock lock{m_state->mutex};
        m_state->occupied -= amount;
    }
    m_remaining -= amount;
    if (m_remaining == 0) {
        m_state.reset();
    }
    return {};
}

Reservation::Reservation(std::shared_ptr<detail::BudgetState> state, std::size_t amount) noexcept
    : m_state(std::move(state))
    , m_amount(amount)
{
}

Reservation::Reservation(Reservation&& other) noexcept
    : m_state(std::move(other.m_state))
    , m_amount(other.m_amount)
{
    other.m_amount = 0;
}

Reservation::~Reservation() noexcept
{
    revoke();
}

void Reservation::revoke() noexcept
{
    if (!m_state || m_amount == 0) {
        m_state.reset();
        m_amount = 0;
        return;
    }
    {
        std::scoped_lock lock{m_state->mutex};
        m_state->reserved -= m_amount;
    }
    m_amount = 0;
    m_state.reset();
}

std::expected<Charge, BudgetError> Reservation::commit(std::size_t actual) noexcept
{
    if (!m_state || m_amount == 0) {
        return std::unexpected(BudgetError::InvalidTicket);
    }
    if (actual == 0 || actual > m_amount) {
        // Failure preserves the original reservation completely intact.
        return std::unexpected(BudgetError::InvalidArgument);
    }
    {
        std::scoped_lock lock{m_state->mutex};
        // Single atomic transition: never releases before re-acquiring!
        m_state->reserved -= m_amount;
        m_state->occupied += actual;
    }
    auto state = std::move(m_state);
    m_amount = 0;
    return Charge{std::move(state), actual};
}

Budget::Budget(std::size_t hardLimit)
    : m_state(std::make_shared<detail::BudgetState>(hardLimit))
{
}

Budget::Budget(Budget&& other) noexcept
    : m_state(std::move(other.m_state))
{
}

std::expected<Reservation, BudgetError> Budget::reserve(std::size_t amount) noexcept
{
    if (amount == 0) {
        return std::unexpected(BudgetError::InvalidArgument);
    }
    if (!m_state) {
        return std::unexpected(BudgetError::InvalidTicket);
    }
    {
        std::scoped_lock lock{m_state->mutex};
        const std::size_t committed = m_state->reserved + m_state->occupied;
        const std::size_t avail = m_state->limit - committed;
        if (amount > avail) {
            return std::unexpected(BudgetError::Insufficient);
        }
        m_state->reserved += amount;
    }
    return Reservation{m_state, amount};
}

std::expected<void, BudgetError> Budget::setHardLimit(std::size_t newLimit) noexcept
{
    if (!m_state) {
        return std::unexpected(BudgetError::InvalidTicket);
    }
    std::scoped_lock lock{m_state->mutex};
    if (newLimit < m_state->reserved + m_state->occupied) {
        return std::unexpected(BudgetError::LimitBelowCommitted);
    }
    m_state->limit = newLimit;
    return {};
}

BudgetSnapshot Budget::snapshot() const noexcept
{
    if (!m_state) {
        return {};
    }
    std::scoped_lock lock{m_state->mutex};
    return BudgetSnapshot{m_state->limit, m_state->reserved, m_state->occupied};
}

} // namespace TianShu::Resources
