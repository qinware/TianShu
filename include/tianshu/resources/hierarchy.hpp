#ifndef TIANSHU_RESOURCES_HIERARCHY_HPP
#define TIANSHU_RESOURCES_HIERARCHY_HPP

// A10: Independent hierarchical budget ledger (ZERO dependency on Resources.Budget or Memory.Budgeted).
#include <cstddef>
#include <expected>
#include <memory>
#include <vector>

namespace TianShu::Resources {

namespace detail {
struct HierarchyNodeState;
using NodePath = std::vector<std::shared_ptr<HierarchyNodeState>>;
} // namespace detail

enum class PathBudgetError
{
    InvalidArgument,
    Insufficient,
    LimitBelowCommitted,
    AmountExceedsRemaining,
    InvalidTicket,
    AllocationFailed
};

struct BudgetNodeSnapshot
{
    std::size_t limit = 0;
    std::size_t reserved = 0;
    std::size_t occupied = 0;

    [[nodiscard]] constexpr std::size_t available() const noexcept
    {
        return limit - (reserved + occupied);
    }
};

// Move-construct-only path occupancy ticket. Refunds along original immutable path even after
// external BudgetNode owners are destroyed (X01).
class PathCharge
{
public:
    PathCharge(const PathCharge&) = delete;
    PathCharge& operator=(const PathCharge&) = delete;
    PathCharge(PathCharge&& other) noexcept;
    PathCharge& operator=(PathCharge&&) = delete;
    ~PathCharge() noexcept;

    [[nodiscard]] bool valid() const noexcept { return m_path != nullptr && m_remaining > 0; }
    [[nodiscard]] std::size_t remaining() const noexcept { return m_remaining; }

    void release() noexcept;
    [[nodiscard]] std::expected<void, PathBudgetError> releasePartial(std::size_t amount) noexcept;

private:
    friend class PathReservation;
    PathCharge(std::shared_ptr<const detail::NodePath> path, std::size_t amount) noexcept;

    std::shared_ptr<const detail::NodePath> m_path;
    std::size_t m_remaining = 0;
};

// Move-construct-only path reservation ticket; revokes entire path atomically on destruction.
class PathReservation
{
public:
    PathReservation(const PathReservation&) = delete;
    PathReservation& operator=(const PathReservation&) = delete;
    PathReservation(PathReservation&& other) noexcept;
    PathReservation& operator=(PathReservation&&) = delete;
    ~PathReservation() noexcept;

    [[nodiscard]] bool valid() const noexcept { return m_path != nullptr && m_amount > 0; }
    [[nodiscard]] std::size_t amount() const noexcept { return m_amount; }

    [[nodiscard]] std::expected<PathCharge, PathBudgetError> commit(std::size_t actual) noexcept;
    void revoke() noexcept;

private:
    friend class BudgetNode;
    PathReservation(std::shared_ptr<const detail::NodePath> path, std::size_t amount) noexcept;

    std::shared_ptr<const detail::NodePath> m_path;
    std::size_t m_amount = 0;
};

// Hierarchical budget node with fixed root-to-node path prepared at construction time (0 alloc on reserve/release).
class BudgetNode
{
public:
    BudgetNode(const BudgetNode&) = delete;
    BudgetNode& operator=(const BudgetNode&) = delete;
    BudgetNode(BudgetNode&& other) noexcept;
    BudgetNode& operator=(BudgetNode&&) = delete;
    ~BudgetNode() noexcept = default;

    [[nodiscard]] static std::expected<BudgetNode, PathBudgetError> createRoot(
        std::size_t hardLimit) noexcept;

    [[nodiscard]] std::expected<BudgetNode, PathBudgetError> createChild(
        std::size_t hardLimit) const noexcept;

    // Satisfies Memory::BudgetProvider<BudgetNode> without importing Memory.Budgeted!
    [[nodiscard]] std::expected<PathReservation, PathBudgetError> reserve(
        std::size_t amount) noexcept;

    [[nodiscard]] std::expected<void, PathBudgetError> setHardLimit(
        std::size_t newLimit) noexcept;

    [[nodiscard]] BudgetNodeSnapshot snapshot() const noexcept;
    [[nodiscard]] std::size_t depth() const noexcept;

private:
    explicit BudgetNode(std::shared_ptr<const detail::NodePath> path) noexcept;

    std::shared_ptr<const detail::NodePath> m_path;
};

} // namespace TianShu::Resources

#endif
