#ifndef TIANSHU_IO_FILES_HPP
#define TIANSHU_IO_FILES_HPP

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>

namespace TianShu::IO {

namespace detail {
struct FileState;
struct FileInternalAccess;
} // namespace detail

enum class FileAccessMode
{
    ReadOnly,
    WriteOnly,
    ReadWrite
};

enum class FileCreationMode
{
    OpenExisting,
    CreateNew,
    OpenOrCreate,
    TruncateExisting
};

enum class FileLinkPolicy
{
    Follow,
    NoFollow
};

struct FileOpenOptions
{
    FileAccessMode access = FileAccessMode::ReadOnly;
    FileCreationMode creation = FileCreationMode::OpenExisting;
    FileLinkPolicy links = FileLinkPolicy::NoFollow;
};

enum class FileErrc
{
    InvalidPath,
    InvalidRange,
    NotFound,
    AlreadyExists,
    PermissionDenied,
    IdentityMismatch,
    DomainIncompatible,
    ObservationAlreadyBound,
    ObservationNotBound,
    Busy,
    Unsupported,
    Closed,
    IoError
};

struct FileError
{
    FileErrc code;
    std::optional<std::int64_t> nativeCode = std::nullopt;
};

struct FileReadResult
{
    std::size_t count = 0;
    bool end = false;
};

struct FileWriteResult
{
    std::size_t accepted = 0;
};

struct FileWriteError
{
    FileErrc code;
    std::optional<std::size_t> accepted = std::nullopt;
    std::optional<std::int64_t> nativeCode = std::nullopt;
};

enum class HandleDisposition
{
    Consumed,
    StillOwned,
    DispositionUncertain
};

class FileCloseResult
{
public:
    constexpr FileCloseResult(
        HandleDisposition disposition,
        bool inUse,
        std::optional<FileError> error) noexcept
        : m_disposition(disposition)
        , m_inUse(inUse)
        , m_error(error)
    {
    }

    [[nodiscard]] constexpr HandleDisposition disposition() const noexcept { return m_disposition; }
    [[nodiscard]] constexpr bool inUse() const noexcept { return m_inUse; }
    [[nodiscard]] constexpr const std::optional<FileError>& error() const noexcept { return m_error; }
    [[nodiscard]] constexpr bool ok() const noexcept { return !m_inUse && !m_error.has_value(); }

private:
    HandleDisposition m_disposition;
    bool m_inUse;
    std::optional<FileError> m_error;
};

// Identity of an opened file object within a platform comparison domain.
// Cannot be fabricated from arbitrary paths or raw integers.
class FileIdentity
{
public:
    [[nodiscard]] constexpr bool isValid() const noexcept { return m_valid; }
    [[nodiscard]] constexpr bool compatibleDomain(const FileIdentity& other) const noexcept
    {
        return m_valid && other.m_valid && m_domain == other.m_domain;
    }
    [[nodiscard]] constexpr bool operator==(const FileIdentity& other) const noexcept
    {
        return m_valid && other.m_valid && m_domain == other.m_domain && m_object == other.m_object;
    }

private:
    friend class File;
    friend struct detail::FileInternalAccess;

    constexpr FileIdentity(std::uint64_t domain, std::uint64_t object) noexcept
        : m_domain(domain)
        , m_object(object)
        , m_valid(true)
    {
    }

    std::uint64_t m_domain = 0;
    std::uint64_t m_object = 0;
    bool m_valid = false;
};

// Version evidence bound to a File's control state prior to reading for conditional publication.
class FileVersionEvidence
{
public:
    [[nodiscard]] constexpr bool isValid() const noexcept { return m_valid; }
    [[nodiscard]] constexpr std::uint64_t size() const noexcept { return m_size; }
    [[nodiscard]] constexpr bool operator==(const FileVersionEvidence&) const noexcept = default;

private:
    friend class File;
    friend struct detail::FileInternalAccess;

    std::uint64_t m_domain = 0;
    std::uint64_t m_object = 0;
    std::uint64_t m_size = 0;
    std::int64_t m_mtimeSec = 0;
    std::int64_t m_mtimeNsec = 0;
    std::int64_t m_ctimeSec = 0;
    std::int64_t m_ctimeNsec = 0;
    std::uint64_t m_observationToken = 0;
    bool m_valid = false;
};

class File
{
public:
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    File(File&& other) noexcept;
    File& operator=(File&&) = delete;
    ~File() noexcept;

    [[nodiscard]] static std::expected<File, FileError> open(
        const std::filesystem::path& path,
        FileOpenOptions options = {}) noexcept;

    // Non-destructively opens candidate path, verifies same object identity as referenceOwner
    // within a compatible comparison domain before delivering or truncating.
    [[nodiscard]] static std::expected<File, FileError> openVerified(
        const std::filesystem::path& path,
        const File& referenceOwner,
        FileOpenOptions options = {}) noexcept;

    [[nodiscard]] bool isOpen() const noexcept;
    [[nodiscard]] std::expected<FileIdentity, FileError> identity() const noexcept;
    [[nodiscard]] std::expected<std::uint64_t, FileError> size() const noexcept;

    // Positional I/O without modifying any sequential cursor and without importing IO.Reader/Writer.
    [[nodiscard]] std::expected<FileReadResult, FileError> readAt(
        std::uint64_t offset, std::span<std::byte> target) const noexcept;

    [[nodiscard]] std::expected<FileWriteResult, FileWriteError> writeAt(
        std::uint64_t offset, std::span<const std::byte> source) noexcept;

    // Single-slot publication observation bound to this File's control state (M10).
    [[nodiscard]] std::expected<FileVersionEvidence, FileError> bindPublicationObservation() noexcept;
    [[nodiscard]] std::expected<bool, FileError> recheckPublicationObservation() const noexcept;
    [[nodiscard]] std::expected<void, FileError> releasePublicationObservation() noexcept;
    [[nodiscard]] bool hasBoundPublicationObservation() const noexcept;

    [[nodiscard]] FileCloseResult close() noexcept;

private:
    friend struct detail::FileInternalAccess;
    explicit File(std::shared_ptr<detail::FileState> state) noexcept;

    std::shared_ptr<detail::FileState> m_state;
};

} // namespace TianShu::IO

#endif
