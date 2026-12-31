#ifndef TIANSHU_RESOURCES_BUDGET_HPP
#define TIANSHU_RESOURCES_BUDGET_HPP

// Independent single-ledger budget component (zero dependency on Memory.Budgeted or Resources.Hierarchy).
#include <cstddef>
#include <expected>
#include <memory>

namespace TianShu::Resources {

namespace detail {
struct BudgetState;
} // namespace detail

enum class BudgetError
{
    InvalidArgument,
    Insufficient,
    LimitBelowCommitted,
    AmountExceedsRemaining,
    InvalidTicket
};

struct BudgetSnapshot
{
    std::size_t limit = 0;
    std::size_t reserved = 0;
    std::size_t occupied = 0;

    [[nodiscard]] constexpr std::size_t available() const noexcept
    {
        return limit - (reserved + occupied);
    }
};

// Move-construct-only occupancy ticket. Does NOT auto-refund on accidental drop;
// explicit release() or releasePartial() credits back only after underlying resource is freed.
class Charge
{
public:
    Charge(const Charge&) = delete;
    Charge& operator=(const Charge&) = delete;
    Charge(Charge&& other) noexcept;
    Charge& operator=(Charge&&) = delete;
    ~Charge() noexcept;

    [[nodiscard]] bool valid() const noexcept { return m_state != nullptr && m_remaining > 0; }
    [[nodiscard]] std::size_t remaining() const noexcept { return m_remaining; }

    // Refunds entire remaining occupancy once and invalidates this Charge.
    void release() noexcept;

    // Partially refunds amount <= remaining; amount == 0 is no-op; > remaining fails without mutating.
    [[nodiscard]] std::expected<void, BudgetError> releasePartial(std::size_t amount) noexcept;

private:
    friend class Reservation;
    Charge(std::shared_ptr<detail::BudgetState> state, std::size_t amount) noexcept;

    std::shared_ptr<detail::BudgetState> m_state;
    std::size_t m_remaining = 0;
};

// Move-construct-only unconfirmed reservation ticket. Automatically revokes on destruction if uncommitted.
class Reservation
{
public:
    Reservation(const Reservation&) = delete;
    Reservation& operator=(const Reservation&) = delete;
    Reservation(Reservation&& other) noexcept;
    Reservation& operator=(Reservation&&) = delete;
    ~Reservation() noexcept;

    [[nodiscard]] bool valid() const noexcept { return m_state != nullptr && m_amount > 0; }
    [[nodiscard]] std::size_t amount() const noexcept { return m_amount; }

    // Atomically converts reservation into Charge for actual in [1, amount()], refunding difference.
    // On failure, original reservation remains completely valid.
    [[nodiscard]] std::expected<Charge, BudgetError> commit(std::size_t actual) noexcept;

    // Explicitly cancels unconfirmed reservation.
    void revoke() noexcept;

private:
    friend class Budget;
    Reservation(std::shared_ptr<detail::BudgetState> state, std::size_t amount) noexcept;

    std::shared_ptr<detail::BudgetState> m_state;
    std::size_t m_amount = 0;
};

class Budget
{
public:
    explicit Budget(std::size_t hardLimit);

    Budget(const Budget&) = delete;
    Budget& operator=(const Budget&) = delete;
    Budget(Budget&& other) noexcept;
    Budget& operator=(Budget&&) = delete;
    ~Budget() noexcept = default;

    // Satisfies Memory::BudgetProvider without importing Memory.Budgeted.
    [[nodiscard]] std::expected<Reservation, BudgetError> reserve(std::size_t amount) noexcept;

    // Adjusts hard limit; fails with LimitBelowCommitted if newLimit < reserved + occupied.
    [[nodiscard]] std::expected<void, BudgetError> setHardLimit(std::size_t newLimit) noexcept;

    [[nodiscard]] BudgetSnapshot snapshot() const noexcept;

private:
    std::shared_ptr<detail::BudgetState> m_state;
};

} // namespace TianShu::Resources

#endif
