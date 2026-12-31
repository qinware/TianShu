#include "ipc_internal.hpp"

#include <atomic>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#include <unordered_map>

namespace TianShu::IPC {

namespace detail {

namespace {
std::atomic<std::uint64_t> g_nextTransferId{1};
std::atomic<std::size_t> g_liveOpenFds{0};

void closeTrackedFd(int& fd) noexcept
{
    if (fd >= 0) {
        (void)::close(fd);
        fd = -1;
        g_liveOpenFds.fetch_sub(1, std::memory_order_relaxed);
    }
}
} // namespace

struct EndpointState
{
    std::mutex mutex;
    int fd = -1;
    EndpointCapabilities caps{};
    std::unordered_map<std::uint64_t, HandleTransferReceipt> pendingTransfers;
    std::optional<std::size_t> injectPartialDisconnectAfterBytes = std::nullopt;

    ~EndpointState() noexcept
    {
        closeTrackedFd(fd);
    }
};

const void* EndpointInternalAccess::stateIdentity(const Endpoint& ep) noexcept
{
    return ep.m_state.get();
}

int EndpointInternalAccess::nativeFd(const Endpoint& ep) noexcept
{
    if (!ep.m_state) {
        return -1;
    }
    std::lock_guard<std::mutex> lock(ep.m_state->mutex);
    return ep.m_state->fd;
}

bool EndpointInternalAccess::consumeLocalOwnership(Endpoint& ep) noexcept
{
    if (!ep.m_state) {
        return false;
    }
    std::lock_guard<std::mutex> lock(ep.m_state->mutex);
    if (ep.m_state->fd < 0) {
        return false;
    }
    closeTrackedFd(ep.m_state->fd);
    return true;
}

void IpcTestAccess::injectPartialSendThenDisconnect(
    Endpoint& ep, std::size_t firstChunkBytes) noexcept
{
    if (ep.m_state) {
        std::lock_guard<std::mutex> lock(ep.m_state->mutex);
        ep.m_state->injectPartialDisconnectAfterBytes = firstChunkBytes;
    }
}

std::size_t IpcTestAccess::liveOpenFdCount() noexcept
{
    return g_liveOpenFds.load(std::memory_order_relaxed);
}

} // namespace detail

namespace {

IpcError mapSendRecvErrno(int err) noexcept
{
    if (err == EPIPE || err == ECONNRESET) {
        return IpcError{IpcErrc::Disconnected, err};
    }
    if (err == EAGAIN || err == EWOULDBLOCK) {
        return IpcError{IpcErrc::WouldBlock, err};
    }
    if (err == EMSGSIZE) {
        return IpcError{IpcErrc::MessageTooLarge, err};
    }
    return IpcError{IpcErrc::IoError, err};
}

} // namespace

Endpoint::Endpoint(std::shared_ptr<detail::EndpointState> state) noexcept
    : m_state(std::move(state))
{
}

Endpoint::Endpoint(Endpoint&& other) noexcept
    : m_state(std::move(other.m_state))
{
}

Endpoint::~Endpoint() noexcept = default;

std::expected<std::pair<Endpoint, Endpoint>, IpcError> Endpoint::createPair(
    EndpointPairOptions options) noexcept
{
    if (options.maxPayloadBytes == 0 || options.maxAttachments > 64) {
        return std::unexpected(IpcError{IpcErrc::InvalidArgument, std::nullopt});
    }

    const int sockType =
        (options.mode == EndpointMode::Message ? SOCK_SEQPACKET : SOCK_STREAM) | SOCK_CLOEXEC;
    int fds[2] = {-1, -1};
    if (::socketpair(AF_UNIX, sockType, 0, fds) != 0) {
        const int err = errno;
        return std::unexpected(IpcError{
            (err == EPROTONOSUPPORT || err == EOPNOTSUPP) ? IpcErrc::Unsupported : IpcErrc::IoError,
            err});
    }

    try {
        EndpointCapabilities caps{};
        caps.mode = options.mode;
        caps.maxPayloadBytes = options.maxPayloadBytes;
        caps.maxAttachments = options.maxAttachments;
        caps.maxPendingTransfers = options.maxPendingTransfers;
        caps.supportsHalfClose = true;
        caps.supportsHandleTransfer = true;
        caps.supportsConfirmedTransfer = options.enableConfirmationProtocol;

        auto s0 = std::make_shared<detail::EndpointState>();
        s0->fd = fds[0];
        s0->caps = caps;
        s0->pendingTransfers.reserve(options.maxPendingTransfers);
        detail::g_liveOpenFds.fetch_add(1, std::memory_order_relaxed);

        auto s1 = std::make_shared<detail::EndpointState>();
        s1->fd = fds[1];
        s1->caps = caps;
        s1->pendingTransfers.reserve(options.maxPendingTransfers);
        detail::g_liveOpenFds.fetch_add(1, std::memory_order_relaxed);

        return std::pair<Endpoint, Endpoint>(Endpoint(std::move(s0)), Endpoint(std::move(s1)));
    } catch (...) {
        (void)::close(fds[0]);
        (void)::close(fds[1]);
        return std::unexpected(IpcError{IpcErrc::IoError, ENOMEM});
    }
}

std::expected<Endpoint, IpcError> Endpoint::openInheritedSlot(
    int slot, EndpointPairOptions options) noexcept
{
    if (slot < 0 || options.maxPayloadBytes == 0 || options.maxAttachments > 64) {
        return std::unexpected(IpcError{IpcErrc::InvalidArgument, std::nullopt});
    }

    if (::fcntl(slot, F_GETFD) < 0) {
        return std::unexpected(IpcError{IpcErrc::InvalidArgument, errno});
    }

    int actualType = 0;
    socklen_t typeLen = sizeof(actualType);
    if (::getsockopt(slot, SOL_SOCKET, SO_TYPE, &actualType, &typeLen) != 0) {
        return std::unexpected(IpcError{IpcErrc::InvalidArgument, errno});
    }

    const int expectedType = (options.mode == EndpointMode::Message) ? SOCK_SEQPACKET : SOCK_STREAM;
    if (actualType != expectedType) {
        return std::unexpected(IpcError{IpcErrc::Unsupported, std::nullopt});
    }

    (void)::fcntl(slot, F_SETFD, FD_CLOEXEC);

    try {
        auto s = std::make_shared<detail::EndpointState>();
        s->fd = slot;
        s->caps.mode = options.mode;
        s->caps.maxPayloadBytes = options.maxPayloadBytes;
        s->caps.maxAttachments = options.maxAttachments;
        s->caps.maxPendingTransfers = options.maxPendingTransfers;
        s->caps.supportsHalfClose = true;
        s->caps.supportsHandleTransfer = true;
        s->caps.supportsConfirmedTransfer = options.enableConfirmationProtocol;
        s->pendingTransfers.reserve(options.maxPendingTransfers);
        detail::g_liveOpenFds.fetch_add(1, std::memory_order_relaxed);
        return Endpoint(std::move(s));
    } catch (...) {
        return std::unexpected(IpcError{IpcErrc::IoError, ENOMEM});
    }
}

EndpointCapabilities Endpoint::capabilities() const noexcept
{
    if (!m_state) {
        return {};
    }
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->caps;
}

bool Endpoint::isOpen() const noexcept
{
    if (!m_state) {
        return false;
    }
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->fd >= 0;
}

std::expected<std::size_t, IpcError> Endpoint::send(std::span<const std::byte> payload) noexcept
{
    if (!m_state) {
        return std::unexpected(IpcError{IpcErrc::Closed});
    }
    std::lock_guard<std::mutex> lock(m_state->mutex);
    if (m_state->fd < 0) {
        return std::unexpected(IpcError{IpcErrc::Closed});
    }
    if (payload.size() > m_state->caps.maxPayloadBytes) {
        return std::unexpected(IpcError{IpcErrc::MessageTooLarge});
    }
    if (payload.empty() && m_state->caps.mode == EndpointMode::ByteStream) {
        return std::size_t{0};
    }

    ssize_t sent = 0;
    do {
        sent = ::send(m_state->fd, payload.data(), payload.size(), MSG_NOSIGNAL);
    } while (sent < 0 && errno == EINTR);

    if (sent < 0) {
        return std::unexpected(mapSendRecvErrno(errno));
    }
    return static_cast<std::size_t>(sent);
}

HandleTransferReceipt Endpoint::sendWithEndpoints(
    std::span<const std::byte> payload,
    std::span<Endpoint> attachments,
    TransferMode mode) noexcept
{
    const std::uint64_t tid = detail::g_nextTransferId.fetch_add(1, std::memory_order_relaxed);
    std::vector<AttachmentReceiptEntry> entries;
    try {
        entries.reserve(attachments.size());
        for (std::size_t i = 0; i < attachments.size(); ++i) {
            entries.push_back(AttachmentReceiptEntry{
                tid,
                i,
                mode,
                AttachmentTransferState::NotSent,
                LocalHandleDisposition::StillOwned});
        }
    } catch (...) {
        return HandleTransferReceipt(
            tid, payload.size(), 0, {}, IpcError{IpcErrc::IoError, ENOMEM});
    }

    if (!m_state) {
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::Closed});
    }

    std::lock_guard<std::mutex> lock(m_state->mutex);
    if (m_state->fd < 0) {
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::Closed});
    }
    if (payload.size() > m_state->caps.maxPayloadBytes) {
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::MessageTooLarge});
    }
    if (attachments.size() > m_state->caps.maxAttachments) {
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::TooManyAttachments});
    }
    if (payload.empty() && !attachments.empty()) {
        // AF_UNIX SCM_RIGHTS requires at least one byte of payload data.
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::InvalidArgument});
    }
    if (mode == TransferMode::Transfer && !m_state->caps.supportsConfirmedTransfer) {
        return HandleTransferReceipt(
            tid,
            payload.size(),
            0,
            std::move(entries),
            IpcError{IpcErrc::TransferProtocolUnavailable});
    }
    if (mode == TransferMode::Transfer && !attachments.empty() &&
        m_state->pendingTransfers.size() >= m_state->caps.maxPendingTransfers) {
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::PendingLimitReached});
    }

    // Validate all attached endpoints before sending the first byte.
    std::vector<int> fdsToSend;
    try {
        fdsToSend.reserve(attachments.size());
        for (const auto& att : attachments) {
            if (att.m_state.get() == m_state.get()) {
                return HandleTransferReceipt(
                    tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::InvalidArgument});
            }
            const int fd = detail::EndpointInternalAccess::nativeFd(att);
            if (fd < 0) {
                return HandleTransferReceipt(
                    tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::Closed});
            }
            fdsToSend.push_back(fd);
        }
    } catch (...) {
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::IoError, ENOMEM});
    }

    // Optional fault injection for PAL10: partial first chunk with attachments, then disconnect!
    const auto injectedSplit = m_state->injectPartialDisconnectAfterBytes;
    m_state->injectPartialDisconnectAfterBytes = std::nullopt;
    const std::size_t firstChunkLen =
        (injectedSplit.has_value() && *injectedSplit > 0 && *injectedSplit < payload.size())
            ? *injectedSplit
            : payload.size();

    struct iovec iov{};
    iov.iov_base = const_cast<std::byte*>(payload.data());
    iov.iov_len = firstChunkLen;

    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;

    std::vector<std::byte> cmsgBuf;
    if (!fdsToSend.empty()) {
        const std::size_t fdsBytes = fdsToSend.size() * sizeof(int);
        try {
            cmsgBuf.assign(CMSG_SPACE(fdsBytes), std::byte{0});
        } catch (...) {
            return HandleTransferReceipt(
                tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::IoError, ENOMEM});
        }
        msg.msg_control = cmsgBuf.data();
        msg.msg_controllen = cmsgBuf.size();
        struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
        cmsg->cmsg_level = SOL_SOCKET;
        cmsg->cmsg_type = SCM_RIGHTS;
        cmsg->cmsg_len = CMSG_LEN(fdsBytes);
        std::memcpy(CMSG_DATA(cmsg), fdsToSend.data(), fdsBytes);
    }

    // Pre-allocate pending transfer table slot BEFORE sending the first byte (PAL10 / IPC spec).
    const bool preReservePendingSlot = (mode == TransferMode::Transfer && !attachments.empty());
    if (preReservePendingSlot) {
        try {
            m_state->pendingTransfers.emplace(
                tid, HandleTransferReceipt(tid, payload.size(), 0, entries, std::nullopt));
        } catch (...) {
            return HandleTransferReceipt(
                tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::PendingLimitReached, ENOMEM});
        }
    }

    ssize_t sent = 0;
    do {
        sent = ::sendmsg(m_state->fd, &msg, MSG_NOSIGNAL);
    } while (sent < 0 && errno == EINTR);

    if (sent < 0) {
        if (preReservePendingSlot) {
            m_state->pendingTransfers.erase(tid);
        }
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries), mapSendRecvErrno(errno));
    }

    const std::size_t totalSentFirst = static_cast<std::size_t>(sent);

    // First sendmsg delivered the attached SCM_RIGHTS handles!
    // Never re-attach them on any subsequent suffix chunk.
    for (auto& e : entries) {
        e.state = AttachmentTransferState::SentPendingConfirmation;
        e.localDisposition = LocalHandleDisposition::StillOwned;
    }

    // Handle suffix bytes (for ByteStream partial write or injected disconnect).
    std::size_t totalSent = totalSentFirst;
    std::optional<IpcError> suffixErr = std::nullopt;
    if (injectedSplit.has_value() && totalSent < payload.size()) {
        // Simulate peer disconnect after first byte & attachments were sent.
        suffixErr = IpcError{IpcErrc::Disconnected, EPIPE};
        for (auto& e : entries) {
            e.state = AttachmentTransferState::DisconnectedUncertain;
            e.localDisposition = LocalHandleDisposition::StillOwned;
        }
    } else if (m_state->caps.mode == EndpointMode::ByteStream && totalSent < payload.size()) {
        while (totalSent < payload.size()) {
            ssize_t more = 0;
            do {
                more = ::send(
                    m_state->fd,
                    payload.data() + totalSent,
                    payload.size() - totalSent,
                    MSG_NOSIGNAL);
            } while (more < 0 && errno == EINTR);
            if (more <= 0) {
                suffixErr = (more < 0) ? mapSendRecvErrno(errno) : IpcError{IpcErrc::Disconnected};
                for (auto& e : entries) {
                    e.state = AttachmentTransferState::DisconnectedUncertain;
                }
                break;
            }
            totalSent += static_cast<std::size_t>(more);
        }
    }

    HandleTransferReceipt receipt(tid, payload.size(), totalSent, std::move(entries), suffixErr);

    if (preReservePendingSlot) {
        auto it = m_state->pendingTransfers.find(tid);
        if (it != m_state->pendingTransfers.end()) {
            it->second = receipt;
        }
    } else if (suffixErr.has_value() && !attachments.empty()) {
        try {
            m_state->pendingTransfers.insert_or_assign(tid, receipt);
        } catch (...) {
            // Duplicate-mode disconnect: receipt returned to caller still carries full DisconnectedUncertain record.
            return receipt;
        }
    }

    return receipt;
}

std::expected<ReceivedMessage, IpcError> Endpoint::receive(
    std::span<std::byte> payloadBuffer, std::size_t maxExpectedAttachments) noexcept
{
    if (!m_state) {
        return std::unexpected(IpcError{IpcErrc::Closed});
    }
    std::lock_guard<std::mutex> lock(m_state->mutex);
    if (m_state->fd < 0) {
        return std::unexpected(IpcError{IpcErrc::Closed});
    }
    if (maxExpectedAttachments > m_state->caps.maxAttachments) {
        return std::unexpected(IpcError{IpcErrc::TooManyAttachments});
    }

    // Allocate cmsg buffer slightly larger than maxAttachments so we can detect overflow cleanly
    // and close any excess received fds immediately!
    const std::size_t cmsgFdCapacity = std::max<std::size_t>(m_state->caps.maxAttachments + 4, 8);
    std::vector<std::byte> cmsgBuf;
    try {
        cmsgBuf.assign(CMSG_SPACE(cmsgFdCapacity * sizeof(int)), std::byte{0});
    } catch (...) {
        return std::unexpected(IpcError{IpcErrc::IoError, ENOMEM});
    }

    struct iovec iov{};
    iov.iov_base = payloadBuffer.data();
    iov.iov_len = payloadBuffer.size();

    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = payloadBuffer.empty() ? 0 : 1;
    msg.msg_control = cmsgBuf.data();
    msg.msg_controllen = cmsgBuf.size();

    ssize_t nread = 0;
    do {
        nread = ::recvmsg(m_state->fd, &msg, MSG_CMSG_CLOEXEC);
    } while (nread < 0 && errno == EINTR);

    if (nread < 0) {
        return std::unexpected(mapSendRecvErrno(errno));
    }

    // Immediately collect EVERY received fd so nothing can leak on any error branch!
    std::vector<int> rawReceivedFds;
    try {
        for (struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg); cmsg != nullptr;
             cmsg = CMSG_NXTHDR(&msg, cmsg)) {
            if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS) {
                const std::size_t dataLen = cmsg->cmsg_len >= CMSG_LEN(0)
                                                ? static_cast<std::size_t>(cmsg->cmsg_len - CMSG_LEN(0))
                                                : 0;
                const std::size_t count = dataLen / sizeof(int);
                for (std::size_t i = 0; i < count; ++i) {
                    int fd = -1;
                    std::memcpy(&fd, CMSG_DATA(cmsg) + i * sizeof(int), sizeof(int));
                    if (fd >= 0) {
                        rawReceivedFds.push_back(fd);
                    }
                }
            }
        }
    } catch (...) {
        for (int fd : rawReceivedFds) {
            (void)::close(fd);
        }
        return std::unexpected(IpcError{IpcErrc::IoError, ENOMEM});
    }

    auto closeAllRawFds = [&]() noexcept {
        for (int fd : rawReceivedFds) {
            (void)::close(fd);
        }
        rawReceivedFds.clear();
    };

    // Check payload truncation or control truncation!
    const auto flagsU = static_cast<unsigned>(msg.msg_flags);
    if ((flagsU & static_cast<unsigned>(MSG_TRUNC)) != 0u ||
        (flagsU & static_cast<unsigned>(MSG_CTRUNC)) != 0u) {
        closeAllRawFds();
        return std::unexpected(IpcError{IpcErrc::MessageTruncated});
    }

    // Check attachment count limit!
    if (rawReceivedFds.size() > maxExpectedAttachments ||
        rawReceivedFds.size() > m_state->caps.maxAttachments) {
        closeAllRawFds();
        return std::unexpected(IpcError{IpcErrc::TooManyAttachments});
    }

    ReceivedMessage result{};
    result.bytesReceived = static_cast<std::size_t>(nread);
    result.peerHalfClosed = (nread == 0 && rawReceivedFds.empty());

    try {
        result.receivedEndpoints.reserve(rawReceivedFds.size());
        for (std::size_t i = 0; i < rawReceivedFds.size(); ++i) {
            const int fd = rawReceivedFds[i];
            int sockType = SOCK_SEQPACKET;
            socklen_t len = sizeof(sockType);
            EndpointMode childMode = m_state->caps.mode;
            if (::getsockopt(fd, SOL_SOCKET, SO_TYPE, &sockType, &len) == 0) {
                childMode = (sockType == SOCK_STREAM) ? EndpointMode::ByteStream
                                                      : EndpointMode::Message;
            }
            auto childState = std::make_shared<detail::EndpointState>();
            childState->fd = fd;
            childState->caps = m_state->caps;
            childState->caps.mode = childMode;
            detail::g_liveOpenFds.fetch_add(1, std::memory_order_relaxed);
            rawReceivedFds[i] = -1; // Ownership transferred to childState!
            result.receivedEndpoints.push_back(Endpoint(std::move(childState)));
        }
    } catch (...) {
        for (int fd : rawReceivedFds) {
            if (fd >= 0) {
                (void)::close(fd);
            }
        }
        return std::unexpected(IpcError{IpcErrc::IoError, ENOMEM});
    }

    return result;
}

std::optional<HandleTransferReceipt> Endpoint::queryPendingTransfer(
    std::uint64_t transferId) const noexcept
{
    if (!m_state) {
        return std::nullopt;
    }
    std::lock_guard<std::mutex> lock(m_state->mutex);
    const auto it = m_state->pendingTransfers.find(transferId);
    if (it == m_state->pendingTransfers.end()) {
        return std::nullopt;
    }
    return it->second;
}

std::expected<HandleTransferReceipt, IpcError> Endpoint::confirmTransfer(
    std::uint64_t transferId, bool accepted) noexcept
{
    if (!m_state) {
        return std::unexpected(IpcError{IpcErrc::Closed});
    }
    std::lock_guard<std::mutex> lock(m_state->mutex);
    const auto it = m_state->pendingTransfers.find(transferId);
    if (it == m_state->pendingTransfers.end()) {
        return std::unexpected(IpcError{IpcErrc::InvalidArgument});
    }

    const auto& old = it->second;
    std::vector<AttachmentReceiptEntry> updated;
    try {
        updated.assign(old.attachments().begin(), old.attachments().end());
    } catch (...) {
        return std::unexpected(IpcError{IpcErrc::IoError, ENOMEM});
    }

    for (auto& e : updated) {
        e.state = accepted ? AttachmentTransferState::ConfirmedReceived
                           : AttachmentTransferState::ConfirmedRejected;
    }

    HandleTransferReceipt resolved(
        old.transferId(),
        old.bytesRequested(),
        old.bytesSent(),
        std::move(updated),
        std::nullopt);
    m_state->pendingTransfers.erase(it);
    return resolved;
}

std::size_t Endpoint::pendingTransferCount() const noexcept
{
    if (!m_state) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(m_state->mutex);
    return m_state->pendingTransfers.size();
}

std::expected<void, IpcError> Endpoint::shutdownWrite() noexcept
{
    if (!m_state) {
        return std::unexpected(IpcError{IpcErrc::Closed});
    }
    std::lock_guard<std::mutex> lock(m_state->mutex);
    if (m_state->fd < 0) {
        return std::unexpected(IpcError{IpcErrc::Closed});
    }
    if (::shutdown(m_state->fd, SHUT_WR) != 0) {
        return std::unexpected(mapSendRecvErrno(errno));
    }
    return {};
}

std::expected<void, IpcError> Endpoint::close() noexcept
{
    if (!m_state) {
        return {};
    }
    std::lock_guard<std::mutex> lock(m_state->mutex);
    detail::closeTrackedFd(m_state->fd);
    return {};
}

} // namespace TianShu::IPC
