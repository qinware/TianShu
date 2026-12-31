#ifndef TIANSHU_IO_FILE_MAPPING_HPP
#define TIANSHU_IO_FILE_MAPPING_HPP

#include <tianshu/io/files.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>

namespace TianShu::IO {

namespace detail {
struct MappingState;
struct FileMappingInternalAccess;
} // namespace detail

enum class MappingStability
{
    Unverified,
    ExternalRangeGuaranteed
};

enum class MappingErrc
{
    InvalidRange,
    RangeNotGuaranteed,
    Closed,
    PermissionDenied,
    Unsupported,
    AllocationFailed,
    SystemError
};

struct MappingError
{
    MappingErrc code;
    std::optional<std::int64_t> nativeCode = std::nullopt;
};

struct FileMappingOptions
{
    MappingStability stability = MappingStability::Unverified;
};

// Move-only owning slice keeping the underlying file mapping alive until the last slice drops.
class MappedSlice
{
public:
    MappedSlice(const MappedSlice&) = delete;
    MappedSlice& operator=(const MappedSlice&) = delete;
    MappedSlice(MappedSlice&& other) noexcept;
    MappedSlice& operator=(MappedSlice&&) = delete;
    ~MappedSlice() noexcept;

    [[nodiscard]] bool valid() const noexcept { return m_valid; }
    [[nodiscard]] std::size_t size() const noexcept { return m_size; }
    [[nodiscard]] bool empty() const noexcept { return m_size == 0; }

    // Borrowed view is tied strictly to an lvalue MappedSlice; rvalues are rejected (PAL03, M07).
    [[nodiscard]] std::span<const std::byte> view() const & noexcept
    {
        return m_valid ? std::span<const std::byte>{m_data, m_size} : std::span<const std::byte>{};
    }
    std::span<const std::byte> view() const && = delete;
    std::span<const std::byte> view() && = delete;

private:
    friend class FileMapping;
    MappedSlice(
        std::shared_ptr<detail::MappingState> state,
        const std::byte* data,
        std::size_t size,
        bool valid) noexcept;

    std::shared_ptr<detail::MappingState> m_state;
    const std::byte* m_data = nullptr;
    std::size_t m_size = 0;
    bool m_valid = false;
};

class FileMapping
{
public:
    FileMapping(const FileMapping&) = delete;
    FileMapping& operator=(const FileMapping&) = delete;
    FileMapping(FileMapping&& other) noexcept;
    FileMapping& operator=(FileMapping&&) = delete;
    ~FileMapping() noexcept;

    [[nodiscard]] static std::size_t granularity() noexcept;

    [[nodiscard]] static std::expected<FileMapping, MappingError> mapReadOnly(
        const File& file,
        std::uint64_t offset,
        std::size_t length,
        FileMappingOptions options) noexcept;

    [[nodiscard]] bool isOpen() const noexcept;
    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] std::size_t mappedSpanBytes() const noexcept;

    // Derives an owning slice within [0, size()); rejected once closed (even for zero-length).
    [[nodiscard]] std::expected<MappedSlice, MappingError> slice(
        std::size_t offset, std::size_t length) const noexcept;

    // Stops accepting new slices; underlying unmap executes once the last MappedSlice drops.
    void close() noexcept;

private:
    friend struct detail::FileMappingInternalAccess;
    explicit FileMapping(std::shared_ptr<detail::MappingState> state) noexcept;

    std::shared_ptr<detail::MappingState> m_state;
};

} // namespace TianShu::IO

#endif
