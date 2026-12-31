#include <tianshu/io/file_staging.hpp>
#include <tianshu/io/file_publication.hpp>

#include <optional>
#include <utility>

namespace TianShu::IO {
namespace {

FileStagingCreateErrc mapCreateErr(PublicationErrc e) noexcept
{
    switch (e) {
    case PublicationErrc::InvalidPath:
        return FileStagingCreateErrc::InvalidPath;
    case PublicationErrc::PermissionDenied:
        return FileStagingCreateErrc::PermissionDenied;
    case PublicationErrc::PendingLimitReached:
        return FileStagingCreateErrc::PendingLimitReached;
    default:
        return FileStagingCreateErrc::IoError;
    }
}

WriteErrc mapWriteErrc(PublicationErrc e) noexcept
{
    switch (e) {
    case PublicationErrc::PermissionDenied:
        return WriteErrc::PermissionDenied;
    case PublicationErrc::InvalidPath:
        return WriteErrc::InvalidRange;
    default:
        return WriteErrc::TargetFailure;
    }
}

DurabilityStatus mapDurability(PublicationDurability d) noexcept
{
    switch (d) {
    case PublicationDurability::NotApplicable:
        return DurabilityStatus::NotApplicable;
    case PublicationDurability::Confirmed:
        return DurabilityStatus::Confirmed;
    case PublicationDurability::Unconfirmed:
        return DurabilityStatus::Unconfirmed;
    case PublicationDurability::Failed:
        return DurabilityStatus::Failed;
    }
    return DurabilityStatus::NotApplicable;
}

CleanupStatus mapCleanup(PublicationCleanup c) noexcept
{
    switch (c) {
    case PublicationCleanup::NotNeeded:
        return CleanupStatus::NotNeeded;
    case PublicationCleanup::Pending:
        return CleanupStatus::Pending;
    case PublicationCleanup::Completed:
        return CleanupStatus::Completed;
    case PublicationCleanup::Failed:
        return CleanupStatus::Failed;
    case PublicationCleanup::OwnershipUncertain:
        return CleanupStatus::OwnershipUncertain;
    }
    return CleanupStatus::OwnershipUncertain;
}

StagingFailureReason mapPubError(PublicationErrc e) noexcept
{
    switch (e) {
    case PublicationErrc::None:
        return StagingFailureReason::None;
    case PublicationErrc::AlreadyExists:
    case PublicationErrc::VersionConflict:
        return StagingFailureReason::CommitConflict;
    case PublicationErrc::CapabilityUnsupported:
        return StagingFailureReason::CapabilityUnsupported;
    case PublicationErrc::ReceiptLost:
        return StagingFailureReason::ReceiptLost;
    case PublicationErrc::StagingReplaced:
        return StagingFailureReason::VerifyFailed;
    case PublicationErrc::InvalidState:
        return StagingFailureReason::InvalidState;
    default:
        return StagingFailureReason::TargetFailure;
    }
}

CommitReceipt mapPublicationReceipt(
    const FilePublicationReceipt& r,
    const std::optional<WriteError>& firstWriteError,
    StagingFailureReason overrideReason = StagingFailureReason::None) noexcept
{
    const auto cleanup = mapCleanup(r.cleanup());
    switch (r.status()) {
    case PublicationStatus::PendingWrite:
        return CommitReceipt::pending(StagingState::PendingWrite);
    case PublicationStatus::Writing:
        return CommitReceipt::pending(StagingState::Writing);
    case PublicationStatus::PendingVerify:
        return CommitReceipt::pending(StagingState::PendingVerify);
    case PublicationStatus::ReadyToCommit:
        return CommitReceipt::pending(StagingState::ReadyToCommit);
    case PublicationStatus::Committed:
        return CommitReceipt::committed(
            mapDurability(r.durability()), cleanup, r.durabilityNativeCode(), r.cleanupNativeCode());
    case PublicationStatus::Unresolved:
        return CommitReceipt::unresolved(
            StagingFailure{mapPubError(r.error()), firstWriteError, r.primaryNativeCode()},
            cleanup,
            r.cleanupNativeCode());
    case PublicationStatus::NotCommitted:
        return CommitReceipt::notCommitted(
            StagingFailure{mapPubError(r.error()), firstWriteError, r.primaryNativeCode()},
            cleanup,
            r.cleanupNativeCode());
    case PublicationStatus::Abandoned: {
        StagingFailureReason reason = overrideReason != StagingFailureReason::None
            ? overrideReason
            : (firstWriteError.has_value()
                ? StagingFailureReason::WriteFailed
                : (r.error() == PublicationErrc::None
                    ? StagingFailureReason::CallerAbandoned
                    : mapPubError(r.error())));
        return CommitReceipt::abandoned(
            StagingFailure{reason, firstWriteError, r.primaryNativeCode()},
            cleanup,
            r.cleanupNativeCode());
    }
    }
    return CommitReceipt::abandoned(
        StagingFailure{StagingFailureReason::TargetFailure, firstWriteError, r.primaryNativeCode()},
        cleanup,
        r.cleanupNativeCode());
}

} // namespace

struct FileStagingWriter::Impl
{
    FilePublication* publication = nullptr;
    bool borrowActive = false;
    bool finished = false;
    std::optional<WriteError> firstError;
};

struct FileStaging::Impl
{
    FilePublication publication;
    FileStagingWriter::Impl writerState;
    FileStagingWriter writer;
    bool writerUsed = false;
    StagingFailureReason abandonReason = StagingFailureReason::None;
    CommitReceipt lastReceipt;

    explicit Impl(FilePublication&& pub) noexcept
        : publication(std::move(pub))
        , writerState{&publication, false, false, std::nullopt}
        , writer(&writerState)
        , lastReceipt(CommitReceipt::pending(StagingState::PendingWrite))
    {
    }
};

std::expected<std::size_t, WriteError> FileStagingWriter::write(
    std::span<const std::byte> source) noexcept
{
    if (m_impl == nullptr || !m_impl->borrowActive || m_impl->finished || m_impl->firstError.has_value()) {
        return std::unexpected(WriteError::closed());
    }
    auto res = m_impl->publication->writeBytes(source);
    if (!res) {
        const auto err = WriteError::writeFailure(
            mapWriteErrc(res.error().code), res.error().accepted, res.error().nativeCode);
        m_impl->firstError = err;
        return std::unexpected(err);
    }
    return *res;
}

std::expected<void, WriteError> FileStagingWriter::finish() noexcept
{
    if (m_impl == nullptr) {
        return std::unexpected(WriteError::closed());
    }
    if (m_impl->firstError.has_value()) {
        return std::unexpected(*m_impl->firstError);
    }
    if (m_impl->finished) {
        return {};
    }
    if (!m_impl->borrowActive) {
        return std::unexpected(WriteError::closed());
    }
    auto res = m_impl->publication->finishWrite();
    if (!res) {
        const auto err = WriteError::finishFailure(
            mapWriteErrc(res.error().code), res.error().nativeCode);
        m_impl->firstError = err;
        return std::unexpected(err);
    }
    m_impl->finished = true;
    return {};
}

FileStaging::FileStaging(std::unique_ptr<Impl> impl) noexcept
    : m_impl(std::move(impl))
{
}

FileStaging::~FileStaging() noexcept = default;

std::expected<std::unique_ptr<FileStaging>, FileStagingCreateErrc> FileStaging::create(
    const std::filesystem::path& targetPath, FileStagingPolicy policy) noexcept
{
    // Prior-read version protection MUST be rejected BEFORE creating any staging side effects!
    if (policy == FileStagingPolicy::ReplacePriorReadVersion) {
        return std::unexpected(FileStagingCreateErrc::PriorReadRequiresFileHandle);
    }

    PublicationPolicy pubPolicy = PublicationPolicy::CreateNew;
    switch (policy) {
    case FileStagingPolicy::CreateNew:
        pubPolicy = PublicationPolicy::CreateNew;
        break;
    case FileStagingPolicy::Replace:
        pubPolicy = PublicationPolicy::Replace;
        break;
    case FileStagingPolicy::ReplaceIfUnchangedSinceCreate:
        pubPolicy = PublicationPolicy::ReplaceIfUnchangedSinceCreate;
        break;
    case FileStagingPolicy::ReplacePriorReadVersion:
        return std::unexpected(FileStagingCreateErrc::PriorReadRequiresFileHandle);
    }

    auto pub = FilePublication::create(targetPath, {pubPolicy});
    if (!pub) {
        return std::unexpected(mapCreateErr(pub.error()));
    }

    try {
        auto impl = std::make_unique<Impl>(std::move(*pub));
        return std::unique_ptr<FileStaging>(new FileStaging(std::move(impl)));
    } catch (...) {
        return std::unexpected(FileStagingCreateErrc::IoError);
    }
}

FileStagingWriter* FileStaging::beginWriteBorrow() noexcept
{
    if (!m_impl || m_impl->writerUsed || m_impl->lastReceipt.state() != StagingState::PendingWrite) {
        return nullptr;
    }
    m_impl->writerUsed = true;
    m_impl->writerState.borrowActive = true;
    m_impl->lastReceipt = CommitReceipt::pending(StagingState::Writing);
    return &m_impl->writer;
}

CommitReceipt FileStaging::endWriteBorrow(bool callbackReturnedTrue, bool callbackThrew) noexcept
{
    m_impl->writerState.borrowActive = false;

    // First recorded write/finish error ALWAYS takes priority over callback exception or return false!
    if (m_impl->writerState.firstError.has_value()) {
        m_impl->abandonReason = StagingFailureReason::WriteFailed;
        const auto pubRec = m_impl->publication.abandon();
        m_impl->lastReceipt = mapPublicationReceipt(
            pubRec, m_impl->writerState.firstError, StagingFailureReason::WriteFailed);
        return m_impl->lastReceipt;
    }

    if (callbackThrew || !callbackReturnedTrue || !m_impl->writerState.finished) {
        m_impl->abandonReason = callbackThrew
            ? StagingFailureReason::CallbackFailed
            : StagingFailureReason::CallerAbandoned;
        const auto pubRec = m_impl->publication.abandon();
        m_impl->lastReceipt = mapPublicationReceipt(
            pubRec, std::nullopt, m_impl->abandonReason);
        return m_impl->lastReceipt;
    }

    m_impl->lastReceipt = CommitReceipt::pending(StagingState::PendingVerify);
    return m_impl->lastReceipt;
}

CommitReceipt FileStaging::verify() noexcept
{
    if (!m_impl || m_impl->writerState.borrowActive ||
        m_impl->lastReceipt.state() != StagingState::PendingVerify) {
        return CommitReceipt::rejected(receipt(), StagingFailureReason::InvalidState);
    }
    const auto pubRec = m_impl->publication.verify();
    m_impl->lastReceipt = mapPublicationReceipt(pubRec, m_impl->writerState.firstError);
    return m_impl->lastReceipt;
}

CommitReceipt FileStaging::commit() noexcept
{
    if (!m_impl || m_impl->writerState.borrowActive ||
        m_impl->lastReceipt.state() != StagingState::ReadyToCommit) {
        return CommitReceipt::rejected(receipt(), StagingFailureReason::InvalidState);
    }
    const auto pubRec = m_impl->publication.commit();
    m_impl->lastReceipt = mapPublicationReceipt(pubRec, m_impl->writerState.firstError);
    return m_impl->lastReceipt;
}

CommitReceipt FileStaging::abandon() noexcept
{
    if (!m_impl || m_impl->writerState.borrowActive) {
        return CommitReceipt::rejected(receipt(), StagingFailureReason::InvalidState);
    }
    const auto st = m_impl->lastReceipt.state();
    if (st == StagingState::Committed || st == StagingState::NotCommitted ||
        st == StagingState::Unresolved || st == StagingState::Committing) {
        return CommitReceipt::rejected(m_impl->lastReceipt, StagingFailureReason::InvalidState);
    }
    if (st == StagingState::Abandoned) {
        return m_impl->lastReceipt;
    }
    m_impl->abandonReason = StagingFailureReason::CallerAbandoned;
    const auto pubRec = m_impl->publication.abandon();
    m_impl->lastReceipt = mapPublicationReceipt(
        pubRec, m_impl->writerState.firstError, m_impl->abandonReason);
    return m_impl->lastReceipt;
}

CommitReceipt FileStaging::reconcile() noexcept
{
    if (!m_impl || m_impl->writerState.borrowActive) {
        return CommitReceipt::rejected(receipt(), StagingFailureReason::InvalidState);
    }
    const auto pubRec = m_impl->publication.reconcile();
    m_impl->lastReceipt = mapPublicationReceipt(
        pubRec, m_impl->writerState.firstError, m_impl->abandonReason);
    return m_impl->lastReceipt;
}

CommitReceipt FileStaging::receipt() const noexcept
{
    if (!m_impl) {
        return CommitReceipt::abandoned(
            StagingFailure{StagingFailureReason::InvalidState}, CleanupStatus::NotNeeded);
    }
    return m_impl->lastReceipt;
}

} // namespace TianShu::IO
