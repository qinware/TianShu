#ifndef TIANSHU_IO_FILE_STAGING_HPP
#define TIANSHU_IO_FILE_STAGING_HPP

// A09: IO.FileStaging interface depends ONLY on IO.Staging and IO.Writer!
// Must NEVER include <tianshu/io/file_publication.hpp> or <tianshu/io/files.hpp>!
#include <tianshu/io/staging.hpp>
#include <tianshu/io/writer.hpp>

#include <cstddef>
#include <expected>
#include <filesystem>
#include <memory>
#include <span>
#include <type_traits>

namespace TianShu::IO {

enum class FileStagingPolicy
{
    CreateNew,
    Replace,
    ReplaceIfUnchangedSinceCreate,
    // Explicitly rejected on path-only FileStaging::create (must use IO.Files + IO.FilePublication).
    ReplacePriorReadVersion
};

enum class FileStagingCreateErrc
{
    InvalidPath,
    PermissionDenied,
    PriorReadRequiresFileHandle,
    PendingLimitReached,
    IoError
};

// Opaque writer borrowed inside FileStaging::withWriter(f); exposes NO File or FilePublication types.
class FileStagingWriter
{
public:
    FileStagingWriter(const FileStagingWriter&) = delete;
    FileStagingWriter& operator=(const FileStagingWriter&) = delete;
    FileStagingWriter(FileStagingWriter&&) = delete;
    FileStagingWriter& operator=(FileStagingWriter&&) = delete;
    ~FileStagingWriter() noexcept = default;

    [[nodiscard]] std::expected<std::size_t, WriteError> write(
        std::span<const std::byte> source) noexcept;

    [[nodiscard]] std::expected<void, WriteError> finish() noexcept;

private:
    friend class FileStaging;
    struct Impl;
    explicit FileStagingWriter(Impl* impl) noexcept
        : m_impl(impl)
    {
    }

    Impl* m_impl = nullptr;
};

static_assert(Writer<FileStagingWriter>);

// Storage-neutral Staging adapter backed privately by IO.FilePublication.
// Stable address (non-copyable/non-movable); transferred via std::unique_ptr<FileStaging>.
class FileStaging
{
public:
    FileStaging(const FileStaging&) = delete;
    FileStaging& operator=(const FileStaging&) = delete;
    FileStaging(FileStaging&&) = delete;
    FileStaging& operator=(FileStaging&&) = delete;
    ~FileStaging() noexcept;

    [[nodiscard]] static std::expected<std::unique_ptr<FileStaging>, FileStagingCreateErrc> create(
        const std::filesystem::path& targetPath,
        FileStagingPolicy policy = FileStagingPolicy::CreateNew) noexcept;

    template<class Fn>
        requires requires(Fn& f, FileStagingWriter& w) {
            { f(w) } -> std::same_as<bool>;
        }
    [[nodiscard]] CommitReceipt withWriter(Fn& callback) noexcept
    {
        FileStagingWriter* writer = beginWriteBorrow();
        if (writer == nullptr) {
            return CommitReceipt::rejected(receipt(), StagingFailureReason::InvalidState);
        }

        bool ok = false;
        bool threw = false;
        try {
            ok = callback(*writer);
        } catch (...) {
            threw = true;
            ok = false;
        }
        return endWriteBorrow(ok, threw);
    }

    [[nodiscard]] CommitReceipt verify() noexcept;
    [[nodiscard]] CommitReceipt commit() noexcept;
    [[nodiscard]] CommitReceipt abandon() noexcept;
    [[nodiscard]] CommitReceipt reconcile() noexcept;
    [[nodiscard]] CommitReceipt receipt() const noexcept;

private:
    struct Impl;
    explicit FileStaging(std::unique_ptr<Impl> impl) noexcept;

    FileStagingWriter* beginWriteBorrow() noexcept;
    CommitReceipt endWriteBorrow(bool callbackReturnedTrue, bool callbackThrew) noexcept;

    std::unique_ptr<Impl> m_impl;
};

static_assert(Staging<FileStaging>);

} // namespace TianShu::IO

#endif
