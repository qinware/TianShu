#ifndef TIANSHU_STORAGE_SLOTS_INTERNAL_HPP
#define TIANSHU_STORAGE_SLOTS_INTERNAL_HPP

// C19 INTERNAL component: NEVER installed into public include/, NEVER exported in public headers or modules!
// Used privately by Handles (C21) and tested directly by internal C19 unit tests (A10, X03, X14, E01).

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

namespace TianShu::Collections {

enum class SlotError
{
    SpaceExhausted,
    AllocationFailed,
    InvalidKey
};

template<class GenT = std::uint32_t>
    requires std::unsigned_integral<GenT>
struct SlotKey
{
    std::uint32_t index = 0;
    GenT generation = 0; // 0 is invalid; valid generations start at 1.

    [[nodiscard]] constexpr bool valid() const noexcept { return generation != 0; }
    [[nodiscard]] constexpr bool operator==(const SlotKey&) const noexcept = default;
};

// Generational slot table with strong exception safety on reuse and growth (E01)
// and permanent slot retirement when generation reaches max (X03, X14).
template<class T, class GenT = std::uint32_t>
    requires std::unsigned_integral<GenT> &&
             (std::is_nothrow_move_constructible_v<T> || std::is_copy_constructible_v<T>)
class SlotTable
{
public:
    using Key = SlotKey<GenT>;

    SlotTable() = default;
    SlotTable(const SlotTable&) = delete;
    SlotTable& operator=(const SlotTable&) = delete;
    SlotTable(SlotTable&&) = delete;
    SlotTable& operator=(SlotTable&&) = delete;

    ~SlotTable() noexcept
    {
        for (auto& slot : m_slots) {
            if (slot.occupied) {
                slot.ptr()->~T();
                slot.occupied = false;
            }
        }
    }

    template<class... Args>
    [[nodiscard]] std::expected<Key, SlotError> emplace(Args&&... args)
    {
        // Reuse free slot with strong exception safety: pop first, restore free list & generation on throw (E01).
        if (!m_freeList.empty()) {
            const std::uint32_t idx = m_freeList.back();
            m_freeList.pop_back();
            Slot& slot = m_slots[idx];
            struct FreeListRollback
            {
                std::vector<std::uint32_t>& freeList;
                std::uint32_t index;
                bool active = true;
                ~FreeListRollback() noexcept
                {
                    if (active) {
                        freeList.push_back(index);
                    }
                }
            } rollback{m_freeList, idx, true};
            ::new (static_cast<void*>(slot.storage)) T(std::forward<Args>(args)...);
            rollback.active = false;
            slot.occupied = true;
            ++m_size;
            return Key{idx, slot.generation};
        }

        // Check index space exhaustion before growing.
        if (m_slots.size() >= static_cast<std::size_t>(std::numeric_limits<std::uint32_t>::max())) {
            return std::unexpected(SlotError::SpaceExhausted);
        }

        // E01 strong exception safety on growth: build into fresh vector before swapping!
        if (m_slots.size() == m_slots.capacity()) {
            const std::size_t nextCap = m_slots.empty() ? 8 : (m_slots.capacity() * 2);
            std::vector<Slot> grown;
            grown.reserve(nextCap);
            struct GrownRollback
            {
                std::vector<Slot>& vec;
                bool active = true;
                ~GrownRollback() noexcept
                {
                    if (active) {
                        // Reverse-destroy all constructed elements in grown; original m_slots untouched!
                        for (std::size_t i = vec.size(); i > 0; --i) {
                            if (vec[i - 1].occupied) {
                                vec[i - 1].ptr()->~T();
                                vec[i - 1].occupied = false;
                            }
                        }
                    }
                }
            } rollback{grown, true};
            for (std::size_t i = 0; i < m_slots.size(); ++i) {
                grown.emplace_back();
                auto& dst = grown.back();
                const auto& src = m_slots[i];
                dst.generation = src.generation;
                dst.retired = src.retired;
                if (src.occupied) {
                    if constexpr (std::is_nothrow_move_constructible_v<T>) {
                        ::new (static_cast<void*>(dst.storage)) T(std::move(*m_slots[i].ptr()));
                    } else {
                        // Copy from original WITHOUT destroying source so failure preserves original!
                        ::new (static_cast<void*>(dst.storage)) T(*src.ptr());
                    }
                    dst.occupied = true;
                }
            }
            // Construct new element in grown vector BEFORE publishing grown!
            grown.emplace_back();
            auto& fresh = grown.back();
            fresh.generation = 1;
            fresh.retired = false;
            ::new (static_cast<void*>(fresh.storage)) T(std::forward<Args>(args)...);
            fresh.occupied = true;
            rollback.active = false;
            // Destroy old live elements and commit grown without throwing.
            for (auto& oldSlot : m_slots) {
                if (oldSlot.occupied) {
                    oldSlot.ptr()->~T();
                    oldSlot.occupied = false;
                }
            }
            m_slots.swap(grown);
            ++m_size;
            return Key{static_cast<std::uint32_t>(m_slots.size() - 1), GenT{1}};
        }

        // Capacity available: construct in-place at back.
        m_slots.emplace_back();
        Slot& fresh = m_slots.back();
        fresh.generation = 1;
        fresh.retired = false;
        struct BackRollback
        {
            std::vector<Slot>& slots;
            bool active = true;
            ~BackRollback() noexcept
            {
                if (active) {
                    slots.pop_back();
                }
            }
        } rollback{m_slots, true};
        ::new (static_cast<void*>(fresh.storage)) T(std::forward<Args>(args)...);
        rollback.active = false;
        fresh.occupied = true;
        ++m_size;
        return Key{static_cast<std::uint32_t>(m_slots.size() - 1), GenT{1}};
    }

    [[nodiscard]] T* find(Key key) noexcept
    {
        if (!key.valid() || key.index >= m_slots.size()) {
            return nullptr;
        }
        Slot& slot = m_slots[key.index];
        if (!slot.occupied || slot.retired || slot.generation != key.generation) {
            return nullptr;
        }
        return slot.ptr();
    }

    [[nodiscard]] const T* find(Key key) const noexcept
    {
        if (!key.valid() || key.index >= m_slots.size()) {
            return nullptr;
        }
        const Slot& slot = m_slots[key.index];
        if (!slot.occupied || slot.retired || slot.generation != key.generation) {
            return nullptr;
        }
        return slot.ptr();
    }

    // Erases key: invalidates key first, destroys element, then advances generation or permanently retires!
    [[nodiscard]] bool erase(Key key) noexcept
    {
        if (!key.valid() || key.index >= m_slots.size()) {
            return false;
        }
        Slot& slot = m_slots[key.index];
        if (!slot.occupied || slot.retired || slot.generation != key.generation) {
            return false;
        }

        // Invalidate before destroying element.
        slot.occupied = false;
        --m_size;
        slot.ptr()->~T();

        if (slot.generation == std::numeric_limits<GenT>::max()) {
            // Generation exhausted: permanently retire slot (never returns to free list! X03, X14).
            slot.retired = true;
            ++m_retiredCount;
        } else {
            ++slot.generation;
            try {
                m_freeList.push_back(key.index);
            } catch (...) {
                // If free-list growth fails, retire slot safely rather than corrupting or recycling same gen.
                slot.retired = true;
                ++m_retiredCount;
            }
        }
        return true;
    }

    [[nodiscard]] std::size_t size() const noexcept { return m_size; }
    [[nodiscard]] std::size_t slotCount() const noexcept { return m_slots.size(); }
    [[nodiscard]] std::size_t retiredCount() const noexcept { return m_retiredCount; }
    [[nodiscard]] std::size_t freeCount() const noexcept { return m_freeList.size(); }

private:
    struct Slot
    {
        alignas(T) std::byte storage[sizeof(T)]{};
        GenT generation = 0;
        bool occupied = false;
        bool retired = false;

        T* ptr() noexcept { return std::launder(reinterpret_cast<T*>(storage)); }
        const T* ptr() const noexcept { return std::launder(reinterpret_cast<const T*>(storage)); }
    };

    std::vector<Slot> m_slots;
    std::vector<std::uint32_t> m_freeList;
    std::size_t m_size = 0;
    std::size_t m_retiredCount = 0;
};

} // namespace TianShu::Collections

#endif
