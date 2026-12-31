#ifndef TIANSHU_BUFFERS_HPP
#define TIANSHU_BUFFERS_HPP

#include <atomic>
#include <concepts>
#include <cstddef>
#include <expected>
#include <limits>
#include <memory>
#include <memory_resource>
#include <new>
#include <span>
#include <type_traits>
#include <utility>

namespace TianShu::Buffers {

enum class BufferError
{
    InvalidRange,
    EmptyOwner,
    WritableAliasPresent,
    InvalidArgument,
    AllocationFailed,
    RefCountOverflow
};

namespace detail {

struct ControlBlock
{
    std::atomic<std::size_t> refCount{1};
    void (*destroy)(ControlBlock*) noexcept = nullptr;

    [[nodiscard]] bool tryAddRef() noexcept
    {
        auto current = refCount.load(std::memory_order_relaxed);
        while (true) {
            if (current == std::numeric_limits<std::size_t>::max()) {
                return false;
            }
            if (refCount.compare_exchange_weak(
                    current, current + 1, std::memory_order_relaxed, std::memory_order_relaxed)) {
                return true;
            }
        }
    }

    void release() noexcept
    {
        if (refCount.fetch_sub(1, std::memory_order_acq_rel) == 1) {
            destroy(this);
        }
    }
};

template<class Owner, class ReleaseFn>
struct AdoptedControlBlock final : ControlBlock
{
    std::pmr::memory_resource* controlResource = nullptr;
    ReleaseFn releaseFn;
    alignas(Owner) std::byte ownerStorage[sizeof(Owner)]{};
    bool engaged = false;

    explicit AdoptedControlBlock(
        std::pmr::memory_resource* resource, ReleaseFn&& fn) noexcept
        : controlResource(resource)
        , releaseFn(std::move(fn))
    {
        destroy = &destroySelf;
    }

    void engage(Owner&& owner) noexcept
    {
        ::new (static_cast<void*>(ownerStorage)) Owner(std::move(owner));
        engaged = true;
    }

    static void destroySelf(ControlBlock* base) noexcept
    {
        auto* self = static_cast<AdoptedControlBlock*>(base);
        auto* resource = self->controlResource;
        if (self->engaged) {
            auto* ptr = std::launder(reinterpret_cast<Owner*>(self->ownerStorage));
            self->releaseFn(std::move(*ptr));
            ptr->~Owner();
            self->engaged = false;
        }
        self->~AdoptedControlBlock();
        resource->deallocate(self, sizeof(AdoptedControlBlock), alignof(AdoptedControlBlock));
    }
};

} // namespace detail

class Buffer
{
public:
    Buffer() noexcept = default;
    ~Buffer() noexcept;

    Buffer(const Buffer& other) noexcept;
    Buffer& operator=(const Buffer& other) noexcept;
    Buffer(Buffer&& other) noexcept;
    Buffer& operator=(Buffer&& other) noexcept;

    // Explicitly copies n bytes into an independent immutable block using resource.
    [[nodiscard]] static std::expected<Buffer, BufferError> copyFrom(
        std::span<const std::byte> source,
        std::pmr::memory_resource* resource = std::pmr::new_delete_resource()) noexcept;

    // Adopts an existing move-only/movable owner without copying payload.
    // Control block is allocated BEFORE taking ownership: on failure, owner remains
    // completely intact and releaseFn is NOT invoked (E06).
    template<class Owner, class ReleaseFn>
        requires std::is_nothrow_move_constructible_v<Owner> &&
                 std::is_nothrow_destructible_v<Owner> &&
                 std::is_nothrow_move_constructible_v<std::decay_t<ReleaseFn>> &&
                 std::is_nothrow_destructible_v<std::decay_t<ReleaseFn>> &&
                 requires(std::decay_t<ReleaseFn>& fn, Owner&& o) {
                     { fn(std::move(o)) } noexcept;
                 }
    [[nodiscard]] static std::expected<Buffer, BufferError> adopt(
        Owner& owner,
        std::span<const std::byte> logicalView,
        ReleaseFn&& releaseFn,
        bool writableAliasesRevoked,
        std::pmr::memory_resource* controlResource = std::pmr::new_delete_resource()) noexcept
    {
        if (!writableAliasesRevoked) {
            return std::unexpected(BufferError::WritableAliasPresent);
        }
        if (controlResource == nullptr) {
            return std::unexpected(BufferError::InvalidArgument);
        }

        using FnType = std::decay_t<ReleaseFn>;
        using BlockType = detail::AdoptedControlBlock<Owner, FnType>;
        void* raw = nullptr;
        try {
            raw = controlResource->allocate(sizeof(BlockType), alignof(BlockType));
        } catch (...) {
            // Control block allocation failed: owner untouched, releaseFn never called!
            return std::unexpected(BufferError::AllocationFailed);
        }

        auto* block = ::new (raw) BlockType(controlResource, std::forward<ReleaseFn>(releaseFn));
        // Final non-throwing handoff: only now do we move out of owner.
        block->engage(std::move(owner));
        return Buffer{block, logicalView.data(), logicalView.size()};
    }

    [[nodiscard]] bool hasStorage() const noexcept { return m_control != nullptr; }
    [[nodiscard]] std::size_t size() const noexcept { return m_size; }
    [[nodiscard]] bool empty() const noexcept { return m_size == 0; }

    // Borrowed view is strictly tied to an lvalue owner; temporaries are deleted (M07).
    [[nodiscard]] std::span<const std::byte> view() const & noexcept
    {
        return {m_data, m_size};
    }
    std::span<const std::byte> view() const && = delete;
    std::span<const std::byte> view() && = delete;

    // O(1), zero-allocation, non-chaining owning slice within current logical bounds.
    [[nodiscard]] std::expected<Buffer, BufferError> slice(
        std::size_t offset, std::size_t length) const noexcept;

private:
    Buffer(detail::ControlBlock* control, const std::byte* data, std::size_t size) noexcept
        : m_control(control)
        , m_data(data)
        , m_size(size)
    {
    }

    detail::ControlBlock* m_control = nullptr;
    const std::byte* m_data = nullptr;
    std::size_t m_size = 0;
};

} // namespace TianShu::Buffers

#endif
