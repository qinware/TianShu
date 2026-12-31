#ifndef TIANSHU_IO_FILE_PUBLICATION_HPP
#define TIANSHU_IO_FILE_PUBLICATION_HPP

// PAL publication component: interface dependency ONLY on IO.Files (never imports IO.Staging or IO.Writer).
#include <tianshu/io/files.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>

namespace TianShu::IO {

namespace detail {
struct FilePublicationState;
struct FilePublicationInternalAccess;
} // namespace detail

enum class PublicationPolicy
{
    CreateNew,
    Replace,
    ReplaceIfUnchangedSinceCreate,
    ReplacePriorReadVersion
};

enum class PublicationStatus
{
    PendingWrite,
    Writing,
    PendingVerify,
    ReadyToCommit,
    Committed,
    NotCommitted,
    Unresolved,
    Abandoned
};

enum class PublicationDurability
{
    NotApplicable,
    Confirmed,
    Unconfirmed,
    Failed
};

enum class PublicationCleanup
{
    NotNeeded,
    Pending,
    Completed,
    Failed,
    OwnershipUncertain
};

enum class PublicationErrc
{
    None,
    InvalidPath,
    InvalidState,
    PermissionDenied,
    AlreadyExists,
    VersionConflict,
    CapabilityUnsupported,
    EvidenceMissing,
    StagingReplaced,
    PendingLimitReached,
    WriteFailed,
    FinishFailed,
    ReceiptLost,
    IoError
};

struct PublicationWriteError
{
    PublicationErrc code = PublicationErrc::None;
    std::optional<std::size_t> accepted = std::nullopt;
    std::optional<std::int64_t> nativeCode = std::nullopt;
};

struct PublicationCapabilities
{
    bool createNewAtomic = false;
    bool replaceAtomic = false;
    bool conditionalVersionReplaceAtomic = false;
    bool directorySyncSupported = false;
};

class FilePublicationReceipt
{
public:
    FilePublicationReceipt(
        PublicationStatus status,
        PublicationErrc error,
        PublicationDurability durability,
        PublicationCleanup cleanup,
        bool rejected = false,
        std::optional<std::int64_t> primaryNative = std::nullopt,
        std::optional<std::int64_t> durabilityNative = std::nullopt,
        std::optional<std::int64_t> cleanupNative = std::nullopt) noexcept
        : m_status(status)
        , m_error(error)
        , m_durability(durability)
        , m_cleanup(cleanup)
        , m_rejected(rejected)
        , m_primaryNative(primaryNative)
        , m_durabilityNative(durabilityNative)
        , m_cleanupNative(cleanupNative)
    {
    }

    [[nodiscard]] PublicationStatus status() const noexcept { return m_status; }
    [[nodiscard]] PublicationErrc error() const noexcept { return m_error; }
    [[nodiscard]] PublicationDurability durability() const noexcept { return m_durability; }
    [[nodiscard]] PublicationCleanup cleanup() const noexcept { return m_cleanup; }
    [[nodiscard]] bool rejected() const noexcept { return m_rejected; }
    [[nodiscard]] std::optional<std::int64_t> primaryNativeCode() const noexcept { return m_primaryNative; }
    [[nodiscard]] std::optional<std::int64_t> durabilityNativeCode() const noexcept { return m_durabilityNative; }
    [[nodiscard]] std::optional<std::int64_t> cleanupNativeCode() const noexcept { return m_cleanupNative; }

private:
    PublicationStatus m_status;
    PublicationErrc m_error;
    PublicationDurability m_durability;
    PublicationCleanup m_cleanup;
    bool m_rejected;
    std::optional<std::int64_t> m_primaryNative;
    std::optional<std::int64_t> m_durabilityNative;
    std::optional<std::int64_t> m_cleanupNative;
};

struct FilePublicationOptions
{
    PublicationPolicy policy = PublicationPolicy::CreateNew;
    std::size_t maxPendingRecords = 64;
};

class FilePublication
{
public:
    FilePublication(const FilePublication&) = delete;
    FilePublication& operator=(const FilePublication&) = delete;
    FilePublication(FilePublication&& other) noexcept;
    FilePublication& operator=(FilePublication&&) = delete;
    ~FilePublication() noexcept;

    [[nodiscard]] static std::expected<PublicationCapabilities, PublicationErrc> queryCapabilities(
        const std::filesystem::path& targetPath) noexcept;

    // By-name publication (CreateNew, Replace, or ReplaceIfUnchangedSinceCreate).
    // Rejects ReplacePriorReadVersion without an explicit bound File&.
    [[nodiscard]] static std::expected<FilePublication, PublicationErrc> create(
        const std::filesystem::path& targetPath,
        FilePublicationOptions options = {}) noexcept;

    // Conditional publication protecting a previously read version bound on priorReadFile.
    [[nodiscard]] static std::expected<FilePublication, PublicationErrc> createForPriorRead(
        const std::filesystem::path& targetPath,
        File& priorReadFile,
        std::size_t maxPendingRecords = 64) noexcept;

    [[nodiscard]] std::expected<std::size_t, PublicationWriteError> writeBytes(
        std::span<const std::byte> data) noexcept;

    [[nodiscard]] std::expected<void, PublicationWriteError> finishWrite() noexcept;

    [[nodiscard]] FilePublicationReceipt verify() noexcept;
    [[nodiscard]] FilePublicationReceipt commit() noexcept;
    [[nodiscard]] FilePublicationReceipt abandon() noexcept;
    [[nodiscard]] FilePublicationReceipt reconcile() noexcept;
    [[nodiscard]] FilePublicationReceipt receipt() const noexcept;

private:
    friend struct detail::FilePublicationInternalAccess;
    explicit FilePublication(std::unique_ptr<detail::FilePublicationState> state) noexcept;

    std::unique_ptr<detail::FilePublicationState> m_state;
};

} // namespace TianShu::IO

#endif
