#ifndef TIANSHU_MEMORY_ARENA_HPP
#define TIANSHU_MEMORY_ARENA_HPP

// Independent checkpointing arena: ZERO budget or diagnostics fields/branches (P07).
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <memory_resource>
#include <span>

namespace TianShu::Memory {

namespace detail {
struct ArenaIdentityToken {};
} // namespace detail

enum class ArenaError
{
    InvalidAlignment,
    SizeOverflow,
    AllocationFailed,
    InvalidMark,
    MarkExhausted
};

// Copyable non-owning checkpoint credential; any single copy consumed invalidates all copies.
// Uses weak instance token so same-address Arena reconstruction rejects stale marks (X02).
class ArenaMark
{
public:
    ArenaMark() noexcept = default;
    ArenaMark(const ArenaMark&) noexcept = default;
    ArenaMark& operator=(const ArenaMark&) noexcept = default;
    ArenaMark(ArenaMark&&) noexcept = default;
    ArenaMark& operator=(ArenaMark&&) noexcept = default;
    ~ArenaMark() noexcept = default;

    [[nodiscard]] bool valid() const noexcept { return !m_identity.expired() && m_sequence != 0; }

private:
    friend class Arena;
    ArenaMark(
        std::weak_ptr<detail::ArenaIdentityToken> identity,
        std::uint64_t generation,
        std::uint64_t sequence) noexcept
        : m_identity(std::move(identity))
        , m_generation(generation)
        , m_sequence(sequence)
    {
    }

    std::weak_ptr<detail::ArenaIdentityToken> m_identity;
    std::uint64_t m_generation = 0;
    std::uint64_t m_sequence = 0;
};

struct ArenaOptions
{
    std::pmr::memory_resource* upstream = std::pmr::new_delete_resource();
    std::size_t blockSize = 4096;
    std::size_t maxRetainedBytes = 0;
};

class Arena
{
public:
    explicit Arena(ArenaOptions options = {});

    Arena(const Arena&) = delete;
    Arena& operator=(const Arena&) = delete;
    Arena(Arena&&) = delete;
    Arena& operator=(Arena&&) = delete;
    ~Arena() noexcept;

    [[nodiscard]] std::expected<std::span<std::byte>, ArenaError> allocate(
        std::size_t bytes, std::size_t alignment = alignof(std::max_align_t)) noexcept;

    [[nodiscard]] std::expected<ArenaMark, ArenaError> mark() noexcept;
    [[nodiscard]] std::expected<void, ArenaError> commit(const ArenaMark& mark) noexcept;
    [[nodiscard]] std::expected<void, ArenaError> rewind(const ArenaMark& mark) noexcept;

    void reset() noexcept;

    [[nodiscard]] std::size_t activeBlockCount() const noexcept;
    [[nodiscard]] std::size_t oversizedBlockCount() const noexcept;
    [[nodiscard]] std::size_t retainedEmptyBytes() const noexcept;

private:
    struct Block
    {
        std::byte* base = nullptr;
        std::size_t capacity = 0;
        std::size_t alignment = alignof(std::max_align_t);
        std::size_t used = 0;
        Block* prev = nullptr;
    };

    struct MarkNode
    {
        std::uint64_t generation = 0;
        std::uint64_t sequence = 0;
        Block* activeBlock = nullptr;
        std::size_t activeOffset = 0;
        Block* oversizedTop = nullptr;
        MarkNode* prev = nullptr;
    };

    void releaseBlock(Block* block) noexcept;
    void retainOrReleaseEmptyBlock(Block* block) noexcept;
    void clearMarks() noexcept;

    std::pmr::memory_resource* m_upstream = nullptr;
    std::size_t m_blockSize = 4096;
    std::size_t m_maxRetainedBytes = 0;
    std::shared_ptr<detail::ArenaIdentityToken> m_identity;
    std::uint64_t m_generation = 1;
    std::uint64_t m_nextSequence = 1;

    Block* m_activeTop = nullptr;
    Block* m_oversizedTop = nullptr;
    Block* m_retainedHead = nullptr;
    std::size_t m_retainedBytes = 0;
    MarkNode* m_markTop = nullptr;
};

} // namespace TianShu::Memory

#endif
