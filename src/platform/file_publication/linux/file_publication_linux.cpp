#include "file_publication_internal.hpp"
#include "../files/files_internal.hpp"

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <linux/fs.h>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace TianShu::IO {
namespace {

std::atomic<std::uint64_t> g_stagingCounter{1};
std::atomic<std::size_t> g_activePendingRecords{0};

bool hasEmbeddedNul(const std::filesystem::path& p) noexcept
{
    const auto& n = p.native();
    return n.empty() || n.find('\0') != std::string::npos;
}

PublicationErrc mapErrno(int err) noexcept
{
    switch (err) {
    case EACCES:
    case EPERM:
    case EROFS:
        return PublicationErrc::PermissionDenied;
    case EEXIST:
        return PublicationErrc::AlreadyExists;
    case ENOSYS:
    case EINVAL:
    case ENOTSUP:
#if defined(EOPNOTSUPP) && (EOPNOTSUPP != ENOTSUP)
    case EOPNOTSUPP:
#endif
        return PublicationErrc::CapabilityUnsupported;
    default:
        return PublicationErrc::IoError;
    }
}

int doRenameat2(int olddirfd, const char* oldpath, int newdirfd, const char* newpath, unsigned flags) noexcept
{
#ifdef SYS_renameat2
    return static_cast<int>(::syscall(SYS_renameat2, olddirfd, oldpath, newdirfd, newpath, flags));
#else
    if (flags != 0) {
        errno = ENOSYS;
        return -1;
    }
    return ::renameat(olddirfd, oldpath, newdirfd, newpath);
#endif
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

std::expected<TargetVersionSnap, int> statTargetInDir(int dirFd, const char* name) noexcept
{
    struct stat st{};
    if (::fstatat(dirFd, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
        if (errno == ENOENT) {
            return TargetVersionSnap{false, 0, 0, 0, 0, 0, 0, 0};
        }
        return std::unexpected(errno);
    }
    return TargetVersionSnap{
        true,
        static_cast<std::uint64_t>(st.st_dev),
        static_cast<std::uint64_t>(st.st_ino),
        st.st_size >= 0 ? static_cast<std::uint64_t>(st.st_size) : 0,
        static_cast<std::int64_t>(st.st_mtim.tv_sec),
        static_cast<std::int64_t>(st.st_mtim.tv_nsec),
        static_cast<std::int64_t>(st.st_ctim.tv_sec),
        static_cast<std::int64_t>(st.st_ctim.tv_nsec)};
}

} // namespace

namespace detail {

struct FilePublicationState
{
    int dirFd = -1;
    int stagingFd = -1;
    std::string targetName;
    std::string stagingName;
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
        if (stagingFd >= 0) {
            ::close(stagingFd);
            stagingFd = -1;
        }
        // Only clean up staging object automatically if NOT unresolved and still ours!
        if (status != PublicationStatus::Unresolved && status != PublicationStatus::Committed) {
            trySafeCleanup();
        }
        if (pendingRecordCounted) {
            g_activePendingRecords.fetch_sub(1, std::memory_order_relaxed);
            pendingRecordCounted = false;
        }
        if (dirFd >= 0) {
            ::close(dirFd);
            dirFd = -1;
        }
    }

    bool verifyStagingIdentityMatches() const noexcept
    {
        if (dirFd < 0 || stagingName.empty()) {
            return false;
        }
        struct stat st{};
        if (::fstatat(dirFd, stagingName.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0) {
            return false;
        }
        return static_cast<std::uint64_t>(st.st_dev) == stagingDev &&
               static_cast<std::uint64_t>(st.st_ino) == stagingIno;
    }

    void trySafeCleanup() noexcept
    {
        if (cleanup == PublicationCleanup::Completed || cleanup == PublicationCleanup::NotNeeded) {
            return;
        }
        if (dirFd < 0 || stagingName.empty()) {
            cleanup = PublicationCleanup::NotNeeded;
            return;
        }
        // PAL04: NEVER unlink a rebound staging filename belonging to another inode!
        if (!verifyStagingIdentityMatches()) {
            struct stat st{};
            if (::fstatat(dirFd, stagingName.c_str(), &st, AT_SYMLINK_NOFOLLOW) != 0 && errno == ENOENT) {
                cleanup = PublicationCleanup::Completed;
            } else {
                cleanup = PublicationCleanup::OwnershipUncertain;
            }
            return;
        }
        if (faultHooks != nullptr && faultHooks->failCleanupUnlink) {
            cleanup = PublicationCleanup::Failed;
            cleanupNative = EIO;
            return;
        }
        if (::unlinkat(dirFd, stagingName.c_str(), 0) != 0) {
            const int err = errno;
            if (err == ENOENT) {
                cleanup = PublicationCleanup::Completed;
            } else {
                cleanup = PublicationCleanup::Failed;
                cleanupNative = err;
            }
            return;
        }
        cleanup = PublicationCleanup::Completed;
        cleanupNative.reset();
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
    return pub.m_state ? pub.m_state->stagingName : std::string{};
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
    const auto parent = targetPath.has_parent_path() ? targetPath.parent_path() : std::filesystem::path{"."};
    int dirFd = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dirFd < 0) {
        return std::unexpected(mapErrno(errno));
    }
    ::close(dirFd);
    // Standard Linux VFS supports atomic CreateNew (RENAME_NOREPLACE), atomic Replace (renameat2),
    // and directory fsync, but does NOT provide kernel atomic compare-and-swap replace against a prior version.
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

    const auto filename = targetPath.filename();
    const std::string targetName = filename.string();
    if (targetName.empty() || targetName == "." || targetName == ".." ||
        targetName.find('/') != std::string::npos) {
        return std::unexpected(PublicationErrc::InvalidPath);
    }
    const auto parent = targetPath.has_parent_path() ? targetPath.parent_path() : std::filesystem::path{"."};

    // Pin parent directory fd BEFORE creating any staging artifact (PAL04).
    int dirFd = -1;
    do {
        dirFd = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    } while (dirFd < 0 && errno == EINTR);
    if (dirFd < 0) {
        return std::unexpected(mapErrno(errno));
    }

    TargetVersionSnap expectedSnap{};
    bool hasExpected = false;

    if (policy == PublicationPolicy::ReplacePriorReadVersion) {
        if (priorFile == nullptr) {
            ::close(dirFd);
            return std::unexpected(PublicationErrc::EvidenceMissing);
        }
        auto claimed = detail::FileInternalAccess::claimBoundObservation(*priorFile);
        if (!claimed) {
            ::close(dirFd);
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
        auto snap = statTargetInDir(dirFd, targetName.c_str());
        if (!snap) {
            ::close(dirFd);
            return std::unexpected(mapErrno(snap.error()));
        }
        expectedSnap = *snap;
        hasExpected = true;
    }

    // Create exclusive staging file inside pinned dirFd.
    int stagingFd = -1;
    std::string stagingName;
    for (int attempt = 0; attempt < 32; ++attempt) {
        const std::uint64_t seq = g_stagingCounter.fetch_add(1, std::memory_order_relaxed);
        stagingName = ".tianshu_stage_" + std::to_string(::getpid()) + "_" + std::to_string(seq);
        stagingFd = ::openat(
            dirFd, stagingName.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, mode_t{0600});
        if (stagingFd >= 0) {
            break;
        }
        if (errno != EEXIST) {
            const int err = errno;
            if (priorFile != nullptr) {
                detail::FileInternalAccess::unclaimBoundObservation(*priorFile, false);
            }
            ::close(dirFd);
            return std::unexpected(mapErrno(err));
        }
    }
    if (stagingFd < 0) {
        if (priorFile != nullptr) {
            detail::FileInternalAccess::unclaimBoundObservation(*priorFile, false);
        }
        ::close(dirFd);
        return std::unexpected(PublicationErrc::IoError);
    }

    struct stat st{};
    if (::fstat(stagingFd, &st) != 0) {
        const int err = errno;
        ::close(stagingFd);
        ::unlinkat(dirFd, stagingName.c_str(), 0);
        ::close(dirFd);
        if (priorFile != nullptr) {
            detail::FileInternalAccess::unclaimBoundObservation(*priorFile, false);
        }
        return std::unexpected(mapErrno(err));
    }

    try {
        auto state = std::make_unique<detail::FilePublicationState>();
        state->dirFd = dirFd;
        state->stagingFd = stagingFd;
        state->targetName = targetName;
        state->stagingName = stagingName;
        state->stagingDev = static_cast<std::uint64_t>(st.st_dev);
        state->stagingIno = static_cast<std::uint64_t>(st.st_ino);
        state->policy = policy;
        state->hasExpectedTarget = hasExpected;
        state->expectedTarget = expectedSnap;
        state->borrowedPriorFile = priorFile;
        state->status = PublicationStatus::Writing;
        return state;
    } catch (...) {
        ::close(stagingFd);
        ::unlinkat(dirFd, stagingName.c_str(), 0);
        ::close(dirFd);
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
        // Prior-read protection REQUIRES passing the original bound File&.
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
    if (!m_state || m_state->status != PublicationStatus::Writing || m_state->stagingFd < 0) {
        return std::unexpected(PublicationWriteError{PublicationErrc::InvalidState, std::size_t{0}, std::nullopt});
    }
    if (data.empty()) {
        return std::size_t{0};
    }

    ssize_t n = 0;
    do {
        n = ::write(m_state->stagingFd, data.data(), data.size());
    } while (n < 0 && errno == EINTR);

    if (n < 0) {
        const int err = errno;
        m_state->status = PublicationStatus::Abandoned;
        m_state->error = PublicationErrc::WriteFailed;
        m_state->primaryNative = err;
        ::close(m_state->stagingFd);
        m_state->stagingFd = -1;
        m_state->trySafeCleanup();
        std::optional<std::size_t> accepted = std::nullopt;
        if (err == EBADF || err == EACCES || err == EINVAL) {
            accepted = std::size_t{0};
        }
        return std::unexpected(PublicationWriteError{PublicationErrc::WriteFailed, accepted, err});
    }
    return static_cast<std::size_t>(n);
}

std::expected<void, PublicationWriteError> FilePublication::finishWrite() noexcept
{
    if (!m_state) {
        return std::unexpected(PublicationWriteError{PublicationErrc::InvalidState, std::nullopt, std::nullopt});
    }
    if (m_state->finishSucceeded) {
        return {};
    }
    if (m_state->status != PublicationStatus::Writing || m_state->stagingFd < 0) {
        return std::unexpected(PublicationWriteError{
            m_state->error != PublicationErrc::None ? m_state->error : PublicationErrc::InvalidState,
            std::nullopt,
            m_state->primaryNative});
    }

    int rc = 0;
    do {
        rc = ::fsync(m_state->stagingFd);
    } while (rc != 0 && errno == EINTR);
    const int syncErr = rc != 0 ? errno : 0;

    const int closeRc = ::close(m_state->stagingFd);
    const int closeErr = closeRc != 0 ? errno : 0;
    m_state->stagingFd = -1;

    if (syncErr != 0 || closeErr != 0) {
        const int err = syncErr != 0 ? syncErr : closeErr;
        m_state->status = PublicationStatus::Abandoned;
        m_state->error = PublicationErrc::FinishFailed;
        m_state->primaryNative = err;
        m_state->trySafeCleanup();
        return std::unexpected(PublicationWriteError{PublicationErrc::FinishFailed, std::nullopt, err});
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

    // Re-check staging identity inside pinned dirFd right before commit (PAL04).
    if (!m_state->verifyStagingIdentityMatches()) {
        m_state->commitAttempted = true;
        m_state->status = PublicationStatus::NotCommitted;
        m_state->error = PublicationErrc::StagingReplaced;
        m_state->cleanup = PublicationCleanup::OwnershipUncertain;
        return m_state->makeReceipt();
    }

    // Conditional version replacement checks before irreversible rename.
    if (m_state->hasExpectedTarget) {
        const auto curTarget = statTargetInDir(m_state->dirFd, m_state->targetName.c_str());
        if (!curTarget) {
            m_state->commitAttempted = true;
            m_state->status = PublicationStatus::NotCommitted;
            m_state->error = mapErrno(curTarget.error());
            m_state->primaryNative = curTarget.error();
            m_state->trySafeCleanup();
            return m_state->makeReceipt();
        }
        if (!(*curTarget == m_state->expectedTarget)) {
            m_state->commitAttempted = true;
            m_state->status = PublicationStatus::NotCommitted;
            m_state->error = PublicationErrc::VersionConflict;
            m_state->trySafeCleanup();
            return m_state->makeReceipt();
        }
        // Standard Linux VFS has no atomic compare-and-swap rename against an arbitrary prior version.
        // Refuse to weaken guarantee via racy check-then-rename unless simulated atomic backend is active!
        if (m_state->faultHooks == nullptr || !m_state->faultHooks->simulateAtomicVersionCas) {
            m_state->commitAttempted = true;
            m_state->status = PublicationStatus::NotCommitted;
            m_state->error = PublicationErrc::CapabilityUnsupported;
            m_state->trySafeCleanup();
            return m_state->makeReceipt();
        }
    }

    m_state->commitAttempted = true;
    const unsigned renameFlags = (m_state->policy == PublicationPolicy::CreateNew) ? RENAME_NOREPLACE : 0u;
    if (m_state->faultHooks != nullptr) {
        ++m_state->faultHooks->renameCalls;
    }

    const int rc = doRenameat2(
        m_state->dirFd,
        m_state->stagingName.c_str(),
        m_state->dirFd,
        m_state->targetName.c_str(),
        renameFlags);

    if (rc != 0) {
        const int err = errno;
        m_state->status = PublicationStatus::NotCommitted;
        m_state->error = mapErrno(err);
        m_state->primaryNative = err;
        m_state->trySafeCleanup();
        return m_state->makeReceipt();
    }

    m_state->actuallyRenamed = true;
    if (m_state->borrowedPriorFile != nullptr) {
        detail::FileInternalAccess::unclaimBoundObservation(*m_state->borrowedPriorFile, /*releaseBinding=*/true);
        m_state->borrowedPriorFile = nullptr;
    }

    // Controlled fault injection: lost commit receipt -> Unresolved (preserve recovery material, no replay!).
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

    // Directory fsync confirms durability separately from publication visibility (PAL04).
    int syncRc = 0;
    int syncErr = 0;
    if (m_state->faultHooks != nullptr && m_state->faultHooks->failDirSync) {
        syncRc = -1;
        syncErr = EIO;
    } else {
        do {
            syncRc = ::fsync(m_state->dirFd);
        } while (syncRc != 0 && errno == EINTR);
        syncErr = syncRc != 0 ? errno : 0;
    }

    m_state->status = PublicationStatus::Committed;
    m_state->error = PublicationErrc::None;
    m_state->cleanup = PublicationCleanup::NotNeeded;
    if (syncRc != 0) {
        m_state->durability = PublicationDurability::Unconfirmed;
        m_state->durabilityNative = syncErr;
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
    // Once commit has been attempted (Committed / NotCommitted / Unresolved), abandon cannot overwrite outcome!
    if (m_state->commitAttempted ||
        m_state->status == PublicationStatus::Committed ||
        m_state->status == PublicationStatus::NotCommitted ||
        m_state->status == PublicationStatus::Unresolved) {
        return m_state->makeReceipt(/*rejected=*/true);
    }

    if (m_state->stagingFd >= 0) {
        ::close(m_state->stagingFd);
        m_state->stagingFd = -1;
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
        // Reconcile queries target identity inside pinned dirFd WITHOUT EVER re-issuing rename!
        const auto cur = statTargetInDir(m_state->dirFd, m_state->targetName.c_str());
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
