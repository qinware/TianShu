#ifndef TIANSHU_IPC_HPP
#define TIANSHU_IPC_HPP

#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace TianShu::IPC {

namespace detail {
struct EndpointState;
struct EndpointInternalAccess;
struct IpcTestAccess;
} // namespace detail

enum class EndpointMode
{
    ByteStream,
    Message
};

struct EndpointCapabilities
{
    EndpointMode mode = EndpointMode::Message;
    std::size_t maxPayloadBytes = 0;
    std::size_t maxAttachments = 0;
    std::size_t maxPendingTransfers = 0;
    bool supportsHalfClose = true;
    bool supportsHandleTransfer = true;
    bool supportsConfirmedTransfer = false;
};

struct EndpointPairOptions
{
    EndpointMode mode = EndpointMode::Message;
    std::size_t maxPayloadBytes = 65536;
    std::size_t maxAttachments = 8;
    std::size_t maxPendingTransfers = 16;
    bool enableConfirmationProtocol = false;
};

enum class IpcErrc
{
    InvalidArgument,
    MessageTooLarge,
    TooManyAttachments,
    MessageTruncated,
    PendingLimitReached,
    TransferProtocolUnavailable,
    PeerClosed,
    WouldBlock,
    Disconnected,
    Unsupported,
    Closed,
    IoError
};

struct IpcError
{
    IpcErrc code;
    std::optional<std::int64_t> nativeCode = std::nullopt;
};

enum class TransferMode
{
    Duplicate,
    Transfer
};

enum class AttachmentTransferState
{
    NotSent,
    SentPendingConfirmation,
    ConfirmedReceived,
    ConfirmedRejected,
    DisconnectedUncertain
};

enum class LocalHandleDisposition
{
    StillOwned,
    Consumed,
    Uncertain
};

struct AttachmentReceiptEntry
{
    std::uint64_t transferId = 0;
    std::size_t originalIndex = 0;
    TransferMode requestedMode = TransferMode::Duplicate;
    AttachmentTransferState state = AttachmentTransferState::NotSent;
    LocalHandleDisposition localDisposition = LocalHandleDisposition::StillOwned;
};

// Copyable read-only observation of a send/transfer operation.
// Independent of caller input buffers; does NOT grant resend or close rights; NOT a TianShu::Handle.
class HandleTransferReceipt
{
public:
    HandleTransferReceipt(
        std::uint64_t transferId,
        std::size_t bytesRequested,
        std::size_t bytesSent,
        std::vector<AttachmentReceiptEntry> attachments,
        std::optional<IpcError> error = std::nullopt) noexcept
        : m_transferId(transferId)
        , m_bytesRequested(bytesRequested)
        , m_bytesSent(bytesSent)
        , m_attachments(std::move(attachments))
        , m_error(error)
    {
    }

    [[nodiscard]] std::uint64_t transferId() const noexcept { return m_transferId; }
    [[nodiscard]] std::size_t bytesRequested() const noexcept { return m_bytesRequested; }
    [[nodiscard]] std::size_t bytesSent() const noexcept { return m_bytesSent; }
    [[nodiscard]] std::span<const AttachmentReceiptEntry> attachments() const & noexcept
    {
        return std::span<const AttachmentReceiptEntry>(m_attachments.data(), m_attachments.size());
    }
    std::span<const AttachmentReceiptEntry> attachments() const && = delete;

    [[nodiscard]] const std::optional<IpcError>& error() const noexcept { return m_error; }
    [[nodiscard]] bool ok() const noexcept { return !m_error.has_value(); }
    [[nodiscard]] bool hasPendingOrUncertainAttachments() const noexcept
    {
        for (const auto& a : m_attachments) {
            if (a.state == AttachmentTransferState::SentPendingConfirmation ||
                a.state == AttachmentTransferState::DisconnectedUncertain) {
                return true;
            }
        }
        return false;
    }

private:
    std::uint64_t m_transferId = 0;
    std::size_t m_bytesRequested = 0;
    std::size_t m_bytesSent = 0;
    std::vector<AttachmentReceiptEntry> m_attachments;
    std::optional<IpcError> m_error = std::nullopt;
};

class Endpoint;

struct ReceivedMessage
{
    std::size_t bytesReceived = 0;
    bool peerHalfClosed = false;
    std::vector<Endpoint> receivedEndpoints;
};

class Endpoint
{
public:
    Endpoint(const Endpoint&) = delete;
    Endpoint& operator=(const Endpoint&) = delete;
    Endpoint(Endpoint&& other) noexcept;
    Endpoint& operator=(Endpoint&&) = delete;
    ~Endpoint() noexcept;

    [[nodiscard]] static std::expected<std::pair<Endpoint, Endpoint>, IpcError> createPair(
        EndpointPairOptions options = {}) noexcept;

    // Adopts an inherited AF_UNIX socket slot inside a child process matching options.mode.
    [[nodiscard]] static std::expected<Endpoint, IpcError> openInheritedSlot(
        int slot, EndpointPairOptions options = {}) noexcept;

    [[nodiscard]] EndpointCapabilities capabilities() const noexcept;
    [[nodiscard]] bool isOpen() const noexcept;

    [[nodiscard]] std::expected<std::size_t, IpcError> send(
        std::span<const std::byte> payload) noexcept;

    // Sends payload with attached local Endpoints via native handle passing (SCM_RIGHTS).
    // Pre-validates bounded pending transfer table and confirmation protocol BEFORE first byte.
    [[nodiscard]] HandleTransferReceipt sendWithEndpoints(
        std::span<const std::byte> payload,
        std::span<Endpoint> attachments,
        TransferMode mode = TransferMode::Duplicate) noexcept;

    // Receives bounded payload and bounded attached endpoints.
    // On truncation or attachment overflow, cleans up all temporarily received local handles.
    [[nodiscard]] std::expected<ReceivedMessage, IpcError> receive(
        std::span<std::byte> payloadBuffer,
        std::size_t maxExpectedAttachments = 0) noexcept;

    // Confirmation and idempotent query of pending transfer records.
    [[nodiscard]] std::optional<HandleTransferReceipt> queryPendingTransfer(
        std::uint64_t transferId) const noexcept;
    [[nodiscard]] std::expected<HandleTransferReceipt, IpcError> confirmTransfer(
        std::uint64_t transferId, bool accepted) noexcept;
    [[nodiscard]] std::size_t pendingTransferCount() const noexcept;

    [[nodiscard]] std::expected<void, IpcError> shutdownWrite() noexcept;
    [[nodiscard]] std::expected<void, IpcError> close() noexcept;

private:
    friend struct detail::EndpointInternalAccess;
    friend struct detail::IpcTestAccess;

    explicit Endpoint(std::shared_ptr<detail::EndpointState> state) noexcept;

    std::shared_ptr<detail::EndpointState> m_state;
};

} // namespace TianShu::IPC

#endif
