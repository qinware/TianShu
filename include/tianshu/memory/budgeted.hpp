#ifndef TIANSHU_MEMORY_BUDGETED_HPP
#define TIANSHU_MEMORY_BUDGETED_HPP

// D27 / A10: Memory.Budgeted has ZERO dependency on Resources.Budget or Resources.Hierarchy.
#include <algorithm>
#include <bit>
#include <concepts>
#include <cstddef>
#include <expected>
#include <limits>
#include <memory_resource>
#include <new>
#include <type_traits>
#include <utility>

namespace TianShu::Memory {

enum class AllocationStage
{
    ParameterCheck,
    Reserve,
    UpstreamAllocate,
    Bind,
    Commit
};

enum class AllocationErrc
{
    InvalidAlignment,
    SizeOverflow,
    BudgetInsufficient,
    ProviderRejected,
    AllocationFailed,
    UpstreamFailure,
    CommitFailed
};

struct AllocationError
{
    AllocationStage stage;
    AllocationErrc code;

    [[nodiscard]] constexpr bool operator==(const AllocationError&) const noexcept = default;
};

namespace detail {

template<class T>
struct ExpectedTraits : std::false_type {};

template<class T, class E>
struct ExpectedTraits<std::expected<T, E>> : std::true_type
{
    using ValueType = T;
    using ErrorType = E;
};

template<class T>
concept UnqualifiedClass = std::is_class_v<T> && !std::is_const_v<T> && !std::is_volatile_v<T>;

template<class P, class Ret>
concept HasExactReserveMember = requires {
    static_cast<Ret (P::*)(std::size_t) noexcept>(&P::reserve);
} || requires {
    static_cast<Ret (P::*)(std::size_t) & noexcept>(&P::reserve);
};

template<class R, class Ret>
concept HasExactCommitMember = requires {
    static_cast<Ret (R::*)(std::size_t) noexcept>(&R::commit);
} || requires {
    static_cast<Ret (R::*)(std::size_t) & noexcept>(&R::commit);
};

template<class C>
concept HasExactReleaseMember = requires {
    static_cast<void (C::*)() noexcept>(&C::release);
} || requires {
    static_cast<void (C::*)() & noexcept>(&C::release);
};

template<class P>
struct ProviderTypes
{
    static constexpr bool valid = false;
};

template<class P>
    requires UnqualifiedClass<P> &&
             requires(P& p, std::size_t b) {
                 { p.reserve(std::size_t{b}) } noexcept;
             }
struct ProviderTypes<P>
{
    using ReserveRet = decltype(std::declval<P&>().reserve(std::size_t{1}));
    static constexpr bool reserveIsExpected = ExpectedTraits<ReserveRet>::value;
    using Reservation = typename std::conditional_t<
        reserveIsExpected, ExpectedTraits<ReserveRet>, std::type_identity<void>>::ValueType;
    using Error = typename std::conditional_t<
        reserveIsExpected, ExpectedTraits<ReserveRet>, std::type_identity<void>>::ErrorType;
    static constexpr bool valid = reserveIsExpected;
};

template<class P>
struct CommitTypes
{
    static constexpr bool valid = false;
};

template<class P>
    requires ProviderTypes<P>::valid &&
             UnqualifiedClass<typename ProviderTypes<P>::Reservation> &&
             requires(typename ProviderTypes<P>::Reservation& r, std::size_t b) {
                 { r.commit(std::size_t{b}) } noexcept;
             }
struct CommitTypes<P>
{
    using Reservation = typename ProviderTypes<P>::Reservation;
    using CommitRet = decltype(std::declval<Reservation&>().commit(std::size_t{1}));
    static constexpr bool commitIsExpected = ExpectedTraits<CommitRet>::value;
    using Charge = typename std::conditional_t<
        commitIsExpected, ExpectedTraits<CommitRet>, std::type_identity<void>>::ValueType;
    using CommitError = typename std::conditional_t<
        commitIsExpected, ExpectedTraits<CommitRet>, std::type_identity<void>>::ErrorType;
    static constexpr bool valid = commitIsExpected;
};

[[nodiscard]] std::expected<std::size_t, AllocationError> computeAlignedLayout(
    std::size_t payloadBytes,
    std::size_t payloadAlign,
    std::size_t headerSize,
    std::size_t headerAlign,
    std::size_t& outOffset,
    std::size_t& outRawAlign) noexcept;

} // namespace detail

template<class P>
concept BudgetProvider =
    detail::UnqualifiedClass<P> &&
    detail::ProviderTypes<P>::valid &&
    detail::CommitTypes<P>::valid &&
    requires(
        P& p,
        typename detail::ProviderTypes<P>::Reservation& r,
        typename detail::CommitTypes<P>::Charge& c,
        std::size_t b) {
        requires std::is_scoped_enum_v<typename detail::ProviderTypes<P>::Error>;
        { detail::ProviderTypes<P>::Error::Insufficient }
            -> std::same_as<typename detail::ProviderTypes<P>::Error>;
        requires std::same_as<
            typename detail::ProviderTypes<P>::Error,
            typename detail::CommitTypes<P>::CommitError>;

        requires detail::UnqualifiedClass<typename detail::ProviderTypes<P>::Reservation>;
        requires std::is_nothrow_move_constructible_v<typename detail::ProviderTypes<P>::Reservation>;
        requires std::is_nothrow_destructible_v<typename detail::ProviderTypes<P>::Reservation>;

        requires detail::UnqualifiedClass<typename detail::CommitTypes<P>::Charge>;
        requires !std::same_as<
            typename detail::ProviderTypes<P>::Reservation,
            typename detail::CommitTypes<P>::Charge>;
        requires std::is_nothrow_move_constructible_v<typename detail::CommitTypes<P>::Charge>;
        requires std::is_nothrow_destructible_v<typename detail::CommitTypes<P>::Charge>;

        // Exact signature checks prevent narrow integer parameters, proxy returns, or rvalue-only members.
        requires detail::HasExactReserveMember<P, typename detail::ProviderTypes<P>::ReserveRet>;
        requires detail::HasExactCommitMember<
            typename detail::ProviderTypes<P>::Reservation,
            typename detail::CommitTypes<P>::CommitRet>;
        requires detail::HasExactReleaseMember<typename detail::CommitTypes<P>::Charge>;

        // Direct expression checks on non-const lvalues and by-value std::size_t.
        { p.reserve(std::size_t{b}) } noexcept
            -> std::same_as<typename detail::ProviderTypes<P>::ReserveRet>;
        { r.commit(std::size_t{b}) } noexcept
            -> std::same_as<typename detail::CommitTypes<P>::CommitRet>;
        { c.release() } noexcept -> std::same_as<void>;
    };

template<BudgetProvider P>
class BudgetedResource final : public std::pmr::memory_resource
{
public:
    using ProviderType = P;
    using ReservationType = typename detail::ProviderTypes<P>::Reservation;
    using ChargeType = typename detail::CommitTypes<P>::Charge;
    using ProviderErrorType = typename detail::ProviderTypes<P>::Error;

    BudgetedResource(P& provider, std::pmr::memory_resource& upstream) noexcept
        : m_provider(&provider)
        , m_upstream(&upstream)
    {
    }

    // Reject temporary providers (M13).
    BudgetedResource(P&&, std::pmr::memory_resource&) = delete;
    BudgetedResource(const BudgetedResource&) = delete;
    BudgetedResource& operator=(const BudgetedResource&) = delete;
    BudgetedResource(BudgetedResource&&) = delete;
    BudgetedResource& operator=(BudgetedResource&&) = delete;
    ~BudgetedResource() override = default;

    [[nodiscard]] static std::expected<std::size_t, AllocationError> totalRequestBytes(
        std::size_t bytes, std::size_t alignment = alignof(std::max_align_t)) noexcept
    {
        std::size_t offset = 0;
        std::size_t rawAlign = 0;
        return detail::computeAlignedLayout(
            bytes, alignment, sizeof(BlockHeader), alignof(BlockHeader), offset, rawAlign);
    }

    // Typed explicit allocation entry preserving exact failure stage and reason (B01, B02, M08).
    [[nodiscard]] std::expected<void*, AllocationError> tryAllocate(
        std::size_t bytes, std::size_t alignment = alignof(std::max_align_t)) noexcept
    {
        std::size_t offset = 0;
        std::size_t rawAlign = 0;
        const auto totalBytes = detail::computeAlignedLayout(
            bytes, alignment, sizeof(BlockHeader), alignof(BlockHeader), offset, rawAlign);
        if (!totalBytes) {
            return std::unexpected(totalBytes.error());
        }
        const std::size_t B = *totalBytes;

        auto reserved = m_provider->reserve(std::size_t{B});
        if (!reserved) {
            if (reserved.error() == ProviderErrorType::Insufficient) {
                return std::unexpected(AllocationError{
                    AllocationStage::Reserve, AllocationErrc::BudgetInsufficient});
            }
            return std::unexpected(AllocationError{
                AllocationStage::Reserve, AllocationErrc::ProviderRejected});
        }

        void* rawPtr = nullptr;
        try {
            rawPtr = m_upstream->allocate(B, rawAlign);
        } catch (const std::bad_alloc&) {
            // Reservation destructor automatically revokes once; upstream not deallocated.
            return std::unexpected(AllocationError{
                AllocationStage::UpstreamAllocate, AllocationErrc::AllocationFailed});
        } catch (...) {
            // Non-bad_alloc upstream exception is NOT misclassified as BudgetInsufficient.
            return std::unexpected(AllocationError{
                AllocationStage::UpstreamAllocate, AllocationErrc::UpstreamFailure});
        }

        auto committed = reserved->commit(std::size_t{B});
        if (!committed) {
            // B02: commit failed after upstream allocation -> FIRST deallocate block, THEN revoke reservation!
            m_upstream->deallocate(rawPtr, B, rawAlign);
            return std::unexpected(AllocationError{
                AllocationStage::Commit, AllocationErrc::CommitFailed});
        }

        // Non-throwing header installation right before aligned payload pointer.
        auto* payload = static_cast<std::byte*>(rawPtr) + offset;
        auto* headerPtr = payload - sizeof(BlockHeader);
        ::new (static_cast<void*>(headerPtr)) BlockHeader{
            std::move(*committed), rawPtr, B, rawAlign};
        return payload;
    }

    void deallocateBlock(
        void* ptr, std::size_t bytes, std::size_t alignment = alignof(std::max_align_t)) noexcept
    {
        if (ptr == nullptr) {
            return;
        }
        (void)bytes;
        (void)alignment;
        do_deallocate(ptr, bytes, alignment);
    }

protected:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        std::size_t offset = 0;
        std::size_t rawAlign = 0;
        const auto totalBytes = detail::computeAlignedLayout(
            bytes, alignment, sizeof(BlockHeader), alignof(BlockHeader), offset, rawAlign);
        if (!totalBytes) {
            throw std::bad_alloc{};
        }
        const std::size_t B = *totalBytes;

        auto reserved = m_provider->reserve(std::size_t{B});
        if (!reserved) {
            throw std::bad_alloc{};
        }

        // Standard PMR entry: upstream exceptions propagate verbatim after reservation revokes.
        void* rawPtr = m_upstream->allocate(B, rawAlign);

        auto committed = reserved->commit(std::size_t{B});
        if (!committed) {
            m_upstream->deallocate(rawPtr, B, rawAlign);
            throw std::bad_alloc{};
        }

        auto* payload = static_cast<std::byte*>(rawPtr) + offset;
        auto* headerPtr = payload - sizeof(BlockHeader);
        ::new (static_cast<void*>(headerPtr)) BlockHeader{
            std::move(*committed), rawPtr, B, rawAlign};
        return payload;
    }

    void do_deallocate(void* ptr, std::size_t, std::size_t) override
    {
        if (ptr == nullptr) {
            return;
        }
        auto* headerPtr = std::launder(
            reinterpret_cast<BlockHeader*>(static_cast<std::byte*>(ptr) - sizeof(BlockHeader)));
        // Move Charge and raw parameters out of block BEFORE freeing block!
        ChargeType charge{std::move(headerPtr->charge)};
        void* rawPtr = headerPtr->rawPtr;
        const std::size_t rawBytes = headerPtr->rawBytes;
        const std::size_t rawAlign = headerPtr->rawAlign;
        headerPtr->~BlockHeader();

        // First return storage to upstream, THEN release budget charge.
        m_upstream->deallocate(rawPtr, rawBytes, rawAlign);
        charge.release();
    }

    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
    {
        // E07: stateful wrappers are equal ONLY to themselves (blocks cannot cross-deallocate).
        return this == &other;
    }

private:
    struct BlockHeader
    {
        ChargeType charge;
        void* rawPtr = nullptr;
        std::size_t rawBytes = 0;
        std::size_t rawAlign = 0;
    };

    P* m_provider = nullptr;
    std::pmr::memory_resource* m_upstream = nullptr;
};

} // namespace TianShu::Memory

#endif
