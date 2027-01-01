#include "ipc_internal.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace TianShu::IPC {

namespace detail {

namespace {

constexpr std::uint32_t kWireMagic = 0x54534950U; // 'TSIP'
constexpr std::uint8_t kFrameKindData = 1;
constexpr std::uint8_t kFrameKindHalfClose = 2;

struct WireHeader
{
    std::uint32_t magic = kWireMagic;
    std::uint8_t kind = kFrameKindData;
    std::uint8_t flags = 0;
    std::uint16_t attCount = 0;
    std::uint64_t payloadLen = 0;
    std::uint32_t senderPid = 0;
    std::uint32_t reserved = 0;
};
static_assert(sizeof(WireHeader) == 24);

struct WireAttachment
{
    std::uint64_t stagedHandle = 0;
    std::uint8_t mode = 1; // 0 = ByteStream, 1 = Message
    std::uint8_t pad[7]{};
};
static_assert(sizeof(WireAttachment) == 16);

std::atomic<std::uint64_t> g_nextTransferId{1};
std::atomic<std::uint64_t> g_pipeSeq{1};
std::atomic<std::size_t> g_liveOpenFds{0};

struct ThreadLocalIpcEvent
{
    HANDLE ev = nullptr;
    ThreadLocalIpcEvent() noexcept = default;
    ~ThreadLocalIpcEvent() noexcept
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

HANDLE acquireIpcEvent() noexcept
{
    thread_local ThreadLocalIpcEvent tlsEv;
    return tlsEv.get();
}

IpcError mapWinError(DWORD err) noexcept
{
    if (err == ERROR_BROKEN_PIPE || err == ERROR_NO_DATA || err == ERROR_PIPE_NOT_CONNECTED) {
        return IpcError{IpcErrc::Disconnected, static_cast<std::int64_t>(err)};
    }
    if (err == ERROR_MORE_DATA) {
        return IpcError{IpcErrc::MessageTruncated, static_cast<std::int64_t>(err)};
    }
    return IpcError{IpcErrc::IoError, static_cast<std::int64_t>(err)};
}

bool writeExactOverlapped(HANDLE pipe, const std::byte* data, std::size_t len, DWORD& outErr) noexcept
{
    std::size_t done = 0;
    while (done < len) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(len - done, 0x7FFFFFFFU));
        OVERLAPPED ov{};
        ov.hEvent = acquireIpcEvent();
        if (ov.hEvent == nullptr) {
            outErr = ERROR_OUTOFMEMORY;
            return false;
        }
        DWORD written = 0;
        BOOL ok = ::WriteFile(pipe, data + done, chunk, &written, &ov);
        if (!ok) {
            DWORD err = ::GetLastError();
            if (err == ERROR_IO_PENDING) {
                ok = ::GetOverlappedResult(pipe, &ov, &written, TRUE);
                if (!ok) {
                    outErr = ::GetLastError();
                    return false;
                }
            } else {
                outErr = err;
                return false;
            }
        }
        if (written == 0) {
            outErr = ERROR_BROKEN_PIPE;
            return false;
        }
        done += static_cast<std::size_t>(written);
    }
    outErr = ERROR_SUCCESS;
    return true;
}

enum class ReadPipeOutcome : std::uint8_t
{
    Ok,
    Eof,
    Error
};

ReadPipeOutcome readExactOverlapped(
    HANDLE pipe, std::byte* dst, std::size_t len, DWORD& outErr) noexcept
{
    std::size_t done = 0;
    while (done < len) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(len - done, 0x7FFFFFFFU));
        OVERLAPPED ov{};
        ov.hEvent = acquireIpcEvent();
        if (ov.hEvent == nullptr) {
            outErr = ERROR_OUTOFMEMORY;
            return ReadPipeOutcome::Error;
        }
        DWORD got = 0;
        BOOL ok = ::ReadFile(pipe, dst + done, chunk, &got, &ov);
        if (!ok) {
            DWORD err = ::GetLastError();
            if (err == ERROR_IO_PENDING) {
                ok = ::GetOverlappedResult(pipe, &ov, &got, TRUE);
                if (!ok) {
                    err = ::GetLastError();
                }
            }
            if (!ok) {
                if (err == ERROR_BROKEN_PIPE || err == ERROR_PIPE_NOT_CONNECTED) {
                    outErr = err;
                    return (done == 0) ? ReadPipeOutcome::Eof : ReadPipeOutcome::Error;
                }
                outErr = err;
                return ReadPipeOutcome::Error;
            }
        }
        if (got == 0) {
            outErr = ERROR_BROKEN_PIPE;
            return (done == 0) ? ReadPipeOutcome::Eof : ReadPipeOutcome::Error;
        }
        done += static_cast<std::size_t>(got);
    }
    outErr = ERROR_SUCCESS;
    return ReadPipeOutcome::Ok;
}

void discardExactOverlapped(HANDLE pipe, std::uint64_t remaining) noexcept
{
    std::byte scratch[4096];
    DWORD dummyErr = 0;
    while (remaining > 0) {
        const std::size_t n = static_cast<std::size_t>(
            std::min<std::uint64_t>(remaining, sizeof(scratch)));
        if (readExactOverlapped(pipe, scratch, n, dummyErr) != ReadPipeOutcome::Ok) {
            break;
        }
        remaining -= n;
    }
}

// Adopts a staged handle from senderPid into this process (closing the staged handle in senderPid).
HANDLE adoptStagedHandle(DWORD senderPid, std::uint64_t rawStaged) noexcept
{
    HANDLE staged = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(rawStaged));
    if (staged == nullptr || staged == INVALID_HANDLE_VALUE) {
        return INVALID_HANDLE_VALUE;
    }
    const DWORD myPid = ::GetCurrentProcessId();
    if (senderPid == myPid) {
        // Take ownership of the in-flight staged handle inside this process.
        g_liveOpenFds.fetch_add(1, std::memory_order_relaxed);
        return staged;
    }
    HANDLE senderProc = ::OpenProcess(PROCESS_DUP_HANDLE, FALSE, senderPid);
    if (senderProc == nullptr) {
        return INVALID_HANDLE_VALUE;
    }
    HANDLE localCopy = INVALID_HANDLE_VALUE;
    const BOOL ok = ::DuplicateHandle(
        senderProc,
        staged,
        ::GetCurrentProcess(),
        &localCopy,
        0,
        FALSE,
        DUPLICATE_SAME_ACCESS | DUPLICATE_CLOSE_SOURCE);
    ::CloseHandle(senderProc);
    if (!ok || localCopy == nullptr || localCopy == INVALID_HANDLE_VALUE) {
        return INVALID_HANDLE_VALUE;
    }
    g_liveOpenFds.fetch_add(1, std::memory_order_relaxed);
    return localCopy;
}

void closeTrackedHandle(HANDLE& h) noexcept
{
    if (h != nullptr && h != INVALID_HANDLE_VALUE) {
        (void)::CloseHandle(h);
        h = INVALID_HANDLE_VALUE;
        g_liveOpenFds.fetch_sub(1, std::memory_order_relaxed);
    }
}

// Drains any unread framed attachments buffered in this pipe end before closing so
// staged handles never leak even if the receiver closes without calling receive()!
void drainUnreadAttachmentsOnClose(HANDLE pipe) noexcept
{
    if (pipe == nullptr || pipe == INVALID_HANDLE_VALUE) {
        return;
    }
    for (;;) {
        DWORD avail = 0;
        if (!::PeekNamedPipe(pipe, nullptr, 0, nullptr, &avail, nullptr) ||
            avail < sizeof(WireHeader)) {
            break;
        }
        WireHeader hdr{};
        DWORD err = 0;
        if (readExactOverlapped(pipe, reinterpret_cast<std::byte*>(&hdr), sizeof(hdr), err) !=
            ReadPipeOutcome::Ok) {
            break;
        }
        if (hdr.magic != kWireMagic) {
            break;
        }
        for (std::uint16_t i = 0; i < hdr.attCount; ++i) {
            WireAttachment wa{};
            if (readExactOverlapped(pipe, reinterpret_cast<std::byte*>(&wa), sizeof(wa), err) !=
                ReadPipeOutcome::Ok) {
                return;
            }
            HANDLE adopted = adoptStagedHandle(hdr.senderPid, wa.stagedHandle);
            closeTrackedHandle(adopted);
        }
        if (hdr.payloadLen > 0) {
            discardExactOverlapped(pipe, hdr.payloadLen);
        }
    }
}

} // namespace

struct EndpointState
{
    std::mutex mutex;
    HANDLE pipe = INVALID_HANDLE_VALUE;
    EndpointCapabilities caps{};
    bool writeHalfClosed = false;
    std::deque<std::byte> streamReadBuf;
    std::unordered_map<std::uint64_t, HandleTransferReceipt> pendingTransfers;
    std::optional<std::size_t> injectPartialDisconnectAfterBytes = std::nullopt;

    ~EndpointState() noexcept
    {
        drainUnreadAttachmentsOnClose(pipe);
        closeTrackedHandle(pipe);
    }
};

const void* EndpointInternalAccess::stateIdentity(const Endpoint& ep) noexcept
{
    return ep.m_state.get();
}

NativeIpcHandle EndpointInternalAccess::nativeFd(const Endpoint& ep) noexcept
{
    if (!ep.m_state) {
        return kInvalidNativeIpcHandle;
    }
    std::lock_guard<std::mutex> lock(ep.m_state->mutex);
    if (ep.m_state->pipe == INVALID_HANDLE_VALUE || ep.m_state->pipe == nullptr) {
        return kInvalidNativeIpcHandle;
    }
    return reinterpret_cast<NativeIpcHandle>(ep.m_state->pipe);
}

bool EndpointInternalAccess::consumeLocalOwnership(Endpoint& ep) noexcept
{
    if (!ep.m_state) {
        return false;
    }
    std::lock_guard<std::mutex> lock(ep.m_state->mutex);
    if (ep.m_state->pipe == INVALID_HANDLE_VALUE || ep.m_state->pipe == nullptr) {
        return false;
    }
    // Note: Do NOT drainUnreadAttachments here; the peer/child now owns the inherited duplicate!
    closeTrackedHandle(ep.m_state->pipe);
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

    const DWORD pipeBuf = static_cast<DWORD>(std::clamp<std::size_t>(
        options.maxPayloadBytes + 8192U, 65536U, 1024U * 1024U));

    HANDLE serverPipe = INVALID_HANDLE_VALUE;
    HANDLE clientPipe = INVALID_HANDLE_VALUE;

    try {
        const DWORD pid = ::GetCurrentProcessId();
        for (int attempt = 0; attempt < 32; ++attempt) {
            const std::uint64_t seq = detail::g_pipeSeq.fetch_add(1, std::memory_order_relaxed);
            const std::wstring pipeName =
                L"\\\\.\\pipe\\tianshu_ipc_" + std::to_wstring(pid) + L"_" + std::to_wstring(seq);

            serverPipe = ::CreateNamedPipeW(
                pipeName.c_str(),
                PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE | FILE_FLAG_OVERLAPPED,
                PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                1,
                pipeBuf,
                pipeBuf,
                0,
                nullptr);
            if (serverPipe == INVALID_HANDLE_VALUE) {
                const DWORD err = ::GetLastError();
                if (err == ERROR_ACCESS_DENIED || err == ERROR_PIPE_BUSY) {
                    continue;
                }
                return std::unexpected(IpcError{IpcErrc::IoError, static_cast<std::int64_t>(err)});
            }

            OVERLAPPED connOv{};
            connOv.hEvent = detail::acquireIpcEvent();
            BOOL connOk = ::ConnectNamedPipe(serverPipe, &connOv);
            DWORD connErr = connOk ? ERROR_SUCCESS : ::GetLastError();
            if (!connOk && connErr != ERROR_IO_PENDING && connErr != ERROR_PIPE_CONNECTED) {
                ::CloseHandle(serverPipe);
                return std::unexpected(IpcError{IpcErrc::IoError, static_cast<std::int64_t>(connErr)});
            }

            clientPipe = ::CreateFileW(
                pipeName.c_str(),
                GENERIC_READ | GENERIC_WRITE,
                0,
                nullptr,
                OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED,
                nullptr);
            if (clientPipe == INVALID_HANDLE_VALUE) {
                const DWORD err = ::GetLastError();
                ::CancelIo(serverPipe);
                ::CloseHandle(serverPipe);
                return std::unexpected(IpcError{IpcErrc::IoError, static_cast<std::int64_t>(err)});
            }

            if (!connOk && connErr == ERROR_IO_PENDING) {
                DWORD dummy = 0;
                if (!::GetOverlappedResult(serverPipe, &connOv, &dummy, TRUE)) {
                    const DWORD err = ::GetLastError();
                    ::CloseHandle(clientPipe);
                    ::CloseHandle(serverPipe);
                    return std::unexpected(IpcError{IpcErrc::IoError, static_cast<std::int64_t>(err)});
                }
            }
            break;
        }
    } catch (...) {
        if (clientPipe != INVALID_HANDLE_VALUE) {
            ::CloseHandle(clientPipe);
        }
        if (serverPipe != INVALID_HANDLE_VALUE) {
            ::CloseHandle(serverPipe);
        }
        return std::unexpected(IpcError{IpcErrc::IoError, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }

    if (serverPipe == INVALID_HANDLE_VALUE || clientPipe == INVALID_HANDLE_VALUE) {
        return std::unexpected(IpcError{IpcErrc::IoError});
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
        s0->pipe = serverPipe;
        s0->caps = caps;
        s0->pendingTransfers.reserve(options.maxPendingTransfers);
        detail::g_liveOpenFds.fetch_add(1, std::memory_order_relaxed);

        auto s1 = std::make_shared<detail::EndpointState>();
        s1->pipe = clientPipe;
        s1->caps = caps;
        s1->pendingTransfers.reserve(options.maxPendingTransfers);
        detail::g_liveOpenFds.fetch_add(1, std::memory_order_relaxed);

        return std::pair<Endpoint, Endpoint>(Endpoint(std::move(s0)), Endpoint(std::move(s1)));
    } catch (...) {
        ::CloseHandle(serverPipe);
        ::CloseHandle(clientPipe);
        return std::unexpected(IpcError{IpcErrc::IoError, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }
}

std::expected<Endpoint, IpcError> Endpoint::openInheritedSlot(
    int slot, EndpointPairOptions options) noexcept
{
    if (slot < 0 || options.maxPayloadBytes == 0 || options.maxAttachments > 64) {
        return std::unexpected(IpcError{IpcErrc::InvalidArgument, std::nullopt});
    }

    try {
        const std::wstring varName = L"__TIANSHU_IPC_SLOT_" + std::to_wstring(slot);
        wchar_t valBuf[128]{};
        const DWORD len = ::GetEnvironmentVariableW(varName.c_str(), valBuf, 128);
        if (len == 0 || len >= 128) {
            return std::unexpected(IpcError{IpcErrc::InvalidArgument, std::nullopt});
        }

        std::string ascii;
        ascii.reserve(len);
        for (DWORD i = 0; i < len; ++i) {
            if (valBuf[i] > 127) {
                return std::unexpected(IpcError{IpcErrc::InvalidArgument, std::nullopt});
            }
            ascii.push_back(static_cast<char>(valBuf[i]));
        }
        const std::size_t colon = ascii.find(':');
        if (colon == std::string::npos || colon == 0 || colon + 1 >= ascii.size()) {
            return std::unexpected(IpcError{IpcErrc::InvalidArgument, std::nullopt});
        }

        std::uint64_t rawHandle = 0;
        const auto r1 = std::from_chars(ascii.data(), ascii.data() + colon, rawHandle, 16);
        unsigned modeByte = 0;
        const auto r2 = std::from_chars(ascii.data() + colon + 1, ascii.data() + ascii.size(), modeByte, 10);
        if (r1.ec != std::errc{} || r2.ec != std::errc{} || modeByte > 1U) {
            return std::unexpected(IpcError{IpcErrc::InvalidArgument, std::nullopt});
        }

        const EndpointMode inheritedMode =
            (modeByte == 0U) ? EndpointMode::ByteStream : EndpointMode::Message;
        if (inheritedMode != options.mode) {
            return std::unexpected(IpcError{IpcErrc::Unsupported, std::nullopt});
        }

        HANDLE h = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(rawHandle));
        if (h == nullptr || h == INVALID_HANDLE_VALUE || ::GetFileType(h) != FILE_TYPE_PIPE) {
            return std::unexpected(IpcError{IpcErrc::InvalidArgument, std::nullopt});
        }

        // Prevent duplicate adoption and prevent propagation to grandchildren.
        (void)::SetEnvironmentVariableW(varName.c_str(), nullptr);
        (void)::SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);

        auto s = std::make_shared<detail::EndpointState>();
        s->pipe = h;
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
        return std::unexpected(IpcError{IpcErrc::IoError, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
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
    return m_state->pipe != INVALID_HANDLE_VALUE && m_state->pipe != nullptr;
}

std::expected<std::size_t, IpcError> Endpoint::send(std::span<const std::byte> payload) noexcept
{
    if (!m_state) {
        return std::unexpected(IpcError{IpcErrc::Closed});
    }
    std::lock_guard<std::mutex> lock(m_state->mutex);
    if (m_state->pipe == INVALID_HANDLE_VALUE || m_state->pipe == nullptr) {
        return std::unexpected(IpcError{IpcErrc::Closed});
    }
    if (m_state->writeHalfClosed) {
        return std::unexpected(IpcError{IpcErrc::Disconnected});
    }
    if (payload.size() > m_state->caps.maxPayloadBytes) {
        return std::unexpected(IpcError{IpcErrc::MessageTooLarge});
    }
    if (payload.empty() && m_state->caps.mode == EndpointMode::ByteStream) {
        return std::size_t{0};
    }

    try {
        detail::WireHeader hdr{};
        hdr.kind = detail::kFrameKindData;
        hdr.flags = 0;
        hdr.attCount = 0;
        hdr.payloadLen = static_cast<std::uint64_t>(payload.size());
        hdr.senderPid = ::GetCurrentProcessId();

        std::vector<std::byte> frame(sizeof(hdr) + payload.size());
        std::memcpy(frame.data(), &hdr, sizeof(hdr));
        if (!payload.empty()) {
            std::memcpy(frame.data() + sizeof(hdr), payload.data(), payload.size());
        }

        DWORD err = ERROR_SUCCESS;
        if (!detail::writeExactOverlapped(m_state->pipe, frame.data(), frame.size(), err)) {
            return std::unexpected(detail::mapWinError(err));
        }
        return payload.size();
    } catch (...) {
        return std::unexpected(IpcError{IpcErrc::IoError, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }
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
            tid, payload.size(), 0, {}, IpcError{IpcErrc::IoError, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }

    if (!m_state) {
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::Closed});
    }

    std::lock_guard<std::mutex> lock(m_state->mutex);
    if (m_state->pipe == INVALID_HANDLE_VALUE || m_state->pipe == nullptr) {
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::Closed});
    }
    if (m_state->writeHalfClosed) {
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::Disconnected});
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
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::InvalidArgument});
    }
    if (mode == TransferMode::Transfer && !m_state->caps.supportsConfirmedTransfer) {
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::TransferProtocolUnavailable});
    }
    if (mode == TransferMode::Transfer && !attachments.empty() &&
        m_state->pendingTransfers.size() >= m_state->caps.maxPendingTransfers) {
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::PendingLimitReached});
    }

    // Validate all attachments before duplicating any handles or writing any bytes.
    std::vector<std::pair<HANDLE, std::uint8_t>> rawAtts;
    try {
        rawAtts.reserve(attachments.size());
        for (const auto& att : attachments) {
            if (att.m_state.get() == m_state.get()) {
                return HandleTransferReceipt(
                    tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::InvalidArgument});
            }
            const detail::NativeIpcHandle raw = detail::EndpointInternalAccess::nativeFd(att);
            if (raw == detail::kInvalidNativeIpcHandle) {
                return HandleTransferReceipt(
                    tid, payload.size(), 0, std::move(entries), IpcError{IpcErrc::Closed});
            }
            const std::uint8_t m =
                (att.capabilities().mode == EndpointMode::ByteStream) ? 0U : 1U;
            rawAtts.push_back({reinterpret_cast<HANDLE>(raw), m});
        }
    } catch (...) {
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries),
            IpcError{IpcErrc::IoError, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }

    // Pre-allocate pending transfer table slot BEFORE staging or writing any byte!
    const bool preReservePendingSlot = (mode == TransferMode::Transfer && !attachments.empty());
    if (preReservePendingSlot) {
        try {
            m_state->pendingTransfers.emplace(
                tid, HandleTransferReceipt(tid, payload.size(), 0, entries, std::nullopt));
        } catch (...) {
            return HandleTransferReceipt(
                tid, payload.size(), 0, std::move(entries),
                IpcError{IpcErrc::PendingLimitReached, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
        }
    }

    // Duplicate each attachment into an independent staged handle in this process so
    // caller can immediately destroy input `attachments` without breaking in-flight delivery!
    std::vector<HANDLE> stagedHandles;
    std::vector<detail::WireAttachment> wireAtts;
    auto rollbackStaged = [&]() noexcept {
        for (HANDLE h : stagedHandles) {
            if (h != nullptr && h != INVALID_HANDLE_VALUE) {
                (void)::CloseHandle(h);
            }
        }
        stagedHandles.clear();
        if (preReservePendingSlot) {
            m_state->pendingTransfers.erase(tid);
        }
    };

    try {
        stagedHandles.reserve(rawAtts.size());
        wireAtts.reserve(rawAtts.size());
        for (const auto& [srcH, m] : rawAtts) {
            HANDLE dup = INVALID_HANDLE_VALUE;
            if (!::DuplicateHandle(
                    ::GetCurrentProcess(),
                    srcH,
                    ::GetCurrentProcess(),
                    &dup,
                    0,
                    FALSE,
                    DUPLICATE_SAME_ACCESS)) {
                const DWORD err = ::GetLastError();
                rollbackStaged();
                return HandleTransferReceipt(
                    tid, payload.size(), 0, std::move(entries),
                    IpcError{IpcErrc::IoError, static_cast<std::int64_t>(err)});
            }
            stagedHandles.push_back(dup);
            detail::WireAttachment wa{};
            wa.stagedHandle = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(dup));
            wa.mode = m;
            wireAtts.push_back(wa);
        }
    } catch (...) {
        rollbackStaged();
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries),
            IpcError{IpcErrc::IoError, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }

    const auto injectedSplit = m_state->injectPartialDisconnectAfterBytes;
    m_state->injectPartialDisconnectAfterBytes = std::nullopt;
    const std::size_t firstChunkLen =
        (injectedSplit.has_value() && *injectedSplit > 0 && *injectedSplit < payload.size())
            ? *injectedSplit
            : payload.size();

    std::vector<std::byte> frame;
    try {
        detail::WireHeader hdr{};
        hdr.kind = detail::kFrameKindData;
        hdr.flags = (firstChunkLen < payload.size()) ? 1U : 0U;
        hdr.attCount = static_cast<std::uint16_t>(wireAtts.size());
        hdr.payloadLen = static_cast<std::uint64_t>(firstChunkLen);
        hdr.senderPid = ::GetCurrentProcessId();

        const std::size_t attBytes = wireAtts.size() * sizeof(detail::WireAttachment);
        frame.resize(sizeof(hdr) + attBytes + firstChunkLen);
        std::memcpy(frame.data(), &hdr, sizeof(hdr));
        if (attBytes > 0) {
            std::memcpy(frame.data() + sizeof(hdr), wireAtts.data(), attBytes);
        }
        if (firstChunkLen > 0) {
            std::memcpy(frame.data() + sizeof(hdr) + attBytes, payload.data(), firstChunkLen);
        }
    } catch (...) {
        rollbackStaged();
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries),
            IpcError{IpcErrc::IoError, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }

    DWORD writeErr = ERROR_SUCCESS;
    if (!detail::writeExactOverlapped(m_state->pipe, frame.data(), frame.size(), writeErr)) {
        rollbackStaged();
        return HandleTransferReceipt(
            tid, payload.size(), 0, std::move(entries), detail::mapWinError(writeErr));
    }

    // Staged handles are now in-flight in the pipe; receiver (or receiver dtor drain) owns them!
    for (auto& e : entries) {
        e.state = AttachmentTransferState::SentPendingConfirmation;
        e.localDisposition = LocalHandleDisposition::StillOwned;
    }

    const std::size_t totalSent = firstChunkLen;
    std::optional<IpcError> suffixErr = std::nullopt;
    if (injectedSplit.has_value() && totalSent < payload.size()) {
        suffixErr = IpcError{IpcErrc::Disconnected, static_cast<std::int64_t>(ERROR_BROKEN_PIPE)};
        for (auto& e : entries) {
            e.state = AttachmentTransferState::DisconnectedUncertain;
            e.localDisposition = LocalHandleDisposition::StillOwned;
        }
    }

    HandleTransferReceipt receipt(tid, payload.size(), totalSent, std::move(entries), suffixErr);

    if (preReservePendingSlot) {
        auto it = m_state->pendingTransfers.find(tid);
        if (it != m_state->pendingTransfers.end()) {
            try {
                it->second = receipt;
            } catch (...) {
                return receipt;
            }
        }
    } else if (suffixErr.has_value() && !attachments.empty()) {
        try {
            m_state->pendingTransfers.insert_or_assign(tid, receipt);
        } catch (...) {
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
    if (m_state->pipe == INVALID_HANDLE_VALUE || m_state->pipe == nullptr) {
        return std::unexpected(IpcError{IpcErrc::Closed});
    }
    if (maxExpectedAttachments > m_state->caps.maxAttachments) {
        return std::unexpected(IpcError{IpcErrc::TooManyAttachments});
    }

    // Drain any buffered stream suffix before reading the next frame.
    if (m_state->caps.mode == EndpointMode::ByteStream && !m_state->streamReadBuf.empty()) {
        const std::size_t toCopy = std::min(payloadBuffer.size(), m_state->streamReadBuf.size());
        for (std::size_t i = 0; i < toCopy; ++i) {
            payloadBuffer[i] = m_state->streamReadBuf.front();
            m_state->streamReadBuf.pop_front();
        }
        ReceivedMessage res{};
        res.bytesReceived = toCopy;
        res.peerHalfClosed = false;
        return res;
    }

    detail::WireHeader hdr{};
    DWORD readErr = ERROR_SUCCESS;
    const auto hdrRes = detail::readExactOverlapped(
        m_state->pipe, reinterpret_cast<std::byte*>(&hdr), sizeof(hdr), readErr);
    if (hdrRes == detail::ReadPipeOutcome::Eof) {
        ReceivedMessage res{};
        res.bytesReceived = 0;
        res.peerHalfClosed = true;
        return res;
    }
    if (hdrRes == detail::ReadPipeOutcome::Error) {
        return std::unexpected(detail::mapWinError(readErr));
    }
    if (hdr.magic != detail::kWireMagic) {
        return std::unexpected(IpcError{IpcErrc::IoError});
    }
    if (hdr.kind == detail::kFrameKindHalfClose) {
        ReceivedMessage res{};
        res.bytesReceived = 0;
        res.peerHalfClosed = true;
        return res;
    }

    // Read & adopt ALL attached handles immediately so NONE can leak on any error path!
    std::vector<std::pair<HANDLE, EndpointMode>> adopted;
    auto closeAllAdopted = [&]() noexcept {
        for (auto& [h, _] : adopted) {
            detail::closeTrackedHandle(h);
        }
        adopted.clear();
    };

    try {
        adopted.reserve(hdr.attCount);
        for (std::uint16_t i = 0; i < hdr.attCount; ++i) {
            detail::WireAttachment wa{};
            if (detail::readExactOverlapped(
                    m_state->pipe, reinterpret_cast<std::byte*>(&wa), sizeof(wa), readErr) !=
                detail::ReadPipeOutcome::Ok) {
                closeAllAdopted();
                return std::unexpected(detail::mapWinError(readErr));
            }
            HANDLE h = detail::adoptStagedHandle(hdr.senderPid, wa.stagedHandle);
            if (h == INVALID_HANDLE_VALUE) {
                closeAllAdopted();
                detail::discardExactOverlapped(m_state->pipe, hdr.payloadLen);
                return std::unexpected(IpcError{IpcErrc::IoError});
            }
            const EndpointMode cm =
                (wa.mode == 0U) ? EndpointMode::ByteStream : EndpointMode::Message;
            adopted.push_back({h, cm});
        }
    } catch (...) {
        closeAllAdopted();
        detail::discardExactOverlapped(m_state->pipe, hdr.payloadLen);
        return std::unexpected(IpcError{IpcErrc::IoError, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }

    // Message mode truncation check: discard unread payload & close ALL adopted handles!
    if (m_state->caps.mode == EndpointMode::Message && hdr.payloadLen > payloadBuffer.size()) {
        detail::discardExactOverlapped(m_state->pipe, hdr.payloadLen);
        closeAllAdopted();
        return std::unexpected(IpcError{IpcErrc::MessageTruncated});
    }

    // Attachment limit check: discard payload & close ALL adopted handles!
    if (adopted.size() > maxExpectedAttachments || adopted.size() > m_state->caps.maxAttachments) {
        detail::discardExactOverlapped(m_state->pipe, hdr.payloadLen);
        closeAllAdopted();
        return std::unexpected(IpcError{IpcErrc::TooManyAttachments});
    }

    // Read payload bytes
    std::size_t bytesDelivered = 0;
    if (hdr.payloadLen > 0) {
        const std::size_t directLen = static_cast<std::size_t>(
            std::min<std::uint64_t>(hdr.payloadLen, payloadBuffer.size()));
        if (directLen > 0) {
            if (detail::readExactOverlapped(m_state->pipe, payloadBuffer.data(), directLen, readErr) !=
                detail::ReadPipeOutcome::Ok) {
                closeAllAdopted();
                return std::unexpected(detail::mapWinError(readErr));
            }
            bytesDelivered = directLen;
        }
        const std::uint64_t overflowLen = hdr.payloadLen - directLen;
        if (overflowLen > 0) {
            // ByteStream mode: buffer unread suffix for next receive().
            try {
                std::vector<std::byte> rem(static_cast<std::size_t>(overflowLen));
                if (detail::readExactOverlapped(m_state->pipe, rem.data(), rem.size(), readErr) !=
                    detail::ReadPipeOutcome::Ok) {
                    closeAllAdopted();
                    return std::unexpected(detail::mapWinError(readErr));
                }
                m_state->streamReadBuf.insert(m_state->streamReadBuf.end(), rem.begin(), rem.end());
            } catch (...) {
                closeAllAdopted();
                detail::discardExactOverlapped(m_state->pipe, overflowLen);
                return std::unexpected(
                    IpcError{IpcErrc::IoError, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
            }
        }
    }

    ReceivedMessage result{};
    result.bytesReceived = bytesDelivered;
    result.peerHalfClosed = false;

    try {
        result.receivedEndpoints.reserve(adopted.size());
        for (auto& [h, cm] : adopted) {
            auto childState = std::make_shared<detail::EndpointState>();
            childState->pipe = h;
            childState->caps = m_state->caps;
            childState->caps.mode = cm;
            h = INVALID_HANDLE_VALUE; // Ownership transferred to childState!
            result.receivedEndpoints.push_back(Endpoint(std::move(childState)));
        }
    } catch (...) {
        closeAllAdopted();
        return std::unexpected(IpcError{IpcErrc::IoError, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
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
        return std::unexpected(IpcError{IpcErrc::IoError, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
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
    if (m_state->pipe == INVALID_HANDLE_VALUE || m_state->pipe == nullptr) {
        return std::unexpected(IpcError{IpcErrc::Closed});
    }
    if (m_state->writeHalfClosed) {
        return {};
    }

    detail::WireHeader hdr{};
    hdr.kind = detail::kFrameKindHalfClose;
    hdr.flags = 0;
    hdr.attCount = 0;
    hdr.payloadLen = 0;
    hdr.senderPid = ::GetCurrentProcessId();

    DWORD err = ERROR_SUCCESS;
    if (!detail::writeExactOverlapped(
            m_state->pipe, reinterpret_cast<const std::byte*>(&hdr), sizeof(hdr), err)) {
        return std::unexpected(detail::mapWinError(err));
    }
    m_state->writeHalfClosed = true;
    return {};
}

std::expected<void, IpcError> Endpoint::close() noexcept
{
    if (!m_state) {
        return {};
    }
    std::lock_guard<std::mutex> lock(m_state->mutex);
    detail::drainUnreadAttachmentsOnClose(m_state->pipe);
    detail::closeTrackedHandle(m_state->pipe);
    return {};
}

} // namespace TianShu::IPC
