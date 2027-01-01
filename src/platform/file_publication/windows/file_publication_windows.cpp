#include "file_publication_internal.hpp"
#include "../files/files_internal.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace TianShu::IO {
namespace {

std::atomic<std::uint64_t> g_stagingCounter{1};
std::atomic<std::size_t> g_activePendingRecords{0};

bool hasEmbeddedNul(const std::filesystem::path& p) noexcept
{
    const auto& n = p.native();
    return n.empty() || n.find(L'\0') != std::wstring::npos;
}

PublicationErrc mapWinError(DWORD err) noexcept
{
    switch (err) {
    case ERROR_ACCESS_DENIED:
    case ERROR_SHARING_VIOLATION:
    case ERROR_LOCK_VIOLATION:
    case ERROR_WRITE_PROTECT:
        return PublicationErrc::PermissionDenied;
    case ERROR_FILE_EXISTS:
    case ERROR_ALREADY_EXISTS:
        return PublicationErrc::AlreadyExists;
    case ERROR_NOT_SUPPORTED:
    case ERROR_CALL_NOT_IMPLEMENTED:
    case ERROR_INVALID_FUNCTION:
        return PublicationErrc::CapabilityUnsupported;
    default:
        return PublicationErrc::IoError;
    }
}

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

struct TargetVersionSnap
{
    bool exists = false;
    std::uint64_t dev = 0;
    std::uint64_t ino = 0;
    std::uint64_t size = 0;
    std::int64_t mtimeSec = 0;
    std::int64_t mtimeNsec = 0;
    std::int64_t ctimeSec = 0;
    std::int64_t ctimeNsec = 0;

    bool operator==(const TargetVersionSnap&) const noexcept = default;
};

// Queries the current canonical path of a pinned directory HANDLE, tracking directory renames!
std::expected<std::wstring, DWORD> getPinnedDirPath(HANDLE dirHandle) noexcept
{
    try {
        DWORD needed = ::GetFinalPathNameByHandleW(
            dirHandle, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (needed == 0) {
            return std::unexpected(::GetLastError());
        }
        std::wstring buf(static_cast<std::size_t>(needed), L'\0');
        DWORD written = ::GetFinalPathNameByHandleW(
            dirHandle, buf.data(), needed, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (written == 0 || written >= needed) {
            return std::unexpected(::GetLastError());
        }
        buf.resize(static_cast<std::size_t>(written));
        while (buf.size() > 1 && buf.back() == L'\\') {
            buf.pop_back();
        }
        return buf;
    } catch (...) {
        return std::unexpected(static_cast<DWORD>(ERROR_OUTOFMEMORY));
    }
}

std::wstring joinPinnedPath(const std::wstring& dirPath, const std::wstring& leaf)
{
    std::wstring out;
    out.reserve(dirPath.size() + 1 + leaf.size());
    out.append(dirPath);
    out.push_back(L'\\');
    out.append(leaf);
    return out;
}

std::expected<TargetVersionSnap, DWORD> statHandleVersion(HANDLE h) noexcept
{
    BY_HANDLE_FILE_INFORMATION bhfi{};
    if (!::GetFileInformationByHandle(h, &bhfi)) {
        return std::unexpected(::GetLastError());
    }
    TargetVersionSnap snap{};
    snap.exists = true;
    snap.dev = static_cast<std::uint64_t>(bhfi.dwVolumeSerialNumber);
    snap.ino = (static_cast<std::uint64_t>(bhfi.nFileIndexHigh) << 32U) |
               static_cast<std::uint64_t>(bhfi.nFileIndexLow);
    snap.size = (static_cast<std::uint64_t>(bhfi.nFileSizeHigh) << 32U) |
                static_cast<std::uint64_t>(bhfi.nFileSizeLow);
    FILE_BASIC_INFO basic{};
    if (::GetFileInformationByHandleEx(h, FileBasicInfo, &basic, sizeof(basic))) {
        splitWin100Ns(basic.LastWriteTime.QuadPart, snap.mtimeSec, snap.mtimeNsec);
        splitWin100Ns(basic.ChangeTime.QuadPart, snap.ctimeSec, snap.ctimeNsec);
    } else {
        const std::int64_t wt =
            static_cast<std::int64_t>((static_cast<std::uint64_t>(bhfi.ftLastWriteTime.dwHighDateTime) << 32U) |
                                      static_cast<std::uint64_t>(bhfi.ftLastWriteTime.dwLowDateTime));
        splitWin100Ns(wt, snap.mtimeSec, snap.mtimeNsec);
        snap.ctimeSec = snap.mtimeSec;
        snap.ctimeNsec = snap.mtimeNsec;
    }
    return snap;
}

std::expected<TargetVersionSnap, DWORD> statTargetInPinnedDir(
    HANDLE dirHandle, const std::wstring& name) noexcept
{
    const auto dirPath = getPinnedDirPath(dirHandle);
    if (!dirPath) {
        return std::unexpected(dirPath.error());
    }
    try {
        const std::wstring full = joinPinnedPath(*dirPath, name);
        HANDLE h = ::CreateFileW(
            full.c_str(),
            FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
            nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            const DWORD err = ::GetLastError();
            if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
                return TargetVersionSnap{false, 0, 0, 0, 0, 0, 0, 0};
            }
            return std::unexpected(err);
        }
        auto snap = statHandleVersion(h);
        ::CloseHandle(h);
        return snap;
    } catch (...) {
        return std::unexpected(static_cast<DWORD>(ERROR_OUTOFMEMORY));
    }
}

bool setPosixDeleteDisposition(HANDLE h) noexcept
{
    FILE_DISPOSITION_INFO_EX dispEx{};
    dispEx.Flags = FILE_DISPOSITION_FLAG_DELETE | FILE_DISPOSITION_FLAG_POSIX_SEMANTICS;
    if (::SetFileInformationByHandle(h, FileDispositionInfoEx, &dispEx, sizeof(dispEx))) {
        return true;
    }
    FILE_DISPOSITION_INFO disp{};
    disp.DeleteFile = TRUE;
    return ::SetFileInformationByHandle(h, FileDispositionInfo, &disp, sizeof(disp)) != FALSE;
}

DWORD renameHandleToPath(HANDLE stageHandle, const std::wstring& targetFullPath, bool replaceExisting) noexcept
{
    try {
        const std::size_t nameBytes = targetFullPath.size() * sizeof(wchar_t);
        const std::size_t allocBytes = sizeof(FILE_RENAME_INFO) + nameBytes + sizeof(wchar_t);
        std::vector<std::byte> storage(allocBytes, std::byte{0});
        auto* info = reinterpret_cast<FILE_RENAME_INFO*>(storage.data());
        info->Flags = replaceExisting
                          ? (FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS)
                          : FILE_RENAME_FLAG_POSIX_SEMANTICS;
        info->RootDirectory = nullptr;
        info->FileNameLength = static_cast<DWORD>(nameBytes);
        std::memcpy(info->FileName, targetFullPath.data(), nameBytes);

        if (::SetFileInformationByHandle(
                stageHandle, FileRenameInfoEx, info, static_cast<DWORD>(allocBytes))) {
            return ERROR_SUCCESS;
        }
        const DWORD exErr = ::GetLastError();
        // Only fall back to legacy FileRenameInfo if filesystem does not implement FileRenameInfoEx.
        if (exErr == ERROR_INVALID_PARAMETER || exErr == ERROR_NOT_SUPPORTED) {
            info->ReplaceIfExists = replaceExisting ? TRUE : FALSE;
            if (::SetFileInformationByHandle(
                    stageHandle, FileRenameInfo, info, static_cast<DWORD>(allocBytes))) {
                return ERROR_SUCCESS;
            }
            return ::GetLastError();
        }
        return exErr;
    } catch (...) {
        return ERROR_OUTOFMEMORY;
    }
}

} // namespace

namespace detail {

struct FilePublicationState
{
    HANDLE dirHandle = INVALID_HANDLE_VALUE;
    HANDLE stagingHandle = INVALID_HANDLE_VALUE;
    std::wstring targetNameW;
    std::wstring stagingNameW;
    std::string stagingNameUtf8;
    std::uint64_t stagingDev = 0;
    std::uint64_t stagingIno = 0;
    PublicationPolicy policy = PublicationPolicy::CreateNew;

    bool hasExpectedTarget = false;
    TargetVersionSnap expectedTarget{};
    File* borrowedPriorFile = nullptr;

    PublicationStatus status = PublicationStatus::PendingWrite;
    PublicationErrc error = PublicationErrc::None;
    PublicationDurability durability = PublicationDurability::NotApplicable;
    PublicationCleanup cleanup = PublicationCleanup::Pending;
    std::optional<std::int64_t> primaryNative;
    std::optional<std::int64_t> durabilityNative;
    std::optional<std::int64_t> cleanupNative;
    bool finishSucceeded = false;
    bool commitAttempted = false;
    bool actuallyRenamed = false;
    bool pendingRecordCounted = false;

    PublicationFaultHooks* faultHooks = nullptr;

    ~FilePublicationState() noexcept
    {
        if (borrowedPriorFile != nullptr) {
            FileInternalAccess::unclaimBoundObservation(*borrowedPriorFile, /*releaseBinding=*/false);
            borrowedPriorFile = nullptr;
        }
        if (stagingHandle != INVALID_HANDLE_VALUE) {
            ::CloseHandle(stagingHandle);
            stagingHandle = INVALID_HANDLE_VALUE;
        }
        if (status != PublicationStatus::Unresolved && status != PublicationStatus::Committed) {
            trySafeCleanup();
        }
        if (pendingRecordCounted) {
            g_activePendingRecords.fetch_sub(1, std::memory_order_relaxed);
            pendingRecordCounted = false;
        }
        if (dirHandle != INVALID_HANDLE_VALUE) {
            ::CloseHandle(dirHandle);
            dirHandle = INVALID_HANDLE_VALUE;
        }
    }

    bool verifyStagingIdentityMatches() const noexcept
    {
        if (dirHandle == INVALID_HANDLE_VALUE || stagingNameW.empty()) {
            return false;
        }
        const auto snap = statTargetInPinnedDir(dirHandle, stagingNameW);
        return snap.has_value() && snap->exists &&
               snap->dev == stagingDev && snap->ino == stagingIno;
    }

    void trySafeCleanup() noexcept
    {
        if (cleanup == PublicationCleanup::Completed || cleanup == PublicationCleanup::NotNeeded) {
            return;
        }
        if (dirHandle == INVALID_HANDLE_VALUE || stagingNameW.empty()) {
            cleanup = PublicationCleanup::NotNeeded;
            return;
        }
        const auto dirPath = getPinnedDirPath(dirHandle);
        if (!dirPath) {
            cleanup = PublicationCleanup::Failed;
            cleanupNative = static_cast<std::int64_t>(dirPath.error());
            return;
        }
        try {
            const std::wstring stageFull = joinPinnedPath(*dirPath, stagingNameW);
            HANDLE h = ::CreateFileW(
                stageFull.c_str(),
                DELETE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr,
                OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT,
                nullptr);
            if (h == INVALID_HANDLE_VALUE) {
                const DWORD err = ::GetLastError();
                if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
                    cleanup = PublicationCleanup::Completed;
                    cleanupNative.reset();
                } else {
                    cleanup = PublicationCleanup::Failed;
                    cleanupNative = static_cast<std::int64_t>(err);
                }
                return;
            }

            // PAL04: verify identity ON THE OPENED DELETE HANDLE before marking for deletion!
            const auto snap = statHandleVersion(h);
            if (!snap.has_value() || !snap->exists ||
                snap->dev != stagingDev || snap->ino != stagingIno) {
                ::CloseHandle(h);
                cleanup = PublicationCleanup::OwnershipUncertain;
                return;
            }

            if (faultHooks != nullptr && faultHooks->failCleanupUnlink) {
                ::CloseHandle(h);
                cleanup = PublicationCleanup::Failed;
                cleanupNative = static_cast<std::int64_t>(ERROR_IO_DEVICE);
                return;
            }

            const bool deleted = setPosixDeleteDisposition(h);
            const DWORD delErr = deleted ? ERROR_SUCCESS : ::GetLastError();
            ::CloseHandle(h);

            if (!deleted) {
                cleanup = PublicationCleanup::Failed;
                cleanupNative = static_cast<std::int64_t>(delErr);
                return;
            }
            cleanup = PublicationCleanup::Completed;
            cleanupNative.reset();
        } catch (...) {
            cleanup = PublicationCleanup::Failed;
            cleanupNative = static_cast<std::int64_t>(ERROR_OUTOFMEMORY);
        }
    }

    FilePublicationReceipt makeReceipt(bool rejected = false) const noexcept
    {
        return FilePublicationReceipt{
            status, error, durability, cleanup, rejected,
            primaryNative, durabilityNative, cleanupNative};
    }
};

void FilePublicationInternalAccess::setFaultHooksForTest(
    FilePublication& pub, PublicationFaultHooks* hooks) noexcept
{
    if (pub.m_state) {
        pub.m_state->faultHooks = hooks;
    }
}

std::string FilePublicationInternalAccess::stagingNameForTest(const FilePublication& pub)
{
    return pub.m_state ? pub.m_state->stagingNameUtf8 : std::string{};
}

void FilePublicationInternalAccess::setActivePendingRecordsForTest(std::size_t count) noexcept
{
    g_activePendingRecords.store(count, std::memory_order_relaxed);
}

std::size_t FilePublicationInternalAccess::activePendingRecordsForTest() noexcept
{
    return g_activePendingRecords.load(std::memory_order_relaxed);
}

} // namespace detail

FilePublication::FilePublication(std::unique_ptr<detail::FilePublicationState> state) noexcept
    : m_state(std::move(state))
{
}

FilePublication::FilePublication(FilePublication&& other) noexcept
    : m_state(std::move(other.m_state))
{
}

FilePublication::~FilePublication() noexcept = default;

std::expected<PublicationCapabilities, PublicationErrc> FilePublication::queryCapabilities(
    const std::filesystem::path& targetPath) noexcept
{
    if (hasEmbeddedNul(targetPath)) {
        return std::unexpected(PublicationErrc::InvalidPath);
    }
    std::filesystem::path parent;
    try {
        parent = targetPath.has_parent_path() ? targetPath.parent_path() : std::filesystem::path{L"."};
    } catch (...) {
        return std::unexpected(PublicationErrc::IoError);
    }
    HANDLE dirHandle = ::CreateFileW(
        parent.c_str(),
        FILE_LIST_DIRECTORY | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (dirHandle == INVALID_HANDLE_VALUE) {
        return std::unexpected(mapWinError(::GetLastError()));
    }
    ::CloseHandle(dirHandle);
    // NTFS supports atomic CreateNew and atomic Replace via FileRenameInfoEx,
    // does NOT provide kernel atomic CAS replace against an arbitrary prior version.
    return PublicationCapabilities{
        /*createNewAtomic=*/true,
        /*replaceAtomic=*/true,
        /*conditionalVersionReplaceAtomic=*/false,
        /*directorySyncSupported=*/true};
}

namespace {

std::expected<std::unique_ptr<detail::FilePublicationState>, PublicationErrc> createStateImpl(
    const std::filesystem::path& targetPath,
    PublicationPolicy policy,
    File* priorFile,
    std::size_t maxPendingRecords) noexcept
{
    if (hasEmbeddedNul(targetPath)) {
        return std::unexpected(PublicationErrc::InvalidPath);
    }
    if (g_activePendingRecords.load(std::memory_order_relaxed) >= maxPendingRecords) {
        return std::unexpected(PublicationErrc::PendingLimitReached);
    }

    std::filesystem::path filename;
    std::filesystem::path parent;
    try {
        filename = targetPath.filename();
        parent = targetPath.has_parent_path() ? targetPath.parent_path() : std::filesystem::path{L"."};
    } catch (...) {
        return std::unexpected(PublicationErrc::IoError);
    }
    const std::wstring& targetNameW = filename.native();
    if (targetNameW.empty() || targetNameW == L"." || targetNameW == L".." ||
        targetNameW.find(L'\\') != std::wstring::npos ||
        targetNameW.find(L'/') != std::wstring::npos) {
        return std::unexpected(PublicationErrc::InvalidPath);
    }

    // Pin parent directory handle BEFORE creating any staging file (PAL04).
    // Include FILE_SHARE_DELETE so parent path rebinding does not block and dirHandle tracks the original dir!
    HANDLE dirHandle = ::CreateFileW(
        parent.c_str(),
        FILE_LIST_DIRECTORY | FILE_ADD_FILE | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (dirHandle == INVALID_HANDLE_VALUE) {
        return std::unexpected(mapWinError(::GetLastError()));
    }

    const auto pinnedDir = getPinnedDirPath(dirHandle);
    if (!pinnedDir) {
        ::CloseHandle(dirHandle);
        return std::unexpected(mapWinError(pinnedDir.error()));
    }

    TargetVersionSnap expectedSnap{};
    bool hasExpected = false;

    if (policy == PublicationPolicy::ReplacePriorReadVersion) {
        if (priorFile == nullptr) {
            ::CloseHandle(dirHandle);
            return std::unexpected(PublicationErrc::EvidenceMissing);
        }
        auto claimed = detail::FileInternalAccess::claimBoundObservation(*priorFile);
        if (!claimed) {
            ::CloseHandle(dirHandle);
            return std::unexpected(
                claimed.error().code == FileErrc::ObservationNotBound
                    ? PublicationErrc::EvidenceMissing
                    : PublicationErrc::InvalidState);
        }
        expectedSnap.exists = true;
        expectedSnap.dev = detail::FileInternalAccess::domainOf(*claimed);
        expectedSnap.ino = detail::FileInternalAccess::objectOf(*claimed);
        expectedSnap.size = claimed->size();
        expectedSnap.mtimeSec = detail::FileInternalAccess::mtimeSecOf(*claimed);
        expectedSnap.mtimeNsec = detail::FileInternalAccess::mtimeNsecOf(*claimed);
        expectedSnap.ctimeSec = detail::FileInternalAccess::ctimeSecOf(*claimed);
        expectedSnap.ctimeNsec = detail::FileInternalAccess::ctimeNsecOf(*claimed);
        hasExpected = true;
    } else if (policy == PublicationPolicy::ReplaceIfUnchangedSinceCreate) {
        const auto snap = statTargetInPinnedDir(dirHandle, targetNameW);
        if (!snap) {
            ::CloseHandle(dirHandle);
            return std::unexpected(mapWinError(snap.error()));
        }
        expectedSnap = *snap;
        hasExpected = true;
    }

    HANDLE stagingHandle = INVALID_HANDLE_VALUE;
    std::string stagingNameUtf8;
    std::wstring stagingNameW;
    std::wstring stageFullPath;
    const DWORD pid = ::GetCurrentProcessId();

    try {
        for (int attempt = 0; attempt < 32; ++attempt) {
            const std::uint64_t seq = g_stagingCounter.fetch_add(1, std::memory_order_relaxed);
            stagingNameUtf8 = ".tianshu_stage_" + std::to_string(pid) + "_" + std::to_string(seq);
            stagingNameW.assign(stagingNameUtf8.begin(), stagingNameUtf8.end());
            stageFullPath = joinPinnedPath(*pinnedDir, stagingNameW);

            stagingHandle = ::CreateFileW(
                stageFullPath.c_str(),
                GENERIC_READ | GENERIC_WRITE | DELETE,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr,
                CREATE_NEW,
                FILE_ATTRIBUTE_NORMAL,
                nullptr);
            if (stagingHandle != INVALID_HANDLE_VALUE) {
                break;
            }
            const DWORD err = ::GetLastError();
            if (err != ERROR_FILE_EXISTS && err != ERROR_ALREADY_EXISTS) {
                if (priorFile != nullptr) {
                    detail::FileInternalAccess::unclaimBoundObservation(*priorFile, false);
                }
                ::CloseHandle(dirHandle);
                return std::unexpected(mapWinError(err));
            }
        }
    } catch (...) {
        if (priorFile != nullptr) {
            detail::FileInternalAccess::unclaimBoundObservation(*priorFile, false);
        }
        ::CloseHandle(dirHandle);
        return std::unexpected(PublicationErrc::IoError);
    }

    if (stagingHandle == INVALID_HANDLE_VALUE) {
        if (priorFile != nullptr) {
            detail::FileInternalAccess::unclaimBoundObservation(*priorFile, false);
        }
        ::CloseHandle(dirHandle);
        return std::unexpected(PublicationErrc::IoError);
    }

    const auto snap = statHandleVersion(stagingHandle);
    if (!snap) {
        (void)setPosixDeleteDisposition(stagingHandle);
        ::CloseHandle(stagingHandle);
        ::CloseHandle(dirHandle);
        if (priorFile != nullptr) {
            detail::FileInternalAccess::unclaimBoundObservation(*priorFile, false);
        }
        return std::unexpected(mapWinError(snap.error()));
    }

    try {
        auto state = std::make_unique<detail::FilePublicationState>();
        state->dirHandle = dirHandle;
        state->stagingHandle = stagingHandle;
        state->targetNameW = targetNameW;
        state->stagingNameW = std::move(stagingNameW);
        state->stagingNameUtf8 = std::move(stagingNameUtf8);
        state->stagingDev = snap->dev;
        state->stagingIno = snap->ino;
        state->policy = policy;
        state->hasExpectedTarget = hasExpected;
        state->expectedTarget = expectedSnap;
        state->borrowedPriorFile = priorFile;
        state->status = PublicationStatus::Writing;
        return state;
    } catch (...) {
        (void)setPosixDeleteDisposition(stagingHandle);
        ::CloseHandle(stagingHandle);
        ::CloseHandle(dirHandle);
        if (priorFile != nullptr) {
            detail::FileInternalAccess::unclaimBoundObservation(*priorFile, false);
        }
        return std::unexpected(PublicationErrc::IoError);
    }
}

} // namespace

std::expected<FilePublication, PublicationErrc> FilePublication::create(
    const std::filesystem::path& targetPath, FilePublicationOptions options) noexcept
{
    if (options.policy == PublicationPolicy::ReplacePriorReadVersion) {
        return std::unexpected(PublicationErrc::EvidenceMissing);
    }
    auto st = createStateImpl(targetPath, options.policy, nullptr, options.maxPendingRecords);
    if (!st) {
        return std::unexpected(st.error());
    }
    return FilePublication{std::move(*st)};
}

std::expected<FilePublication, PublicationErrc> FilePublication::createForPriorRead(
    const std::filesystem::path& targetPath,
    File& priorReadFile,
    std::size_t maxPendingRecords) noexcept
{
    auto st = createStateImpl(
        targetPath, PublicationPolicy::ReplacePriorReadVersion, &priorReadFile, maxPendingRecords);
    if (!st) {
        return std::unexpected(st.error());
    }
    return FilePublication{std::move(*st)};
}

std::expected<std::size_t, PublicationWriteError> FilePublication::writeBytes(
    std::span<const std::byte> data) noexcept
{
    if (!m_state || m_state->status != PublicationStatus::Writing ||
        m_state->stagingHandle == INVALID_HANDLE_VALUE) {
        return std::unexpected(PublicationWriteError{PublicationErrc::InvalidState, std::size_t{0}, std::nullopt});
    }
    if (data.empty()) {
        return std::size_t{0};
    }

    const DWORD reqSize = static_cast<DWORD>(std::min<std::size_t>(
        data.size(), static_cast<std::size_t>(0x7FFFFFFFU)));
    DWORD written = 0;
    if (!::WriteFile(m_state->stagingHandle, data.data(), reqSize, &written, nullptr)) {
        const DWORD err = ::GetLastError();
        m_state->status = PublicationStatus::Abandoned;
        m_state->error = PublicationErrc::WriteFailed;
        m_state->primaryNative = static_cast<std::int64_t>(err);
        ::CloseHandle(m_state->stagingHandle);
        m_state->stagingHandle = INVALID_HANDLE_VALUE;
        m_state->trySafeCleanup();
        std::optional<std::size_t> accepted = std::nullopt;
        if (err == ERROR_ACCESS_DENIED || err == ERROR_INVALID_HANDLE || err == ERROR_INVALID_PARAMETER) {
            accepted = std::size_t{0};
        }
        return std::unexpected(PublicationWriteError{
            PublicationErrc::WriteFailed, accepted, static_cast<std::int64_t>(err)});
    }
    return static_cast<std::size_t>(written);
}

std::expected<void, PublicationWriteError> FilePublication::finishWrite() noexcept
{
    if (!m_state) {
        return std::unexpected(PublicationWriteError{PublicationErrc::InvalidState, std::nullopt, std::nullopt});
    }
    if (m_state->finishSucceeded) {
        return {};
    }
    if (m_state->status != PublicationStatus::Writing ||
        m_state->stagingHandle == INVALID_HANDLE_VALUE) {
        return std::unexpected(PublicationWriteError{
            m_state->error != PublicationErrc::None ? m_state->error : PublicationErrc::InvalidState,
            std::nullopt,
            m_state->primaryNative});
    }

    const BOOL flushOk = ::FlushFileBuffers(m_state->stagingHandle);
    const DWORD flushErr = flushOk ? ERROR_SUCCESS : ::GetLastError();

    const BOOL closeOk = ::CloseHandle(m_state->stagingHandle);
    const DWORD closeErr = closeOk ? ERROR_SUCCESS : ::GetLastError();
    m_state->stagingHandle = INVALID_HANDLE_VALUE;

    if (!flushOk || !closeOk) {
        const DWORD err = !flushOk ? flushErr : closeErr;
        m_state->status = PublicationStatus::Abandoned;
        m_state->error = PublicationErrc::FinishFailed;
        m_state->primaryNative = static_cast<std::int64_t>(err);
        m_state->trySafeCleanup();
        return std::unexpected(PublicationWriteError{
            PublicationErrc::FinishFailed, std::nullopt, static_cast<std::int64_t>(err)});
    }

    m_state->finishSucceeded = true;
    m_state->status = PublicationStatus::PendingVerify;
    return {};
}

FilePublicationReceipt FilePublication::verify() noexcept
{
    if (!m_state) {
        return FilePublicationReceipt{
            PublicationStatus::Abandoned, PublicationErrc::InvalidState,
            PublicationDurability::NotApplicable, PublicationCleanup::NotNeeded, true};
    }
    if (m_state->status != PublicationStatus::PendingVerify) {
        return m_state->makeReceipt(/*rejected=*/true);
    }
    if (!m_state->verifyStagingIdentityMatches()) {
        m_state->status = PublicationStatus::Abandoned;
        m_state->error = PublicationErrc::StagingReplaced;
        m_state->cleanup = PublicationCleanup::OwnershipUncertain;
        return m_state->makeReceipt();
    }
    m_state->status = PublicationStatus::ReadyToCommit;
    return m_state->makeReceipt();
}

FilePublicationReceipt FilePublication::commit() noexcept
{
    if (!m_state) {
        return FilePublicationReceipt{
            PublicationStatus::Abandoned, PublicationErrc::InvalidState,
            PublicationDurability::NotApplicable, PublicationCleanup::NotNeeded, true};
    }
    if (m_state->commitAttempted || m_state->status != PublicationStatus::ReadyToCommit) {
        return m_state->makeReceipt(/*rejected=*/true);
    }

    // Resolve the live canonical path of our pinned parent directory (tracks directory renames!).
    const auto dirPath = getPinnedDirPath(m_state->dirHandle);
    if (!dirPath) {
        m_state->commitAttempted = true;
        m_state->status = PublicationStatus::NotCommitted;
        m_state->error = mapWinError(dirPath.error());
        m_state->primaryNative = static_cast<std::int64_t>(dirPath.error());
        return m_state->makeReceipt();
    }

    // Open staging file with DELETE + FILE_READ_ATTRIBUTES and verify FileId ON THAT OPEN HANDLE!
    HANDLE stageHandle = INVALID_HANDLE_VALUE;
    std::wstring targetFull;
    try {
        const std::wstring stageFull = joinPinnedPath(*dirPath, m_state->stagingNameW);
        targetFull = joinPinnedPath(*dirPath, m_state->targetNameW);
        stageHandle = ::CreateFileW(
            stageFull.c_str(),
            DELETE | FILE_READ_ATTRIBUTES | SYNCHRONIZE,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT,
            nullptr);
    } catch (...) {
        m_state->commitAttempted = true;
        m_state->status = PublicationStatus::NotCommitted;
        m_state->error = PublicationErrc::IoError;
        return m_state->makeReceipt();
    }

    if (stageHandle == INVALID_HANDLE_VALUE) {
        m_state->commitAttempted = true;
        m_state->status = PublicationStatus::NotCommitted;
        m_state->error = PublicationErrc::StagingReplaced;
        m_state->cleanup = PublicationCleanup::OwnershipUncertain;
        return m_state->makeReceipt();
    }

    const auto stageSnap = statHandleVersion(stageHandle);
    if (!stageSnap.has_value() || !stageSnap->exists ||
        stageSnap->dev != m_state->stagingDev || stageSnap->ino != m_state->stagingIno) {
        ::CloseHandle(stageHandle);
        m_state->commitAttempted = true;
        m_state->status = PublicationStatus::NotCommitted;
        m_state->error = PublicationErrc::StagingReplaced;
        m_state->cleanup = PublicationCleanup::OwnershipUncertain;
        return m_state->makeReceipt();
    }

    // Conditional version replacement checks before irreversible rename.
    if (m_state->hasExpectedTarget) {
        const auto curTarget = statTargetInPinnedDir(m_state->dirHandle, m_state->targetNameW);
        if (!curTarget) {
            ::CloseHandle(stageHandle);
            m_state->commitAttempted = true;
            m_state->status = PublicationStatus::NotCommitted;
            m_state->error = mapWinError(curTarget.error());
            m_state->primaryNative = static_cast<std::int64_t>(curTarget.error());
            m_state->trySafeCleanup();
            return m_state->makeReceipt();
        }
        if (!(*curTarget == m_state->expectedTarget)) {
            ::CloseHandle(stageHandle);
            m_state->commitAttempted = true;
            m_state->status = PublicationStatus::NotCommitted;
            m_state->error = PublicationErrc::VersionConflict;
            m_state->trySafeCleanup();
            return m_state->makeReceipt();
        }
        if (m_state->faultHooks == nullptr || !m_state->faultHooks->simulateAtomicVersionCas) {
            ::CloseHandle(stageHandle);
            m_state->commitAttempted = true;
            m_state->status = PublicationStatus::NotCommitted;
            m_state->error = PublicationErrc::CapabilityUnsupported;
            m_state->trySafeCleanup();
            return m_state->makeReceipt();
        }
    }

    m_state->commitAttempted = true;
    if (m_state->faultHooks != nullptr) {
        ++m_state->faultHooks->renameCalls;
    }

    const bool replaceExisting = (m_state->policy != PublicationPolicy::CreateNew);
    const DWORD renameErr = renameHandleToPath(stageHandle, targetFull, replaceExisting);
    ::CloseHandle(stageHandle);

    if (renameErr != ERROR_SUCCESS) {
        m_state->status = PublicationStatus::NotCommitted;
        m_state->error = mapWinError(renameErr);
        m_state->primaryNative = static_cast<std::int64_t>(renameErr);
        m_state->trySafeCleanup();
        return m_state->makeReceipt();
    }

    m_state->actuallyRenamed = true;
    if (m_state->borrowedPriorFile != nullptr) {
        detail::FileInternalAccess::unclaimBoundObservation(*m_state->borrowedPriorFile, /*releaseBinding=*/true);
        m_state->borrowedPriorFile = nullptr;
    }

    if (m_state->faultHooks != nullptr && m_state->faultHooks->loseReceiptAfterRename) {
        m_state->status = PublicationStatus::Unresolved;
        m_state->error = PublicationErrc::ReceiptLost;
        m_state->durability = PublicationDurability::NotApplicable;
        m_state->cleanup = PublicationCleanup::Pending;
        if (!m_state->pendingRecordCounted) {
            g_activePendingRecords.fetch_add(1, std::memory_order_relaxed);
            m_state->pendingRecordCounted = true;
        }
        return m_state->makeReceipt();
    }

    // Confirm durability via FlushFileBuffers on the target file / parent directory!
    bool syncOk = true;
    DWORD syncErr = ERROR_SUCCESS;
    if (m_state->faultHooks != nullptr && m_state->faultHooks->failDirSync) {
        syncOk = false;
        syncErr = ERROR_IO_DEVICE;
    } else {
        // On NTFS, FlushFileBuffers on a directory handle opened with FILE_ADD_FILE (write metadata)
        // flushes the directory's metadata; if the filesystem rejects directory flush with
        // ERROR_ACCESS_DENIED (e.g. non-elevated volume policy), flush the renamed target file
        // with FILE_WRITE_ATTRIBUTES/GENERIC_WRITE to ensure its NTFS MFT entry is committed.
        if (!::FlushFileBuffers(m_state->dirHandle)) {
            const DWORD dirErr = ::GetLastError();
            if (dirErr == ERROR_ACCESS_DENIED) {
                HANDLE targetH = ::CreateFileW(
                    targetFull.c_str(),
                    FILE_WRITE_DATA | FILE_WRITE_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr,
                    OPEN_EXISTING,
                    FILE_FLAG_OPEN_REPARSE_POINT,
                    nullptr);
                if (targetH != INVALID_HANDLE_VALUE) {
                    if (!::FlushFileBuffers(targetH)) {
                        syncOk = false;
                        syncErr = ::GetLastError();
                    }
                    ::CloseHandle(targetH);
                } else {
                    syncOk = false;
                    syncErr = ::GetLastError();
                }
            } else {
                syncOk = false;
                syncErr = dirErr;
            }
        }
    }

    m_state->status = PublicationStatus::Committed;
    m_state->error = PublicationErrc::None;
    m_state->cleanup = PublicationCleanup::NotNeeded;
    if (!syncOk) {
        m_state->durability = PublicationDurability::Unconfirmed;
        m_state->durabilityNative = static_cast<std::int64_t>(syncErr);
    } else {
        m_state->durability = PublicationDurability::Confirmed;
        m_state->durabilityNative.reset();
    }
    return m_state->makeReceipt();
}

FilePublicationReceipt FilePublication::abandon() noexcept
{
    if (!m_state) {
        return FilePublicationReceipt{
            PublicationStatus::Abandoned, PublicationErrc::InvalidState,
            PublicationDurability::NotApplicable, PublicationCleanup::NotNeeded, true};
    }
    if (m_state->commitAttempted ||
        m_state->status == PublicationStatus::Committed ||
        m_state->status == PublicationStatus::NotCommitted ||
        m_state->status == PublicationStatus::Unresolved) {
        return m_state->makeReceipt(/*rejected=*/true);
    }

    if (m_state->stagingHandle != INVALID_HANDLE_VALUE) {
        ::CloseHandle(m_state->stagingHandle);
        m_state->stagingHandle = INVALID_HANDLE_VALUE;
    }
    if (m_state->borrowedPriorFile != nullptr) {
        detail::FileInternalAccess::unclaimBoundObservation(*m_state->borrowedPriorFile, /*releaseBinding=*/false);
        m_state->borrowedPriorFile = nullptr;
    }
    if (m_state->status != PublicationStatus::Abandoned) {
        m_state->status = PublicationStatus::Abandoned;
        m_state->error = PublicationErrc::None;
    }
    m_state->trySafeCleanup();
    return m_state->makeReceipt();
}

FilePublicationReceipt FilePublication::reconcile() noexcept
{
    if (!m_state) {
        return FilePublicationReceipt{
            PublicationStatus::Abandoned, PublicationErrc::InvalidState,
            PublicationDurability::NotApplicable, PublicationCleanup::NotNeeded, true};
    }
    if (m_state->status == PublicationStatus::Unresolved) {
        const auto cur = statTargetInPinnedDir(m_state->dirHandle, m_state->targetNameW);
        if (cur.has_value() && cur->exists &&
            cur->dev == m_state->stagingDev && cur->ino == m_state->stagingIno) {
            m_state->status = PublicationStatus::Committed;
            m_state->error = PublicationErrc::None;
            m_state->durability = PublicationDurability::Unconfirmed;
            m_state->cleanup = PublicationCleanup::NotNeeded;
            if (m_state->pendingRecordCounted) {
                g_activePendingRecords.fetch_sub(1, std::memory_order_relaxed);
                m_state->pendingRecordCounted = false;
            }
            return m_state->makeReceipt();
        }
        return m_state->makeReceipt();
    }
    if (m_state->status == PublicationStatus::Abandoned || m_state->status == PublicationStatus::NotCommitted) {
        if (m_state->cleanup == PublicationCleanup::Pending || m_state->cleanup == PublicationCleanup::Failed) {
            m_state->trySafeCleanup();
        }
        return m_state->makeReceipt();
    }
    return m_state->makeReceipt();
}

FilePublicationReceipt FilePublication::receipt() const noexcept
{
    if (!m_state) {
        return FilePublicationReceipt{
            PublicationStatus::Abandoned, PublicationErrc::InvalidState,
            PublicationDurability::NotApplicable, PublicationCleanup::NotNeeded};
    }
    return m_state->makeReceipt();
}

} // namespace TianShu::IO
