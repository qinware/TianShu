#include "files_internal.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <fcntl.h>
#include <limits>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

namespace TianShu::IO {
namespace {

FileErrc mapErrno(int err) noexcept
{
    switch (err) {
    case ENOENT:
        return FileErrc::NotFound;
    case EEXIST:
        return FileErrc::AlreadyExists;
    case EACCES:
    case EPERM:
    case EROFS:
        return FileErrc::PermissionDenied;
    case EOVERFLOW:
    case EINVAL:
    case EFBIG:
        return FileErrc::InvalidRange;
    case ENOTSUP:
#if defined(EOPNOTSUPP) && (EOPNOTSUPP != ENOTSUP)
    case EOPNOTSUPP:
#endif
    case ENOSYS:
        return FileErrc::Unsupported;
    default:
        return FileErrc::IoError;
    }
}

bool hasEmbeddedNul(const std::filesystem::path& path) noexcept
{
    const auto& native = path.native();
    return native.empty() || native.find('\0') != std::string::npos;
}

int buildOpenFlags(FileOpenOptions options, bool suppressTruncate) noexcept
{
    unsigned flags = static_cast<unsigned>(O_CLOEXEC);
    switch (options.access) {
    case FileAccessMode::ReadOnly:
        flags |= static_cast<unsigned>(O_RDONLY);
        break;
    case FileAccessMode::WriteOnly:
        flags |= static_cast<unsigned>(O_WRONLY);
        break;
    case FileAccessMode::ReadWrite:
        flags |= static_cast<unsigned>(O_RDWR);
        break;
    }

    switch (options.creation) {
    case FileCreationMode::OpenExisting:
        break;
    case FileCreationMode::CreateNew:
        flags |= static_cast<unsigned>(O_CREAT) | static_cast<unsigned>(O_EXCL);
        break;
    case FileCreationMode::OpenOrCreate:
        flags |= static_cast<unsigned>(O_CREAT);
        break;
    case FileCreationMode::TruncateExisting:
        if (!suppressTruncate) {
            flags |= static_cast<unsigned>(O_TRUNC);
        }
        break;
    }

    if (options.links == FileLinkPolicy::NoFollow) {
        flags |= static_cast<unsigned>(O_NOFOLLOW);
    }
    return static_cast<int>(flags);
}

std::expected<struct stat, FileError> statFd(int fd) noexcept
{
    struct stat st{};
    if (::fstat(fd, &st) != 0) {
        const int err = errno;
        return std::unexpected(FileError{mapErrno(err), err});
    }
    return st;
}

FileVersionEvidence evidenceFromStat(const struct stat& st, std::uint64_t token) noexcept
{
    return detail::FileInternalAccess::makeEvidence(
        static_cast<std::uint64_t>(st.st_dev),
        static_cast<std::uint64_t>(st.st_ino),
        st.st_size >= 0 ? static_cast<std::uint64_t>(st.st_size) : 0,
        static_cast<std::int64_t>(st.st_mtim.tv_sec),
        static_cast<std::int64_t>(st.st_mtim.tv_nsec),
        static_cast<std::int64_t>(st.st_ctim.tv_sec),
        static_cast<std::int64_t>(st.st_ctim.tv_nsec),
        token);
}

} // namespace

File::File(std::shared_ptr<detail::FileState> state) noexcept
    : m_state(std::move(state))
{
}

File::File(File&& other) noexcept
    : m_state(std::move(other.m_state))
{
}

File::~File() noexcept
{
    if (m_state) {
        (void)close();
    }
}

std::expected<File, FileError> File::open(
    const std::filesystem::path& path, FileOpenOptions options) noexcept
{
    if (hasEmbeddedNul(path)) {
        return std::unexpected(FileError{FileErrc::InvalidPath});
    }

    const int flags = buildOpenFlags(options, /*suppressTruncate=*/false);
    int fd = -1;
    do {
        fd = ::open(path.c_str(), flags, mode_t{0644});
    } while (fd < 0 && errno == EINTR);

    if (fd < 0) {
        const int err = errno;
        return std::unexpected(FileError{mapErrno(err), err});
    }

    // Verify opened object is a regular file or valid stat-able fd.
    struct stat st{};
    if (::fstat(fd, &st) != 0) {
        const int err = errno;
        ::close(fd);
        return std::unexpected(FileError{mapErrno(err), err});
    }

    try {
        auto state = std::make_shared<detail::FileState>();
        state->fd = fd;
        return File{std::move(state)};
    } catch (...) {
        ::close(fd);
        return std::unexpected(FileError{FileErrc::IoError});
    }
}

std::expected<File, FileError> File::openVerified(
    const std::filesystem::path& path,
    const File& referenceOwner,
    FileOpenOptions options) noexcept
{
    if (hasEmbeddedNul(path)) {
        return std::unexpected(FileError{FileErrc::InvalidPath});
    }
    if (options.creation == FileCreationMode::CreateNew) {
        return std::unexpected(FileError{FileErrc::InvalidRange});
    }

    const auto expectedId = referenceOwner.identity();
    if (!expectedId) {
        return std::unexpected(expectedId.error());
    }

    // Open NON-DESTRUCTIVELY first: never truncate before verifying identity on the opened fd!
    const int flags = buildOpenFlags(options, /*suppressTruncate=*/true);
    int fd = -1;
    do {
        fd = ::open(path.c_str(), flags, mode_t{0644});
    } while (fd < 0 && errno == EINTR);

    if (fd < 0) {
        const int err = errno;
        return std::unexpected(FileError{mapErrno(err), err});
    }

    const auto st = statFd(fd);
    if (!st) {
        ::close(fd);
        return std::unexpected(st.error());
    }

    const auto candidateId = detail::FileInternalAccess::makeIdentity(
        static_cast<std::uint64_t>(st->st_dev), static_cast<std::uint64_t>(st->st_ino));
    if (!expectedId->compatibleDomain(candidateId)) {
        ::close(fd);
        return std::unexpected(FileError{FileErrc::DomainIncompatible});
    }
    if (!(*expectedId == candidateId)) {
        ::close(fd);
        return std::unexpected(FileError{FileErrc::IdentityMismatch});
    }

    // Only after identity is verified on the opened fd may TruncateExisting take effect.
    if (options.creation == FileCreationMode::TruncateExisting) {
        int rc = 0;
        do {
            rc = ::ftruncate(fd, 0);
        } while (rc != 0 && errno == EINTR);
        if (rc != 0) {
            const int err = errno;
            ::close(fd);
            return std::unexpected(FileError{mapErrno(err), err});
        }
    }

    try {
        auto state = std::make_shared<detail::FileState>();
        state->fd = fd;
        return File{std::move(state)};
    } catch (...) {
        ::close(fd);
        return std::unexpected(FileError{FileErrc::IoError});
    }
}

bool File::isOpen() const noexcept
{
    if (!m_state) {
        return false;
    }
    std::scoped_lock lock{m_state->mutex};
    return !m_state->closed && m_state->fd >= 0;
}

std::expected<FileIdentity, FileError> File::identity() const noexcept
{
    if (!m_state) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    int fd = -1;
    {
        std::scoped_lock lock{m_state->mutex};
        if (m_state->closed || m_state->fd < 0) {
            return std::unexpected(FileError{FileErrc::Closed});
        }
        fd = m_state->fd;
        ++m_state->activeOps;
    }

    const auto st = statFd(fd);
    {
        std::scoped_lock lock{m_state->mutex};
        --m_state->activeOps;
    }
    if (!st) {
        return std::unexpected(st.error());
    }
    return detail::FileInternalAccess::makeIdentity(
        static_cast<std::uint64_t>(st->st_dev), static_cast<std::uint64_t>(st->st_ino));
}

std::expected<std::uint64_t, FileError> File::size() const noexcept
{
    if (!m_state) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    int fd = -1;
    {
        std::scoped_lock lock{m_state->mutex};
        if (m_state->closed || m_state->fd < 0) {
            return std::unexpected(FileError{FileErrc::Closed});
        }
        fd = m_state->fd;
        ++m_state->activeOps;
    }

    const auto st = statFd(fd);
    {
        std::scoped_lock lock{m_state->mutex};
        --m_state->activeOps;
    }
    if (!st) {
        return std::unexpected(st.error());
    }
    if (st->st_size < 0) {
        return std::unexpected(FileError{FileErrc::IoError});
    }
    return static_cast<std::uint64_t>(st->st_size);
}

std::expected<FileReadResult, FileError> File::readAt(
    std::uint64_t offset, std::span<std::byte> target) const noexcept
{
    if (target.size() > std::numeric_limits<std::uint64_t>::max() - offset) {
        return std::unexpected(FileError{FileErrc::InvalidRange});
    }
    if (!m_state) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    if (target.empty()) {
        std::scoped_lock lock{m_state->mutex};
        if (m_state->closed || m_state->fd < 0) {
            return std::unexpected(FileError{FileErrc::Closed});
        }
        return FileReadResult{0, false};
    }

    if (offset > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max())) {
        return std::unexpected(FileError{FileErrc::InvalidRange});
    }
    const std::size_t reqSize = std::min<std::size_t>(
        target.size(), static_cast<std::size_t>(std::numeric_limits<ssize_t>::max()));

    int fd = -1;
    {
        std::scoped_lock lock{m_state->mutex};
        if (m_state->closed || m_state->fd < 0) {
            return std::unexpected(FileError{FileErrc::Closed});
        }
        fd = m_state->fd;
        ++m_state->activeOps;
    }

    ssize_t n = 0;
    do {
        n = ::pread(fd, target.data(), reqSize, static_cast<off_t>(offset));
    } while (n < 0 && errno == EINTR);
    const int savedErrno = errno;

    {
        std::scoped_lock lock{m_state->mutex};
        --m_state->activeOps;
    }

    if (n < 0) {
        return std::unexpected(FileError{mapErrno(savedErrno), savedErrno});
    }
    if (n == 0) {
        return FileReadResult{0, true};
    }
    return FileReadResult{static_cast<std::size_t>(n), false};
}

std::expected<FileWriteResult, FileWriteError> File::writeAt(
    std::uint64_t offset, std::span<const std::byte> source) noexcept
{
    if (source.size() > std::numeric_limits<std::uint64_t>::max() - offset) {
        return std::unexpected(FileWriteError{FileErrc::InvalidRange, std::size_t{0}, std::nullopt});
    }
    if (!m_state) {
        return std::unexpected(FileWriteError{FileErrc::Closed, std::size_t{0}, std::nullopt});
    }
    if (source.empty()) {
        std::scoped_lock lock{m_state->mutex};
        if (m_state->closed || m_state->fd < 0) {
            return std::unexpected(FileWriteError{FileErrc::Closed, std::size_t{0}, std::nullopt});
        }
        return FileWriteResult{0};
    }
    if (offset > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max())) {
        return std::unexpected(FileWriteError{FileErrc::InvalidRange, std::size_t{0}, std::nullopt});
    }
    const std::size_t reqSize = std::min<std::size_t>(
        source.size(), static_cast<std::size_t>(std::numeric_limits<ssize_t>::max()));

    int fd = -1;
    {
        std::scoped_lock lock{m_state->mutex};
        if (m_state->closed || m_state->fd < 0) {
            return std::unexpected(FileWriteError{FileErrc::Closed, std::size_t{0}, std::nullopt});
        }
        fd = m_state->fd;
        ++m_state->activeOps;
    }

    ssize_t n = 0;
    do {
        n = ::pwrite(fd, source.data(), reqSize, static_cast<off_t>(offset));
    } while (n < 0 && errno == EINTR);
    const int savedErrno = errno;

    {
        std::scoped_lock lock{m_state->mutex};
        --m_state->activeOps;
    }

    if (n < 0) {
        // On EIO / unknown write failure, progress is unknown (std::nullopt); on EBADF/EACCES/EINVAL before write, 0.
        std::optional<std::size_t> accepted = std::nullopt;
        if (savedErrno == EBADF || savedErrno == EACCES || savedErrno == EPERM || savedErrno == EINVAL) {
            accepted = std::size_t{0};
        }
        return std::unexpected(FileWriteError{mapErrno(savedErrno), accepted, savedErrno});
    }
    return FileWriteResult{static_cast<std::size_t>(n)};
}

std::expected<FileVersionEvidence, FileError> File::bindPublicationObservation() noexcept
{
    if (!m_state) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    std::scoped_lock lock{m_state->mutex};
    if (m_state->closed || m_state->fd < 0) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    // M10: single active observation per File control state; refuse overwrite!
    if (m_state->observationBound) {
        return std::unexpected(FileError{FileErrc::ObservationAlreadyBound});
    }
    const auto st = statFd(m_state->fd);
    if (!st) {
        return std::unexpected(st.error());
    }
    const std::uint64_t token = m_state->nextObservationToken++;
    m_state->boundEvidence = evidenceFromStat(*st, token);
    m_state->observationBound = true;
    m_state->observationClaimed = false;
    return m_state->boundEvidence;
}

std::expected<bool, FileError> File::recheckPublicationObservation() const noexcept
{
    if (!m_state) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    std::scoped_lock lock{m_state->mutex};
    if (m_state->closed || m_state->fd < 0) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    if (!m_state->observationBound) {
        return std::unexpected(FileError{FileErrc::ObservationNotBound});
    }
    const auto st = statFd(m_state->fd);
    if (!st) {
        return std::unexpected(st.error());
    }
    const auto cur = evidenceFromStat(*st, m_state->boundEvidence.m_observationToken);
    // Read-only recheck: never refreshes or consumes m_state->boundEvidence!
    return cur == m_state->boundEvidence;
}

std::expected<void, FileError> File::releasePublicationObservation() noexcept
{
    if (!m_state) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    std::scoped_lock lock{m_state->mutex};
    if (!m_state->observationBound) {
        return std::unexpected(FileError{FileErrc::ObservationNotBound});
    }
    if (m_state->observationClaimed) {
        return std::unexpected(FileError{FileErrc::Busy});
    }
    m_state->observationBound = false;
    m_state->boundEvidence = FileVersionEvidence{};
    return {};
}

bool File::hasBoundPublicationObservation() const noexcept
{
    if (!m_state) {
        return false;
    }
    std::scoped_lock lock{m_state->mutex};
    return m_state->observationBound;
}

FileCloseResult File::close() noexcept
{
    if (!m_state) {
        return FileCloseResult{HandleDisposition::Consumed, false, std::nullopt};
    }
    int fdToClose = -1;
    int (*closeFn)(int) noexcept = nullptr;
    {
        std::scoped_lock lock{m_state->mutex};
        if (m_state->closed || m_state->fd < 0) {
            return FileCloseResult{HandleDisposition::Consumed, false, std::nullopt};
        }
        // Unfinished observation or active operations keep the handle in use (still owned).
        if (m_state->activeOps > 0 || m_state->activeDependents > 0 || m_state->observationBound) {
            return FileCloseResult{
                HandleDisposition::StillOwned, true, FileError{FileErrc::Busy}};
        }
        // On Linux, close() ALWAYS consumes the file descriptor even on EIO/EINTR.
        fdToClose = m_state->fd;
        closeFn = m_state->closeFn;
        m_state->fd = -1;
        m_state->closed = true;
    }

    const int rc = (closeFn != nullptr) ? closeFn(fdToClose) : ::close(fdToClose);
    if (rc != 0) {
        const int err = errno;
        return FileCloseResult{
            HandleDisposition::Consumed, false, FileError{mapErrno(err), err}};
    }
    return FileCloseResult{HandleDisposition::Consumed, false, std::nullopt};
}

namespace detail {

std::expected<int, FileError> FileInternalAccess::dupNativeFd(const File& file) noexcept
{
    if (!file.m_state) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    std::scoped_lock lock{file.m_state->mutex};
    if (file.m_state->closed || file.m_state->fd < 0) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    int dupFd = -1;
    do {
        dupFd = ::fcntl(file.m_state->fd, F_DUPFD_CLOEXEC, 0);
    } while (dupFd < 0 && errno == EINTR);
    if (dupFd < 0) {
        const int err = errno;
        return std::unexpected(FileError{mapErrno(err), err});
    }
    return dupFd;
}

std::expected<FileVersionEvidence, FileError> FileInternalAccess::claimBoundObservation(
    File& file) noexcept
{
    if (!file.m_state) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    std::scoped_lock lock{file.m_state->mutex};
    if (file.m_state->closed || file.m_state->fd < 0) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    if (!file.m_state->observationBound) {
        return std::unexpected(FileError{FileErrc::ObservationNotBound});
    }
    if (file.m_state->observationClaimed) {
        return std::unexpected(FileError{FileErrc::Busy});
    }
    file.m_state->observationClaimed = true;
    return file.m_state->boundEvidence;
}

void FileInternalAccess::unclaimBoundObservation(File& file, bool releaseBinding) noexcept
{
    if (!file.m_state) {
        return;
    }
    std::scoped_lock lock{file.m_state->mutex};
    file.m_state->observationClaimed = false;
    if (releaseBinding) {
        file.m_state->observationBound = false;
        file.m_state->boundEvidence = FileVersionEvidence{};
    }
}

void FileInternalAccess::setCloseHookForTest(File& file, int (*fn)(int) noexcept) noexcept
{
    if (!file.m_state) {
        return;
    }
    std::scoped_lock lock{file.m_state->mutex};
    file.m_state->closeFn = fn;
}

int FileInternalAccess::nativeFdForTest(const File& file) noexcept
{
    if (!file.m_state) {
        return -1;
    }
    std::scoped_lock lock{file.m_state->mutex};
    return file.m_state->fd;
}

} // namespace detail
} // namespace TianShu::IO
