#ifndef TIANSHU_EXAMPLES_IO_MEMORY_READER_HPP
#define TIANSHU_EXAMPLES_IO_MEMORY_READER_HPP

#include <tianshu/buffers.hpp>
#include <tianshu/io/reader.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <span>
#include <utility>

namespace TianShu::IO {

// C04 example adapter: adapts an owning immutable Buffers::Buffer slice to IO::Reader.
// Intentionally kept outside public install targets per deliverables.md (LAYOUT check).
class MemoryReader
{
public:
    MemoryReader(const MemoryReader&) = delete;
    MemoryReader& operator=(const MemoryReader&) = delete;

    MemoryReader(MemoryReader&& other) noexcept
        : m_buffer(std::move(other.m_buffer))
    {
    }

    MemoryReader& operator=(MemoryReader&&) = delete;
    ~MemoryReader() noexcept = default;

    // Exclude implicit construction from borrowed views.
    static std::expected<MemoryReader, ReadError> fromBuffer(std::span<const std::byte>) = delete;

    [[nodiscard]] static std::expected<MemoryReader, ReadError> fromBuffer(
        const Buffers::Buffer& buffer) noexcept
    {
        if (!buffer.hasStorage()) {
            return std::unexpected(ReadError{ReadErrc::InvalidRange});
        }
        auto shared = buffer.slice(0, buffer.size());
        if (!shared) {
            return std::unexpected(ReadError{ReadErrc::SourceFailure});
        }
        return MemoryReader{std::move(*shared)};
    }

    [[nodiscard]] static std::expected<MemoryReader, ReadError> fromBuffer(
        Buffers::Buffer&& buffer) noexcept
    {
        if (!buffer.hasStorage()) {
            return std::unexpected(ReadError{ReadErrc::InvalidRange});
        }
        return MemoryReader{std::move(buffer)};
    }

    [[nodiscard]] bool hasSource() const noexcept { return m_buffer.hasStorage(); }

    [[nodiscard]] std::expected<ReadResult, ReadError> readAt(
        std::uint64_t offset, std::span<std::byte> target) const noexcept
    {
        if (!m_buffer.hasStorage()) {
            return std::unexpected(ReadError{ReadErrc::SourceFailure});
        }
        if (target.size() > std::numeric_limits<std::uint64_t>::max() - offset) {
            return std::unexpected(ReadError{ReadErrc::InvalidRange});
        }
        if (target.empty()) {
            return ReadResult{0, false};
        }

        const auto bytes = m_buffer.view();
        // Compare in 64-bit before narrowing to std::size_t.
        if (offset >= static_cast<std::uint64_t>(bytes.size())) {
            return ReadResult{0, true};
        }

        const auto start = static_cast<std::size_t>(offset);
        const auto remaining = bytes.size() - start;
        const auto count = std::min(remaining, target.size());
        std::memcpy(target.data(), bytes.data() + start, count);
        return ReadResult{count, count == remaining};
    }

private:
    explicit MemoryReader(Buffers::Buffer&& buffer) noexcept
        : m_buffer(std::move(buffer))
    {
    }

    Buffers::Buffer m_buffer;
};

static_assert(Reader<MemoryReader>);
static_assert(Reader<const MemoryReader>);

} // namespace TianShu::IO

#endif
