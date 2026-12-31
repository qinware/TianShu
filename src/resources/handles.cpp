#include <tianshu/handles.hpp>
#include "../storage/slots_internal.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>

namespace TianShu {
namespace detail {

struct HandleTableIdentity {};

struct HandleEntry
{
    void* object = nullptr;
    void (*deleter)(void*) noexcept = nullptr;
    const std::type_info* typeInfo = nullptr;
    bool isConst = false;
    bool removed = false;
    std::uint32_t slotIndex = 0;
    std::uint32_t slotGeneration = 0;
    Resources::LeaseSource leaseSource;

    HandleEntry(
        void* obj,
        void (*del)(void*) noexcept,
        const std::type_info* ti,
        bool c,
        Resources::LeaseSource::CleanupCallback onCleanup) noexcept
        : object(obj)
        , deleter(del)
        , typeInfo(ti)
        , isConst(c)
        , leaseSource(std::move(onCleanup))
    {
    }
};

struct HandleTableImpl
{
    mutable std::mutex mutex;
    std::shared_ptr<HandleTableIdentity> identity = std::make_shared<HandleTableIdentity>();
    bool useSmallGen = false;
    Collections::SlotTable<std::shared_ptr<HandleEntry>, std::uint32_t> slots32;
    Collections::SlotTable<std::shared_ptr<HandleEntry>, std::uint8_t> slots8;

    static std::uint64_t packToken(std::uint32_t index, std::uint32_t gen) noexcept
    {
        return (static_cast<std::uint64_t>(gen) << 32u) | static_cast<std::uint64_t>(index);
    }

    static std::uint32_t tokenIndex(std::uint64_t token) noexcept
    {
        return static_cast<std::uint32_t>(token & 0xFFFFFFFFULL);
    }

    static std::uint32_t tokenGen(std::uint64_t token) noexcept
    {
        return static_cast<std::uint32_t>(token >> 32u);
    }

    std::shared_ptr<HandleEntry>* findLocked(std::uint32_t index, std::uint32_t gen) noexcept
    {
        if (useSmallGen) {
            if (gen > 255u) {
                return nullptr;
            }
            return slots8.find(Collections::SlotKey<std::uint8_t>{index, static_cast<std::uint8_t>(gen)});
        }
        return slots32.find(Collections::SlotKey<std::uint32_t>{index, gen});
    }

    void eraseLocked(std::uint32_t index, std::uint32_t gen) noexcept
    {
        if (useSmallGen) {
            if (gen <= 255u) {
                (void)slots8.erase(Collections::SlotKey<std::uint8_t>{index, static_cast<std::uint8_t>(gen)});
            }
        } else {
            (void)slots32.erase(Collections::SlotKey<std::uint32_t>{index, gen});
        }
    }

    ~HandleTableImpl() noexcept
    {
        // Close all remaining entries; leases held externally will clean up via their shared_ptr<HandleEntry>.
        std::vector<std::shared_ptr<HandleEntry>> entries;
        {
            std::scoped_lock lock{mutex};
            const std::size_t count = useSmallGen ? slots8.slotCount() : slots32.slotCount();
            (void)count;
        }
    }
};

} // namespace detail

HandleTable::HandleTable(std::uint8_t generationBits)
    : m_impl(std::make_unique<detail::HandleTableImpl>())
{
    m_impl->useSmallGen = (generationBits <= 8);
}

HandleTable::~HandleTable() noexcept
{
    // Invalidate table identity first so any lingering Handle fails WrongInstance immediately,
    // and trigger close on all still-live entries so their owned objects are destroyed.
    if (!m_impl) {
        return;
    }
    m_impl->identity.reset();
    // Iterate slots by scanning indices (SlotTable cleans up entries on destruction).
    // Before slots destroy, collect entries and call beginClose() outside lock so deleters run cleanly!
    std::vector<std::shared_ptr<detail::HandleEntry>> remaining;
    {
        std::scoped_lock lock{m_impl->mutex};
        if (m_impl->useSmallGen) {
            for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(m_impl->slots8.slotCount()); ++i) {
                for (std::uint16_t g = 1; g <= 255u; ++g) {
                    if (auto* p = m_impl->slots8.find({i, static_cast<std::uint8_t>(g)})) {
                        remaining.push_back(*p);
                        break;
                    }
                }
            }
        } else {
            // Note: entries stored in SlotTable hold their own LeaseSource; destructing slots destroys LeaseSource
            // which calls beginClose() and invokes cleanup deleter when active == 0.
        }
    }
    for (auto& e : remaining) {
        e->leaseSource.beginClose();
    }
}

std::expected<Handle, HandleError> HandleTable::insertRaw(
    void* obj,
    void (*deleter)(void*) noexcept,
    const std::type_info& typeInfo,
    bool isConst) noexcept
{
    if (!m_impl) {
        return std::unexpected(HandleError::Closed);
    }

    // Prepare stable shared_ptr<HandleEntry> with cleanup callback BEFORE inserting into SlotTable.
    // Cleanup destroys user object outside table lock, THEN erases slot from SlotTable so the slot
    // is NEVER reused while cleanup is still in progress (X14)!
    std::weak_ptr<detail::HandleTableIdentity> weakId = m_impl->identity;
    detail::HandleTableImpl* rawImpl = m_impl.get();

    // Holder for slot coordinates populated under lock before entry becomes visible.
    struct CleanupCtx
    {
        void* obj = nullptr;
        void (*del)(void*) noexcept = nullptr;
        std::weak_ptr<detail::HandleTableIdentity> tableId;
        detail::HandleTableImpl* impl = nullptr;
        std::atomic<std::uint32_t> index{0};
        std::atomic<std::uint32_t> gen{0};
        std::atomic<bool> slotInserted{false};
    };

    std::shared_ptr<CleanupCtx> ctx;
    std::shared_ptr<detail::HandleEntry> entry;
    try {
        ctx = std::make_shared<CleanupCtx>();
        ctx->obj = obj;
        ctx->del = deleter;
        ctx->tableId = weakId;
        ctx->impl = rawImpl;

        entry = std::make_shared<detail::HandleEntry>(
            obj, deleter, &typeInfo, isConst,
            [ctx]() noexcept -> bool {
                // 1. Destroy user object completely OUTSIDE table mutex.
                if (ctx->del != nullptr && ctx->obj != nullptr) {
                    void* p = ctx->obj;
                    ctx->obj = nullptr;
                    ctx->del(p);
                }
                // 2. Only AFTER cleanup finishes may the slot be released/retired in SlotTable (X14).
                if (ctx->slotInserted.load(std::memory_order_acquire)) {
                    if (auto alive = ctx->tableId.lock()) {
                        std::scoped_lock lock{ctx->impl->mutex};
                        ctx->impl->eraseLocked(
                            ctx->index.load(std::memory_order_relaxed),
                            ctx->gen.load(std::memory_order_relaxed));
                    }
                }
                return true;
            });
    } catch (...) {
        return std::unexpected(HandleError::AllocationFailed);
    }

    std::uint32_t idx = 0;
    std::uint32_t gen = 0;
    {
        std::scoped_lock lock{m_impl->mutex};
        try {
            if (m_impl->useSmallGen) {
                auto k = m_impl->slots8.emplace(entry);
                if (!k) {
                    ctx->obj = nullptr; // caller will delete obj on error
                    return std::unexpected(HandleError::SpaceExhausted);
                }
                idx = k->index;
                gen = k->generation;
            } else {
                auto k = m_impl->slots32.emplace(entry);
                if (!k) {
                    ctx->obj = nullptr;
                    return std::unexpected(HandleError::SpaceExhausted);
                }
                idx = k->index;
                gen = k->generation;
            }
        } catch (...) {
            ctx->obj = nullptr;
            return std::unexpected(HandleError::AllocationFailed);
        }
        entry->slotIndex = idx;
        entry->slotGeneration = gen;
        ctx->index.store(idx, std::memory_order_relaxed);
        ctx->gen.store(gen, std::memory_order_relaxed);
        ctx->slotInserted.store(true, std::memory_order_release);
    }

    return Handle{weakId, detail::HandleTableImpl::packToken(idx, gen)};
}

std::expected<HandleTable::RawAcquired, HandleError> HandleTable::acquireRaw(
    const Handle& handle,
    const std::type_info& requestedType,
    bool requestConst) const noexcept
{
    if (!m_impl) {
        return std::unexpected(HandleError::Closed);
    }
    auto lockedId = handle.m_tableIdentity.lock();
    if (!lockedId || lockedId.get() != m_impl->identity.get()) {
        return std::unexpected(HandleError::WrongInstance);
    }
    if (handle.m_opaqueToken == 0) {
        return std::unexpected(HandleError::InvalidHandle);
    }

    const std::uint32_t idx = detail::HandleTableImpl::tokenIndex(handle.m_opaqueToken);
    const std::uint32_t gen = detail::HandleTableImpl::tokenGen(handle.m_opaqueToken);

    // Single critical section: verify slot + generation + open status + exact type + constness + acquire Lease!
    std::scoped_lock lock{m_impl->mutex};
    auto* entryPtr = m_impl->findLocked(idx, gen);
    if (entryPtr == nullptr || !(*entryPtr)) {
        return std::unexpected(HandleError::InvalidHandle);
    }
    detail::HandleEntry& entry = **entryPtr;
    if (entry.removed) {
        return std::unexpected(HandleError::Closed);
    }
    if (*entry.typeInfo != requestedType) {
        // Type check happens BEFORE acquiring lease (M07).
        return std::unexpected(HandleError::WrongType);
    }
    if (entry.isConst && !requestConst) {
        return std::unexpected(HandleError::ConstViolation);
    }
    auto lease = entry.leaseSource.tryAcquire();
    if (!lease) {
        return std::unexpected(HandleError::Closed);
    }
    return RawAcquired{std::move(*lease), entry.object};
}

std::expected<void, HandleError> HandleTable::remove(const Handle& handle) noexcept
{
    if (!m_impl) {
        return std::unexpected(HandleError::Closed);
    }
    auto lockedId = handle.m_tableIdentity.lock();
    if (!lockedId || lockedId.get() != m_impl->identity.get()) {
        return std::unexpected(HandleError::WrongInstance);
    }
    if (handle.m_opaqueToken == 0) {
        return std::unexpected(HandleError::InvalidHandle);
    }

    const std::uint32_t idx = detail::HandleTableImpl::tokenIndex(handle.m_opaqueToken);
    const std::uint32_t gen = detail::HandleTableImpl::tokenGen(handle.m_opaqueToken);

    std::shared_ptr<detail::HandleEntry> entry;
    {
        std::scoped_lock lock{m_impl->mutex};
        auto* entryPtr = m_impl->findLocked(idx, gen);
        if (entryPtr == nullptr || !(*entryPtr) || (*entryPtr)->removed) {
            return std::unexpected(HandleError::InvalidHandle);
        }
        entry = *entryPtr;
        entry->removed = true;
    }

    // Trigger close OUTSIDE table mutex! If no leases are active, cleanup runs now and erases/retires slot.
    // If leases are still active, slot remains occupied until the last Lease drops (X14).
    entry->leaseSource.beginClose();
    return {};
}

std::size_t HandleTable::liveCount() const noexcept
{
    if (!m_impl) {
        return 0;
    }
    std::scoped_lock lock{m_impl->mutex};
    return m_impl->useSmallGen ? m_impl->slots8.size() : m_impl->slots32.size();
}

std::size_t HandleTable::retiredSlotCount() const noexcept
{
    if (!m_impl) {
        return 0;
    }
    std::scoped_lock lock{m_impl->mutex};
    return m_impl->useSmallGen ? m_impl->slots8.retiredCount() : m_impl->slots32.retiredCount();
}

} // namespace TianShu
