#include <tianshu/buffers.hpp>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <limits>
#include <memory_resource>
#include <new>

namespace TianShu::Buffers {
namespace {

struct CopiedControlBlock final : detail::ControlBlock
{
    std::pmr::memory_resource* resource = nullptr;
    std::size_t totalBytes = 0;
    std::size_t totalAlign = alignof(CopiedControlBlock);

    static void destroySelf(detail::ControlBlock* base) noexcept
    {
        auto* self = static_cast<CopiedControlBlock*>(base);
        auto* res = self->resource;
        const auto bytes = self->totalBytes;
        const auto align = self->totalAlign;
        self->~CopiedControlBlock();
        res->deallocate(self, bytes, align);
    }
};

} // namespace

Buffer::~Buffer() noexcept
{
    if (m_control != nullptr) {
        m_control->release();
        m_control = nullptr;
        m_data = nullptr;
        m_size = 0;
    }
}

Buffer::Buffer(const Buffer& other) noexcept
    : m_control(other.m_control)
    , m_data(other.m_data)
    , m_size(other.m_size)
{
    if (m_control != nullptr) {
        if (!m_control->tryAddRef()) {
            // Refcount cannot wrap; degrade safely to empty rather than corrupting lifetime.
            m_control = nullptr;
            m_data = nullptr;
            m_size = 0;
        }
    }
}

Buffer& Buffer::operator=(const Buffer& other) noexcept
{
    if (this == &other) {
        return *this;
    }
    detail::ControlBlock* nextControl = other.m_control;
    const std::byte* nextData = other.m_data;
    std::size_t nextSize = other.m_size;
    if (nextControl != nullptr && !nextControl->tryAddRef()) {
        nextControl = nullptr;
        nextData = nullptr;
        nextSize = 0;
    }
    if (m_control != nullptr) {
        m_control->release();
    }
    m_control = nextControl;
    m_data = nextData;
    m_size = nextSize;
    return *this;
}

Buffer::Buffer(Buffer&& other) noexcept
    : m_control(other.m_control)
    , m_data(other.m_data)
    , m_size(other.m_size)
{
    other.m_control = nullptr;
    other.m_data = nullptr;
    other.m_size = 0;
}

Buffer& Buffer::operator=(Buffer&& other) noexcept
{
    if (this == &other) {
        return *this;
    }
    if (m_control != nullptr) {
        m_control->release();
    }
    m_control = other.m_control;
    m_data = other.m_data;
    m_size = other.m_size;
    other.m_control = nullptr;
    other.m_data = nullptr;
    other.m_size = 0;
    return *this;
}

std::expected<Buffer, BufferError> Buffer::copyFrom(
    std::span<const std::byte> source,
    std::pmr::memory_resource* resource) noexcept
{
    if (resource == nullptr) {
        return std::unexpected(BufferError::InvalidArgument);
    }

    constexpr std::size_t headerSize = sizeof(CopiedControlBlock);
    constexpr std::size_t headerAlign = alignof(CopiedControlBlock);
    if (source.size() > std::numeric_limits<std::size_t>::max() - headerSize) {
        return std::unexpected(BufferError::InvalidRange);
    }
    const std::size_t totalBytes = headerSize + source.size();

    void* raw = nullptr;
    try {
        raw = resource->allocate(totalBytes, headerAlign);
    } catch (...) {
        return std::unexpected(BufferError::AllocationFailed);
    }

    auto* block = ::new (raw) CopiedControlBlock{};
    block->destroy = &CopiedControlBlock::destroySelf;
    block->resource = resource;
    block->totalBytes = totalBytes;
    block->totalAlign = headerAlign;

    auto* payload = reinterpret_cast<std::byte*>(block) + headerSize;
    if (!source.empty()) {
        std::memcpy(payload, source.data(), source.size());
    }
    return Buffer{block, payload, source.size()};
}

std::expected<Buffer, BufferError> Buffer::slice(
    std::size_t offset, std::size_t length) const noexcept
{
    if (m_control == nullptr) {
        return std::unexpected(BufferError::EmptyOwner);
    }
    if (offset > m_size || length > m_size - offset) {
        return std::unexpected(BufferError::InvalidRange);
    }
    if (!m_control->tryAddRef()) {
        return std::unexpected(BufferError::RefCountOverflow);
    }
    // Directly flatten onto underlying control block (O(1) depth, zero alloc, zero copy).
    return Buffer{m_control, m_data + offset, length};
}

} // namespace TianShu::Buffers
