#include <tianshu/io/file_reader.hpp>
#include <tianshu/io/files.hpp>

#include <atomic>
#include <cstdint>
#include <limits>
#include <mutex>
#include <optional>
#include <utility>

namespace TianShu::IO {
namespace {

FileReaderOpenErrc mapOpenErrc(FileErrc errc) noexcept
{
    switch (errc) {
    case FileErrc::InvalidPath:
        return FileReaderOpenErrc::InvalidPath;
    case FileErrc::NotFound:
        return FileReaderOpenErrc::NotFound;
    case FileErrc::PermissionDenied:
        return FileReaderOpenErrc::PermissionDenied;
    case FileErrc::Unsupported:
        return FileReaderOpenErrc::Unsupported;
    default:
        return FileReaderOpenErrc::IoError;
    }
}

ReadErrc mapReadErrc(FileErrc errc) noexcept
{
    switch (errc) {
    case FileErrc::InvalidRange:
        return ReadErrc::InvalidRange;
    case FileErrc::PermissionDenied:
        return ReadErrc::PermissionDenied;
    default:
        return ReadErrc::SourceFailure;
    }
}

} // namespace

struct FileReader::Impl
{
    mutable std::mutex mutex;
    std::optional<File> file;
    bool closing = false;
    std::uint64_t inFlight = 0;

    explicit Impl(File&& f) noexcept
        : file(std::move(f))
    {
    }

    ~Impl() noexcept
    {
        if (file.has_value()) {
            (void)file->close();
        }
    }
};

FileReader::FileReader(std::shared_ptr<Impl> impl) noexcept
    : m_impl(std::move(impl))
{
}

FileReader::FileReader(FileReader&& other) noexcept
    : m_impl(std::move(other.m_impl))
{
}

FileReader::~FileReader() noexcept
{
    close();
}

std::expected<FileReader, FileReaderOpenError> FileReader::open(
    const std::filesystem::path& path, FileReaderOptions options) noexcept
{
    FileOpenOptions fopt;
    fopt.access = FileAccessMode::ReadOnly;
    fopt.creation = FileCreationMode::OpenExisting;
    fopt.links = options.followLinks ? FileLinkPolicy::Follow : FileLinkPolicy::NoFollow;

    auto opened = File::open(path, fopt);
    if (!opened) {
        return std::unexpected(FileReaderOpenError{
            mapOpenErrc(opened.error().code), opened.error().nativeCode});
    }

    try {
        auto impl = std::make_shared<Impl>(std::move(*opened));
        return FileReader{std::move(impl)};
    } catch (...) {
        return std::unexpected(FileReaderOpenError{FileReaderOpenErrc::IoError});
    }
}

bool FileReader::isOpen() const noexcept
{
    if (!m_impl) {
        return false;
    }
    std::scoped_lock lock{m_impl->mutex};
    return !m_impl->closing && m_impl->file.has_value() && m_impl->file->isOpen();
}

void FileReader::close() noexcept
{
    if (!m_impl) {
        return;
    }
    std::optional<File> toClose;
    {
        std::scoped_lock lock{m_impl->mutex};
        m_impl->closing = true;
        if (m_impl->inFlight == 0 && m_impl->file.has_value()) {
            toClose.emplace(std::move(*m_impl->file));
            m_impl->file.reset();
        }
    }
    if (toClose.has_value()) {
        (void)toClose->close();
    }
}

std::expected<ReadResult, ReadError> FileReader::readAt(
    std::uint64_t offset, std::span<std::byte> target) const noexcept
{
    if (target.size() > std::numeric_limits<std::uint64_t>::max() - offset) {
        return std::unexpected(ReadError{ReadErrc::InvalidRange});
    }
    if (!m_impl) {
        return std::unexpected(ReadError{ReadErrc::SourceFailure});
    }
    if (target.empty()) {
        std::scoped_lock lock{m_impl->mutex};
        if (m_impl->closing || !m_impl->file.has_value()) {
            return std::unexpected(ReadError{ReadErrc::SourceFailure});
        }
        return ReadResult{0, false};
    }

    const File* filePtr = nullptr;
    {
        std::scoped_lock lock{m_impl->mutex};
        if (m_impl->closing || !m_impl->file.has_value()) {
            return std::unexpected(ReadError{ReadErrc::SourceFailure});
        }
        ++m_impl->inFlight;
        filePtr = &(*m_impl->file);
    }

    const auto res = filePtr->readAt(offset, target);

    std::optional<File> deferredClose;
    {
        std::scoped_lock lock{m_impl->mutex};
        --m_impl->inFlight;
        if (m_impl->closing && m_impl->inFlight == 0 && m_impl->file.has_value()) {
            deferredClose.emplace(std::move(*m_impl->file));
            m_impl->file.reset();
        }
    }
    if (deferredClose.has_value()) {
        (void)deferredClose->close();
    }

    if (!res) {
        return std::unexpected(ReadError{mapReadErrc(res.error().code), res.error().nativeCode});
    }
    return ReadResult{res->count, res->end};
}

} // namespace TianShu::IO
