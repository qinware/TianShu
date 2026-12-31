#ifndef TIANSHU_IO_STAGING_HPP
#define TIANSHU_IO_STAGING_HPP

#include <tianshu/io/writer.hpp>

#include <concepts>
#include <cstdint>
#include <optional>
#include <type_traits>
#include <utility>

namespace TianShu::IO {

// Closed state set governing permissible staging transitions (api.md §5).
enum class StagingState
{
    PendingWrite,
    Writing,
    PendingVerify,
    ReadyToCommit,
    Committing,
    Committed,
    NotCommitted,
    Unresolved,
    Abandoned
};

enum class StagingFailureReason
{
    None,
    CallerAbandoned,
    WriteFailed,
    CallbackFailed,
    VerifyFailed,
    CommitConflict,
    CapabilityUnsupported,
    ReceiptLost,
    TargetFailure,
    InvalidState,
    CleanupFailed
};

struct StagingFailure
{
    StagingFailureReason reason = StagingFailureReason::None;
    std::optional<WriteError> writeError = std::nullopt;
    std::optional<std::int64_t> nativeCode = std::nullopt;

    [[nodiscard]] constexpr bool operator==(const StagingFailure&) const noexcept = default;
};

enum class DurabilityStatus
{
    NotApplicable,
    Confirmed,
    Unconfirmed,
    Failed
};

enum class CleanupStatus
{
    NotNeeded,
    Pending,
    Completed,
    Failed,
    OwnershipUncertain
};

// Copyable, nothrow-copyable observation record (never carries unique recovery ownership).
class CommitReceipt
{
public:
    [[nodiscard]] static constexpr CommitReceipt pending(StagingState state) noexcept
    {
        return CommitReceipt{
            state,
            StagingFailureReason::None,
            StagingFailure{},
            DurabilityStatus::NotApplicable,
            CleanupStatus::Pending,
            std::nullopt,
            std::nullopt};
    }

    [[nodiscard]] static constexpr CommitReceipt abandoned(
        StagingFailure cause,
        CleanupStatus cleanup,
        std::optional<std::int64_t> cleanupNative = std::nullopt) noexcept
    {
        return CommitReceipt{
            StagingState::Abandoned,
            StagingFailureReason::None,
            cause,
            DurabilityStatus::NotApplicable,
            cleanup,
            std::nullopt,
            cleanupNative};
    }

    [[nodiscard]] static constexpr CommitReceipt unresolved(
        StagingFailure cause,
        CleanupStatus cleanup,
        std::optional<std::int64_t> cleanupNative = std::nullopt) noexcept
    {
        return CommitReceipt{
            StagingState::Unresolved,
            StagingFailureReason::None,
            cause,
            DurabilityStatus::NotApplicable,
            cleanup,
            std::nullopt,
            cleanupNative};
    }

    [[nodiscard]] static constexpr CommitReceipt notCommitted(
        StagingFailure cause,
        CleanupStatus cleanup,
        std::optional<std::int64_t> cleanupNative = std::nullopt) noexcept
    {
        return CommitReceipt{
            StagingState::NotCommitted,
            StagingFailureReason::None,
            cause,
            DurabilityStatus::NotApplicable,
            cleanup,
            std::nullopt,
            cleanupNative};
    }

    [[nodiscard]] static constexpr CommitReceipt committed(
        DurabilityStatus durability,
        CleanupStatus cleanup,
        std::optional<std::int64_t> durabilityNative = std::nullopt,
        std::optional<std::int64_t> cleanupNative = std::nullopt) noexcept
    {
        return CommitReceipt{
            StagingState::Committed,
            StagingFailureReason::None,
            StagingFailure{},
            durability,
            cleanup,
            durabilityNative,
            cleanupNative};
    }

    // Preserves all prior confirmed facts while reporting only the current rejection reason.
    [[nodiscard]] static constexpr CommitReceipt rejected(
        const CommitReceipt& previous, StagingFailureReason rejection) noexcept
    {
        CommitReceipt copy = previous;
        copy.m_rejection = rejection;
        return copy;
    }

    [[nodiscard]] constexpr StagingState state() const noexcept { return m_state; }
    [[nodiscard]] constexpr StagingFailureReason rejection() const noexcept { return m_rejection; }
    [[nodiscard]] constexpr const StagingFailure& failure() const noexcept { return m_failure; }
    [[nodiscard]] constexpr DurabilityStatus durability() const noexcept { return m_durability; }
    [[nodiscard]] constexpr CleanupStatus cleanup() const noexcept { return m_cleanup; }
    [[nodiscard]] constexpr std::optional<std::int64_t> durabilityNativeCode() const noexcept
    {
        return m_durabilityNative;
    }
    [[nodiscard]] constexpr std::optional<std::int64_t> cleanupNativeCode() const noexcept
    {
        return m_cleanupNative;
    }

    [[nodiscard]] constexpr bool operator==(const CommitReceipt&) const noexcept = default;

private:
    constexpr CommitReceipt(
        StagingState state,
        StagingFailureReason rejection,
        StagingFailure failure,
        DurabilityStatus durability,
        CleanupStatus cleanup,
        std::optional<std::int64_t> durabilityNative,
        std::optional<std::int64_t> cleanupNative) noexcept
        : m_state(state)
        , m_rejection(rejection)
        , m_failure(failure)
        , m_durability(durability)
        , m_cleanup(cleanup)
        , m_durabilityNative(durabilityNative)
        , m_cleanupNative(cleanupNative)
    {
    }

    StagingState m_state;
    StagingFailureReason m_rejection;
    StagingFailure m_failure;
    DurabilityStatus m_durability;
    CleanupStatus m_cleanup;
    std::optional<std::int64_t> m_durabilityNative;
    std::optional<std::int64_t> m_cleanupNative;
};

static_assert(std::is_nothrow_copy_constructible_v<CommitReceipt>);

namespace detail {

struct StagingWriterProbeFn
{
    template<Writer W>
    bool operator()(W&) const noexcept
    {
        return true;
    }
};

} // namespace detail

// Storage-neutral staging protocol concept. Request objects have stable addresses (non-copyable/non-movable).
template<class S>
concept Staging =
    std::is_class_v<S> && !std::is_const_v<S> && !std::is_volatile_v<S> &&
    !std::is_copy_constructible_v<S> && !std::is_move_constructible_v<S> &&
    requires(S& s, detail::StagingWriterProbeFn& probe) {
        { s.withWriter(probe) } noexcept -> std::same_as<CommitReceipt>;
        { s.verify() } noexcept -> std::same_as<CommitReceipt>;
        { s.commit() } noexcept -> std::same_as<CommitReceipt>;
        { s.abandon() } noexcept -> std::same_as<CommitReceipt>;
        { s.reconcile() } noexcept -> std::same_as<CommitReceipt>;
        { std::as_const(s).receipt() } noexcept -> std::same_as<CommitReceipt>;
    };

} // namespace TianShu::IO

#endif
