#ifndef TIANSHU_HANDLES_HPP
#define TIANSHU_HANDLES_HPP

// A10 / M07: Public header depends ONLY on Resources.Lease + standard headers.
// Collections.Slots (SlotTable/SlotKey) is strictly hidden inside src/resources/handles.cpp!
#include <tianshu/resources/lease.hpp>

#include <concepts>
#include <cstdint>
#include <expected>
#include <memory>
#include <new>
#include <type_traits>
#include <typeinfo>
#include <utility>

namespace TianShu {

namespace detail {
struct HandleTableIdentity;
struct HandleTableImpl;
} // namespace detail

enum class HandleError
{
    InvalidHandle,
    WrongInstance,
    WrongType,
    ConstViolation,
    Closed,
    SpaceExhausted,
    AllocationFailed
};

// External typed-checked handle carrying table instance identity + opaque token.
// Grants NO direct access by itself; must be validated and paired with Lease via HandleTable::acquire.
class Handle
{
public:
    Handle() noexcept = default;
    Handle(const Handle&) noexcept = default;
    Handle& operator=(const Handle&) noexcept = default;
    Handle(Handle&&) noexcept = default;
    Handle& operator=(Handle&&) noexcept = default;
    ~Handle() noexcept = default;

    [[nodiscard]] bool valid() const noexcept
    {
        return !m_tableIdentity.expired() && m_opaqueToken != 0;
    }

private:
    friend class HandleTable;
    Handle(std::weak_ptr<detail::HandleTableIdentity> tableIdentity, std::uint64_t opaqueToken) noexcept
        : m_tableIdentity(std::move(tableIdentity))
        , m_opaqueToken(opaqueToken)
    {
    }

    std::weak_ptr<detail::HandleTableIdentity> m_tableIdentity;
    std::uint64_t m_opaqueToken = 0;
};

// Move-construct-only protected access result pairing Resources::Lease with exact typed pointer.
// Refuses borrowing from temporaries and forbids implicit raw-pointer escape (M07).
template<class T>
    requires (!std::is_reference_v<T> && !std::is_volatile_v<T>)
class AcquiredHandle
{
public:
    AcquiredHandle(const AcquiredHandle&) = delete;
    AcquiredHandle& operator=(const AcquiredHandle&) = delete;
    AcquiredHandle(AcquiredHandle&& other) noexcept
        : m_lease(std::move(other.m_lease))
        , m_ptr(other.m_ptr)
    {
        other.m_ptr = nullptr;
    }
    AcquiredHandle& operator=(AcquiredHandle&&) = delete;
    ~AcquiredHandle() noexcept = default;

    [[nodiscard]] bool valid() const noexcept { return m_lease.valid() && m_ptr != nullptr; }

    [[nodiscard]] T& get() const & noexcept { return *m_ptr; }
    T& get() const && = delete;
    T& get() && = delete;

    [[nodiscard]] T& operator*() const & noexcept { return *m_ptr; }
    T& operator*() const && = delete;
    T& operator*() && = delete;

    [[nodiscard]] T* operator->() const & noexcept { return m_ptr; }
    T* operator->() const && = delete;
    T* operator->() && = delete;

private:
    friend class HandleTable;
    AcquiredHandle(Resources::Lease&& lease, T* ptr) noexcept
        : m_lease(std::move(lease))
        , m_ptr(ptr)
    {
    }

    Resources::Lease m_lease;
    T* m_ptr = nullptr;
};

// Concurrent handle table: atomically validates table instance, slot generation, exact RTTI type,
// const-qualification, and admission lease in a single critical section.
// Requires RTTI enabled across TUs within the same build identity (docs/modules/resources.md#handles).
class HandleTable
{
public:
    // Optional smallGenerationBits (e.g. 8) allows verifying generation exhaustion & slot retirement (X03).
    explicit HandleTable(std::uint8_t generationBits = 32);

    HandleTable(const HandleTable&) = delete;
    HandleTable& operator=(const HandleTable&) = delete;
    HandleTable(HandleTable&&) = delete;
    HandleTable& operator=(HandleTable&&) = delete;
    ~HandleTable() noexcept;

    template<class T, class... Args>
        requires (!std::is_reference_v<T> && !std::is_volatile_v<T> && !std::is_const_v<T>)
    [[nodiscard]] std::expected<Handle, HandleError> emplace(Args&&... args) noexcept
    {
        return emplaceImpl<T>(false, std::forward<Args>(args)...);
    }

    template<class T, class... Args>
        requires (!std::is_reference_v<T> && !std::is_volatile_v<T> && !std::is_const_v<T>)
    [[nodiscard]] std::expected<Handle, HandleError> emplaceConst(Args&&... args) noexcept
    {
        return emplaceImpl<T>(true, std::forward<Args>(args)...);
    }

    // Atomically checks instance + slot + generation + exact type + constness + Lease acquisition.
    // Allows T -> T or T -> const T; rejects const T -> T, base classes, volatile, or references (M07).
    template<class T>
        requires (!std::is_reference_v<T> && !std::is_volatile_v<T>)
    [[nodiscard]] std::expected<AcquiredHandle<T>, HandleError> acquire(
        const Handle& handle) const noexcept
    {
        using BaseT = std::remove_const_t<T>;
        auto res = acquireRaw(handle, typeid(BaseT), std::is_const_v<T>);
        if (!res) {
            return std::unexpected(res.error());
        }
        return AcquiredHandle<T>{std::move(res->lease), static_cast<T*>(res->ptr)};
    }

    // Stops new acquisitions immediately; keeps slot occupied until last Lease finishes cleanup,
    // then retires or advances slot generation (X14).
    [[nodiscard]] std::expected<void, HandleError> remove(const Handle& handle) noexcept;

    [[nodiscard]] std::size_t liveCount() const noexcept;
    [[nodiscard]] std::size_t retiredSlotCount() const noexcept;

private:
    struct RawAcquired
    {
        Resources::Lease lease;
        void* ptr = nullptr;
    };

    template<class T, class... Args>
    std::expected<Handle, HandleError> emplaceImpl(bool isConst, Args&&... args) noexcept
    {
        T* obj = nullptr;
        try {
            obj = new T(std::forward<Args>(args)...);
        } catch (...) {
            return std::unexpected(HandleError::AllocationFailed);
        }
        auto deleter = [](void* p) noexcept { delete static_cast<T*>(p); };
        auto h = insertRaw(obj, deleter, typeid(T), isConst);
        if (!h) {
            deleter(obj);
            return std::unexpected(h.error());
        }
        return *h;
    }

    [[nodiscard]] std::expected<Handle, HandleError> insertRaw(
        void* obj,
        void (*deleter)(void*) noexcept,
        const std::type_info& typeInfo,
        bool isConst) noexcept;

    [[nodiscard]] std::expected<RawAcquired, HandleError> acquireRaw(
        const Handle& handle,
        const std::type_info& requestedType,
        bool requestConst) const noexcept;

    std::unique_ptr<detail::HandleTableImpl> m_impl;
};

} // namespace TianShu

#endif
