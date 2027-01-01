#include "files_internal.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>

namespace TianShu::IO {
namespace {

HANDLE toWinHandle(detail::NativeFileHandle raw) noexcept
{
    return reinterpret_cast<HANDLE>(raw);
}

detail::NativeFileHandle fromWinHandle(HANDLE h) noexcept
{
    return reinterpret_cast<detail::NativeFileHandle>(h);
}

bool isValidWinHandle(detail::NativeFileHandle raw) noexcept
{
    const HANDLE h = toWinHandle(raw);
    return raw != detail::kInvalidNativeFileHandle && h != nullptr && h != INVALID_HANDLE_VALUE;
}

FileErrc mapWinError(DWORD err) noexcept
{
    switch (err) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_DRIVE:
    case ERROR_BAD_NETPATH:
    case ERROR_BAD_NET_NAME:
        return FileErrc::NotFound;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:
        return FileErrc::AlreadyExists;
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_WRITE_PROTECT:
    case ERROR_CANT_ACCESS_FILE:
        return FileErrc::PermissionDenied;
    case ERROR_INVALID_PARAMETER:
    case ERROR_NEGATIVE_SEEK:
    case ERROR_ARITHMETIC_OVERFLOW:
    case ERROR_SEEK:
        return FileErrc::InvalidRange;
    case ERROR_NOT_SUPPORTED:
    case ERROR_CALL_NOT_IMPLEMENTED:
        return FileErrc::Unsupported;
    default:
        return FileErrc::IoError;
    }
}

bool hasEmbeddedNul(const std::filesystem::path& path) noexcept
{
    const auto& native = path.native();
    return native.empty() || native.find(L'\0') != std::wstring::npos;
}

struct ThreadLocalEvent
{
    HANDLE ev = nullptr;

    ThreadLocalEvent() noexcept = default;
    ThreadLocalEvent(const ThreadLocalEvent&) = delete;
    ThreadLocalEvent& operator=(const ThreadLocalEvent&) = delete;

    ~ThreadLocalEvent() noexcept
    {
        if (ev != nullptr) {
            ::CloseHandle(ev);
            ev = nullptr;
        }
    }

    HANDLE get() noexcept
    {
        if (ev == nullptr) {
            ev = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
        } else {
            (void)::ResetEvent(ev);
        }
        return ev;
    }
};

HANDLE acquireThreadOverlappedEvent() noexcept
{
    thread_local ThreadLocalEvent tlsEvent;
    return tlsEvent.get();
}

struct WinFileStat
{
    std::uint64_t domain = 0;
    std::uint64_t object = 0;
    std::uint64_t size = 0;
    std::int64_t mtimeSec = 0;
    std::int64_t mtimeNsec = 0;
    std::int64_t ctimeSec = 0;
    std::int64_t ctimeNsec = 0;
    DWORD attributes = 0;
};

void splitWin100Ns(std::int64_t ticks, std::int64_t& sec, std::int64_t& nsec) noexcept
{
    constexpr std::int64_t kTicksPerSec = 10000000LL;
    sec = ticks / kTicksPerSec;
    nsec = (ticks % kTicksPerSec) * 100LL;
    if (nsec < 0) {
        nsec += 1000000000LL;
        --sec;
    }
}

std::expected<WinFileStat, FileError> statHandle(HANDLE h) noexcept
{
    BY_HANDLE_FILE_INFORMATION bhfi{};
    if (!::GetFileInformationByHandle(h, &bhfi)) {
        const DWORD err = ::GetLastError();
        return std::unexpected(FileError{mapWinError(err), static_cast<std::int64_t>(err)});
    }

    WinFileStat out{};
    out.domain = static_cast<std::uint64_t>(bhfi.dwVolumeSerialNumber);
    out.object = (static_cast<std::uint64_t>(bhfi.nFileIndexHigh) << 32U) |
                 static_cast<std::uint64_t>(bhfi.nFileIndexLow);
    out.size = (static_cast<std::uint64_t>(bhfi.nFileSizeHigh) << 32U) |
               static_cast<std::uint64_t>(bhfi.nFileSizeLow);
    out.attributes = bhfi.dwFileAttributes;

    FILE_BASIC_INFO basic{};
    if (::GetFileInformationByHandleEx(h, FileBasicInfo, &basic, sizeof(basic))) {
        splitWin100Ns(basic.LastWriteTime.QuadPart, out.mtimeSec, out.mtimeNsec);
        splitWin100Ns(basic.ChangeTime.QuadPart, out.ctimeSec, out.ctimeNsec);
    } else {
        const std::int64_t wt =
            static_cast<std::int64_t>((static_cast<std::uint64_t>(bhfi.ftLastWriteTime.dwHighDateTime) << 32U) |
                                      static_cast<std::uint64_t>(bhfi.ftLastWriteTime.dwLowDateTime));
        splitWin100Ns(wt, out.mtimeSec, out.mtimeNsec);
        out.ctimeSec = out.mtimeSec;
        out.ctimeNsec = out.mtimeNsec;
    }
    return out;
}

FileVersionEvidence evidenceFromStat(const WinFileStat& st, std::uint64_t token) noexcept
{
    return detail::FileInternalAccess::makeEvidence(
        st.domain,
        st.object,
        st.size,
        st.mtimeSec,
        st.mtimeNsec,
        st.ctimeSec,
        st.ctimeNsec,
        token);
}

DWORD desiredAccessFor(FileAccessMode mode) noexcept
{
    switch (mode) {
    case FileAccessMode::ReadOnly:
        return GENERIC_READ;
    case FileAccessMode::WriteOnly:
        return GENERIC_WRITE | FILE_READ_ATTRIBUTES;
    case FileAccessMode::ReadWrite:
        return GENERIC_READ | GENERIC_WRITE;
    }
    return GENERIC_READ;
}

DWORD creationDispositionFor(FileCreationMode creation, bool suppressTruncate) noexcept
{
    switch (creation) {
    case FileCreationMode::OpenExisting:
        return OPEN_EXISTING;
    case FileCreationMode::CreateNew:
        return CREATE_NEW;
    case FileCreationMode::OpenOrCreate:
        return OPEN_ALWAYS;
    case FileCreationMode::TruncateExisting:
        return suppressTruncate ? OPEN_EXISTING : TRUNCATE_EXISTING;
    }
    return OPEN_EXISTING;
}

std::expected<HANDLE, FileError> openWinHandle(
    const std::filesystem::path& path,
    FileOpenOptions options,
    bool suppressTruncate) noexcept
{
    const bool deferTruncate =
        !suppressTruncate &&
        options.creation == FileCreationMode::TruncateExisting &&
        options.links == FileLinkPolicy::NoFollow;

    const DWORD access = desiredAccessFor(options.access);
    const DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    const DWORD disposition = creationDispositionFor(
        options.creation, suppressTruncate || deferTruncate);

    DWORD flags = FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED;
    if (options.links == FileLinkPolicy::NoFollow) {
        flags |= FILE_FLAG_OPEN_REPARSE_POINT;
    }

    HANDLE h = ::CreateFileW(path.c_str(), access, share, nullptr, disposition, flags, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD err = ::GetLastError();
        return std::unexpected(FileError{mapWinError(err), static_cast<std::int64_t>(err)});
    }

    const auto st = statHandle(h);
    if (!st) {
        ::CloseHandle(h);
        return std::unexpected(st.error());
    }

    // NoFollow: reject symlinks / reparse points before any destructive truncation or delivery!
    if (options.links == FileLinkPolicy::NoFollow &&
        (st->attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0U) {
        ::CloseHandle(h);
        return std::unexpected(FileError{FileErrc::PermissionDenied, static_cast<std::int64_t>(ERROR_CANT_ACCESS_FILE)});
    }

    if ((st->attributes & FILE_ATTRIBUTE_DIRECTORY) != 0U) {
        ::CloseHandle(h);
        return std::unexpected(FileError{FileErrc::PermissionDenied, static_cast<std::int64_t>(ERROR_ACCESS_DENIED)});
    }

    if (deferTruncate) {
        FILE_END_OF_FILE_INFO eofInfo{};
        eofInfo.EndOfFile.QuadPart = 0;
        if (!::SetFileInformationByHandle(h, FileEndOfFileInfo, &eofInfo, sizeof(eofInfo))) {
            const DWORD err = ::GetLastError();
            ::CloseHandle(h);
            return std::unexpected(FileError{mapWinError(err), static_cast<std::int64_t>(err)});
        }
    }

    return h;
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

    auto opened = openWinHandle(path, options, /*suppressTruncate=*/false);
    if (!opened) {
        return std::unexpected(opened.error());
    }

    try {
        auto state = std::make_shared<detail::FileState>();
        state->fd = fromWinHandle(*opened);
        return File{std::move(state)};
    } catch (...) {
        ::CloseHandle(*opened);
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

    // Open NON-DESTRUCTIVELY first: never truncate before verifying identity on the opened handle!
    auto opened = openWinHandle(path, options, /*suppressTruncate=*/true);
    if (!opened) {
        return std::unexpected(opened.error());
    }
    HANDLE h = *opened;

    const auto st = statHandle(h);
    if (!st) {
        ::CloseHandle(h);
        return std::unexpected(st.error());
    }

    const auto candidateId = detail::FileInternalAccess::makeIdentity(st->domain, st->object);
    if (!expectedId->compatibleDomain(candidateId)) {
        ::CloseHandle(h);
        return std::unexpected(FileError{FileErrc::DomainIncompatible});
    }
    if (!(*expectedId == candidateId)) {
        ::CloseHandle(h);
        return std::unexpected(FileError{FileErrc::IdentityMismatch});
    }

    // Only after identity is verified on the opened handle may TruncateExisting take effect.
    if (options.creation == FileCreationMode::TruncateExisting) {
        FILE_END_OF_FILE_INFO eofInfo{};
        eofInfo.EndOfFile.QuadPart = 0;
        if (!::SetFileInformationByHandle(h, FileEndOfFileInfo, &eofInfo, sizeof(eofInfo))) {
            const DWORD err = ::GetLastError();
            ::CloseHandle(h);
            return std::unexpected(FileError{mapWinError(err), static_cast<std::int64_t>(err)});
        }
    }

    try {
        auto state = std::make_shared<detail::FileState>();
        state->fd = fromWinHandle(h);
        return File{std::move(state)};
    } catch (...) {
        ::CloseHandle(h);
        return std::unexpected(FileError{FileErrc::IoError});
    }
}

bool File::isOpen() const noexcept
{
    if (!m_state) {
        return false;
    }
    std::scoped_lock lock{m_state->mutex};
    return !m_state->closed && isValidWinHandle(m_state->fd);
}

std::expected<FileIdentity, FileError> File::identity() const noexcept
{
    if (!m_state) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    HANDLE h = INVALID_HANDLE_VALUE;
    {
        std::scoped_lock lock{m_state->mutex};
        if (m_state->closed || !isValidWinHandle(m_state->fd)) {
            return std::unexpected(FileError{FileErrc::Closed});
        }
        h = toWinHandle(m_state->fd);
        ++m_state->activeOps;
    }

    const auto st = statHandle(h);
    {
        std::scoped_lock lock{m_state->mutex};
        --m_state->activeOps;
    }
    if (!st) {
        return std::unexpected(st.error());
    }
    return detail::FileInternalAccess::makeIdentity(st->domain, st->object);
}

std::expected<std::uint64_t, FileError> File::size() const noexcept
{
    if (!m_state) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    HANDLE h = INVALID_HANDLE_VALUE;
    {
        std::scoped_lock lock{m_state->mutex};
        if (m_state->closed || !isValidWinHandle(m_state->fd)) {
            return std::unexpected(FileError{FileErrc::Closed});
        }
        h = toWinHandle(m_state->fd);
        ++m_state->activeOps;
    }

    const auto st = statHandle(h);
    {
        std::scoped_lock lock{m_state->mutex};
        --m_state->activeOps;
    }
    if (!st) {
        return std::unexpected(st.error());
    }
    return st->size;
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
        if (m_state->closed || !isValidWinHandle(m_state->fd)) {
            return std::unexpected(FileError{FileErrc::Closed});
        }
        return FileReadResult{0, false};
    }

    const DWORD reqSize = static_cast<DWORD>(std::min<std::size_t>(
        target.size(), static_cast<std::size_t>(0x7FFFFFFFU)));

    HANDLE h = INVALID_HANDLE_VALUE;
    {
        std::scoped_lock lock{m_state->mutex};
        if (m_state->closed || !isValidWinHandle(m_state->fd)) {
            return std::unexpected(FileError{FileErrc::Closed});
        }
        h = toWinHandle(m_state->fd);
        ++m_state->activeOps;
    }

    OVERLAPPED ov{};
    ov.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFULL);
    ov.OffsetHigh = static_cast<DWORD>(offset >> 32U);
    ov.hEvent = acquireThreadOverlappedEvent();

    DWORD bytesRead = 0;
    DWORD savedErr = ERROR_SUCCESS;
    BOOL ok = (ov.hEvent != nullptr)
                  ? ::ReadFile(h, target.data(), reqSize, &bytesRead, &ov)
                  : FALSE;
    if (!ok) {
        savedErr = ::GetLastError();
        if (savedErr == ERROR_IO_PENDING) {
            if (::GetOverlappedResult(h, &ov, &bytesRead, TRUE)) {
                ok = TRUE;
                savedErr = ERROR_SUCCESS;
            } else {
                savedErr = ::GetLastError();
            }
        }
    }

    {
        std::scoped_lock lock{m_state->mutex};
        --m_state->activeOps;
    }

    if (!ok) {
        if (savedErr == ERROR_HANDLE_EOF) {
            return FileReadResult{0, true};
        }
        return std::unexpected(FileError{mapWinError(savedErr), static_cast<std::int64_t>(savedErr)});
    }
    if (bytesRead == 0) {
        return FileReadResult{0, true};
    }
    return FileReadResult{static_cast<std::size_t>(bytesRead), false};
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
        if (m_state->closed || !isValidWinHandle(m_state->fd)) {
            return std::unexpected(FileWriteError{FileErrc::Closed, std::size_t{0}, std::nullopt});
        }
        return FileWriteResult{0};
    }

    const DWORD reqSize = static_cast<DWORD>(std::min<std::size_t>(
        source.size(), static_cast<std::size_t>(0x7FFFFFFFU)));

    HANDLE h = INVALID_HANDLE_VALUE;
    {
        std::scoped_lock lock{m_state->mutex};
        if (m_state->closed || !isValidWinHandle(m_state->fd)) {
            return std::unexpected(FileWriteError{FileErrc::Closed, std::size_t{0}, std::nullopt});
        }
        h = toWinHandle(m_state->fd);
        ++m_state->activeOps;
    }

    OVERLAPPED ov{};
    ov.Offset = static_cast<DWORD>(offset & 0xFFFFFFFFULL);
    ov.OffsetHigh = static_cast<DWORD>(offset >> 32U);
    ov.hEvent = acquireThreadOverlappedEvent();

    DWORD bytesWritten = 0;
    DWORD savedErr = ERROR_SUCCESS;
    BOOL ok = (ov.hEvent != nullptr)
                  ? ::WriteFile(h, source.data(), reqSize, &bytesWritten, &ov)
                  : FALSE;
    if (!ok) {
        savedErr = ::GetLastError();
        if (savedErr == ERROR_IO_PENDING) {
            if (::GetOverlappedResult(h, &ov, &bytesWritten, TRUE)) {
                ok = TRUE;
                savedErr = ERROR_SUCCESS;
            } else {
                savedErr = ::GetLastError();
            }
        }
    }

    {
        std::scoped_lock lock{m_state->mutex};
        --m_state->activeOps;
    }

    if (!ok) {
        std::optional<std::size_t> accepted = std::nullopt;
        if (savedErr == ERROR_ACCESS_DENIED || savedErr == ERROR_INVALID_HANDLE ||
            savedErr == ERROR_INVALID_PARAMETER) {
            accepted = std::size_t{0};
        }
        return std::unexpected(
            FileWriteError{mapWinError(savedErr), accepted, static_cast<std::int64_t>(savedErr)});
    }
    return FileWriteResult{static_cast<std::size_t>(bytesWritten)};
}

std::expected<FileVersionEvidence, FileError> File::bindPublicationObservation() noexcept
{
    if (!m_state) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    std::scoped_lock lock{m_state->mutex};
    if (m_state->closed || !isValidWinHandle(m_state->fd)) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    if (m_state->observationBound) {
        return std::unexpected(FileError{FileErrc::ObservationAlreadyBound});
    }
    const auto st = statHandle(toWinHandle(m_state->fd));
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
    if (m_state->closed || !isValidWinHandle(m_state->fd)) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    if (!m_state->observationBound) {
        return std::unexpected(FileError{FileErrc::ObservationNotBound});
    }
    const auto st = statHandle(toWinHandle(m_state->fd));
    if (!st) {
        return std::unexpected(st.error());
    }
    const auto cur = evidenceFromStat(*st, m_state->boundEvidence.m_observationToken);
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
    detail::NativeFileHandle rawToClose = detail::kInvalidNativeFileHandle;
    int (*closeFn)(detail::NativeFileHandle) noexcept = nullptr;
    {
        std::scoped_lock lock{m_state->mutex};
        if (m_state->closed || !isValidWinHandle(m_state->fd)) {
            return FileCloseResult{HandleDisposition::Consumed, false, std::nullopt};
        }
        if (m_state->activeOps > 0 || m_state->activeDependents > 0 || m_state->observationBound) {
            return FileCloseResult{
                HandleDisposition::StillOwned, true, FileError{FileErrc::Busy}};
        }
        rawToClose = m_state->fd;
        closeFn = m_state->closeFn;
        m_state->fd = detail::kInvalidNativeFileHandle;
        m_state->closed = true;
    }

    if (closeFn != nullptr) {
        const int rc = closeFn(rawToClose);
        if (rc != 0) {
            const int err = errno != 0 ? errno : EIO;
            return FileCloseResult{
                HandleDisposition::Consumed, false, FileError{FileErrc::IoError, err}};
        }
        return FileCloseResult{HandleDisposition::Consumed, false, std::nullopt};
    }

    if (!::CloseHandle(toWinHandle(rawToClose))) {
        const DWORD err = ::GetLastError();
        return FileCloseResult{
            HandleDisposition::Consumed,
            false,
            FileError{mapWinError(err), static_cast<std::int64_t>(err)}};
    }
    return FileCloseResult{HandleDisposition::Consumed, false, std::nullopt};
}

namespace detail {

std::expected<NativeFileHandle, FileError> FileInternalAccess::dupNativeFd(const File& file) noexcept
{
    if (!file.m_state) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    std::scoped_lock lock{file.m_state->mutex};
    if (file.m_state->closed || !isValidWinHandle(file.m_state->fd)) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    HANDLE dupHandle = INVALID_HANDLE_VALUE;
    if (!::DuplicateHandle(
            ::GetCurrentProcess(),
            toWinHandle(file.m_state->fd),
            ::GetCurrentProcess(),
            &dupHandle,
            0,
            FALSE,
            DUPLICATE_SAME_ACCESS)) {
        const DWORD err = ::GetLastError();
        return std::unexpected(FileError{mapWinError(err), static_cast<std::int64_t>(err)});
    }
    return fromWinHandle(dupHandle);
}

std::expected<FileVersionEvidence, FileError> FileInternalAccess::claimBoundObservation(
    File& file) noexcept
{
    if (!file.m_state) {
        return std::unexpected(FileError{FileErrc::Closed});
    }
    std::scoped_lock lock{file.m_state->mutex};
    if (file.m_state->closed || !isValidWinHandle(file.m_state->fd)) {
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

void FileInternalAccess::setCloseHookForTest(
    File& file, int (*fn)(NativeFileHandle) noexcept) noexcept
{
    if (!file.m_state) {
        return;
    }
    std::scoped_lock lock{file.m_state->mutex};
    file.m_state->closeFn = fn;
}

NativeFileHandle FileInternalAccess::nativeFdForTest(const File& file) noexcept
{
    if (!file.m_state) {
        return kInvalidNativeFileHandle;
    }
    std::scoped_lock lock{file.m_state->mutex};
    return file.m_state->fd;
}

} // namespace detail
} // namespace TianShu::IO
