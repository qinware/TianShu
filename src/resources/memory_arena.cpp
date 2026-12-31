#include <tianshu/memory/arena.hpp>

#include <algorithm>
#include <bit>
#include <limits>
#include <memory>
#include <new>

namespace TianShu::Memory {

Arena::Arena(ArenaOptions options)
    : m_upstream(options.upstream != nullptr ? options.upstream : std::pmr::new_delete_resource())
    , m_blockSize(options.blockSize > 0 ? options.blockSize : 4096)
    , m_maxRetainedBytes(options.maxRetainedBytes)
    , m_identity(std::make_shared<detail::ArenaIdentityToken>())
{
}

Arena::~Arena() noexcept
{
    clearMarks();
    while (m_oversizedTop != nullptr) {
        Block* cur = m_oversizedTop;
        m_oversizedTop = cur->prev;
        releaseBlock(cur);
    }
    while (m_activeTop != nullptr) {
        Block* cur = m_activeTop;
        m_activeTop = cur->prev;
        releaseBlock(cur);
    }
    while (m_retainedHead != nullptr) {
        Block* cur = m_retainedHead;
        m_retainedHead = cur->prev;
        releaseBlock(cur);
    }
    m_retainedBytes = 0;
}

void Arena::releaseBlock(Block* block) noexcept
{
    if (block == nullptr) {
        return;
    }
    std::byte* base = block->base;
    const std::size_t cap = block->capacity;
    const std::size_t align = block->alignment;
    delete block;
    if (base != nullptr && cap > 0) {
        m_upstream->deallocate(base, cap, align);
    }
}

void Arena::retainOrReleaseEmptyBlock(Block* block) noexcept
{
    if (block == nullptr) {
        return;
    }
    block->used = 0;
    if (m_maxRetainedBytes > 0 && block->capacity <= m_maxRetainedBytes - m_retainedBytes) {
        block->prev = m_retainedHead;
        m_retainedHead = block;
        m_retainedBytes += block->capacity;
    } else {
        releaseBlock(block);
    }
}

void Arena::clearMarks() noexcept
{
    while (m_markTop != nullptr) {
        MarkNode* cur = m_markTop;
        m_markTop = cur->prev;
        delete cur;
    }
}

std::expected<std::span<std::byte>, ArenaError> Arena::allocate(
    std::size_t bytes, std::size_t alignment) noexcept
{
    if (alignment == 0 || !std::has_single_bit(alignment)) {
        return std::unexpected(ArenaError::InvalidAlignment);
    }
    if (bytes == 0) {
        // Zero-byte request succeeds after alignment validation without advancing offset.
        static std::byte kEmptySentinel{};
        return std::span<std::byte>{&kEmptySentinel, 0};
    }

    // Fast path: try current active block using std::align (0 upstream calls, P02).
    if (m_activeTop != nullptr && m_activeTop->used <= m_activeTop->capacity) {
        void* ptr = m_activeTop->base + m_activeTop->used;
        std::size_t space = m_activeTop->capacity - m_activeTop->used;
        if (std::align(alignment, bytes, ptr, space) != nullptr) {
            auto* alignedPtr = static_cast<std::byte*>(ptr);
            const auto newUsed = static_cast<std::size_t>(alignedPtr - m_activeTop->base) + bytes;
            m_activeTop->used = newUsed;
            return std::span<std::byte>{alignedPtr, bytes};
        }
    }

    // Oversized allocation: dedicated block (never enters retained empty pool).
    const bool isOversized = (bytes > m_blockSize) || (alignment > m_blockSize);
    if (isOversized) {
        const std::size_t blockAlign = std::max(alignment, alignof(std::max_align_t));
        Block* meta = nullptr;
        void* raw = nullptr;
        try {
            meta = new Block{};
            raw = m_upstream->allocate(bytes, blockAlign);
        } catch (...) {
            delete meta;
            return std::unexpected(ArenaError::AllocationFailed);
        }
        meta->base = static_cast<std::byte*>(raw);
        meta->capacity = bytes;
        meta->alignment = blockAlign;
        meta->used = bytes;
        meta->prev = m_oversizedTop;
        m_oversizedTop = meta;
        return std::span<std::byte>{meta->base, bytes};
    }

    // Check retained empty regular blocks first (X13: reuse retained empty blocks).
    Block** link = &m_retainedHead;
    while (*link != nullptr) {
        Block* candidate = *link;
        void* ptr = candidate->base;
        std::size_t space = candidate->capacity;
        if (std::align(alignment, bytes, ptr, space) != nullptr) {
            *link = candidate->prev;
            m_retainedBytes -= candidate->capacity;
            auto* alignedPtr = static_cast<std::byte*>(ptr);
            candidate->used = static_cast<std::size_t>(alignedPtr - candidate->base) + bytes;
            candidate->prev = m_activeTop;
            m_activeTop = candidate;
            return std::span<std::byte>{alignedPtr, bytes};
        }
        link = &candidate->prev;
    }

    // Allocate a fresh regular block from upstream.
    // On failure, existing blocks, retained pool, and marks remain untouched (X13).
    const std::size_t blockAlign = std::max(alignment, alignof(std::max_align_t));
    Block* meta = nullptr;
    void* raw = nullptr;
    try {
        meta = new Block{};
        raw = m_upstream->allocate(m_blockSize, blockAlign);
    } catch (...) {
        delete meta;
        return std::unexpected(ArenaError::AllocationFailed);
    }

    void* ptr = raw;
    std::size_t space = m_blockSize;
    if (std::align(alignment, bytes, ptr, space) == nullptr) {
        m_upstream->deallocate(raw, m_blockSize, blockAlign);
        delete meta;
        return std::unexpected(ArenaError::SizeOverflow);
    }

    meta->base = static_cast<std::byte*>(raw);
    meta->capacity = m_blockSize;
    meta->alignment = blockAlign;
    auto* alignedPtr = static_cast<std::byte*>(ptr);
    meta->used = static_cast<std::size_t>(alignedPtr - meta->base) + bytes;
    meta->prev = m_activeTop;
    m_activeTop = meta;
    return std::span<std::byte>{alignedPtr, bytes};
}

std::expected<ArenaMark, ArenaError> Arena::mark() noexcept
{
    if (!m_identity || m_nextSequence == std::numeric_limits<std::uint64_t>::max()) {
        return std::unexpected(ArenaError::MarkExhausted);
    }
    MarkNode* node = nullptr;
    try {
        node = new MarkNode{};
    } catch (...) {
        return std::unexpected(ArenaError::AllocationFailed);
    }
    const std::uint64_t seq = m_nextSequence++;
    node->generation = m_generation;
    node->sequence = seq;
    node->activeBlock = m_activeTop;
    node->activeOffset = m_activeTop != nullptr ? m_activeTop->used : 0;
    node->oversizedTop = m_oversizedTop;
    node->prev = m_markTop;
    m_markTop = node;
    return ArenaMark{m_identity, m_generation, seq};
}

std::expected<void, ArenaError> Arena::commit(const ArenaMark& mark) noexcept
{
    auto locked = mark.m_identity.lock();
    if (!locked || locked.get() != m_identity.get() || m_markTop == nullptr) {
        return std::unexpected(ArenaError::InvalidMark);
    }
    if (m_markTop->generation != mark.m_generation || m_markTop->sequence != mark.m_sequence) {
        return std::unexpected(ArenaError::InvalidMark);
    }
    MarkNode* top = m_markTop;
    m_markTop = top->prev;
    delete top;
    return {};
}

std::expected<void, ArenaError> Arena::rewind(const ArenaMark& mark) noexcept
{
    auto locked = mark.m_identity.lock();
    if (!locked || locked.get() != m_identity.get() || m_markTop == nullptr) {
        return std::unexpected(ArenaError::InvalidMark);
    }
    if (m_markTop->generation != mark.m_generation || m_markTop->sequence != mark.m_sequence) {
        return std::unexpected(ArenaError::InvalidMark);
    }

    MarkNode* top = m_markTop;
    m_markTop = top->prev;
    Block* targetBlock = top->activeBlock;
    const std::size_t targetOffset = top->activeOffset;
    Block* targetOversized = top->oversizedTop;
    delete top;

    // Oversized blocks allocated after the mark are immediately returned to upstream.
    while (m_oversizedTop != targetOversized) {
        Block* cur = m_oversizedTop;
        m_oversizedTop = cur->prev;
        releaseBlock(cur);
    }

    // Pop empty regular blocks allocated after the mark, respecting maxRetainedBytes.
    while (m_activeTop != targetBlock) {
        Block* cur = m_activeTop;
        m_activeTop = cur->prev;
        retainOrReleaseEmptyBlock(cur);
    }

    if (m_activeTop != nullptr) {
        m_activeTop->used = targetOffset;
        // If rewinding returned the bottom-most active block to completely empty, retain/release it.
        if (m_activeTop->used == 0 && targetBlock == nullptr) {
            Block* cur = m_activeTop;
            m_activeTop = cur->prev;
            retainOrReleaseEmptyBlock(cur);
        }
    }
    return {};
}

void Arena::reset() noexcept
{
    clearMarks();
    if (m_generation < std::numeric_limits<std::uint64_t>::max()) {
        ++m_generation;
    } else {
        // Exhausted generation: create new identity token if possible, else invalidate permanently.
        try {
            m_identity = std::make_shared<detail::ArenaIdentityToken>();
            m_generation = 1;
        } catch (...) {
            m_identity.reset();
        }
    }

    while (m_oversizedTop != nullptr) {
        Block* cur = m_oversizedTop;
        m_oversizedTop = cur->prev;
        releaseBlock(cur);
    }
    while (m_activeTop != nullptr) {
        Block* cur = m_activeTop;
        m_activeTop = cur->prev;
        retainOrReleaseEmptyBlock(cur);
    }
}

std::size_t Arena::activeBlockCount() const noexcept
{
    std::size_t n = 0;
    for (const Block* p = m_activeTop; p != nullptr; p = p->prev) {
        ++n;
    }
    return n;
}

std::size_t Arena::oversizedBlockCount() const noexcept
{
    std::size_t n = 0;
    for (const Block* p = m_oversizedTop; p != nullptr; p = p->prev) {
        ++n;
    }
    return n;
}

std::size_t Arena::retainedEmptyBytes() const noexcept
{
    return m_retainedBytes;
}

} // namespace TianShu::Memory
