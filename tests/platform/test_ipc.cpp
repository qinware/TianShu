#include <tianshu/ipc.hpp>
#include "ipc_internal.hpp"
#include "test_assert.hpp"

#include <array>
#include <cstddef>
#include <cstring>
#include <string_view>
#include <vector>

namespace {

using namespace TianShu::IPC;

std::vector<std::byte> bytesOf(std::string_view s)
{
    std::vector<std::byte> out(s.size());
    if (!s.empty()) {
        std::memcpy(out.data(), s.data(), s.size());
    }
    return out;
}

void testMessageModeHalfCloseAndTruncationCleanup(TianShu::TestSupport::TestCounter& t)
{
    const std::size_t baselineFds = detail::IpcTestAccess::liveOpenFdCount();
    {
        auto pair = Endpoint::createPair({.mode = EndpointMode::Message, .maxPayloadBytes = 1024, .maxAttachments = 4});
        TS_REQUIRE(t, pair.has_value());
        auto& [a, b] = *pair;
        TS_REQUIRE(t, a.capabilities().mode == EndpointMode::Message);
        TS_REQUIRE(t, a.capabilities().supportsHalfClose);
        TS_REQUIRE(t, a.capabilities().supportsHandleTransfer);

        // Normal message round-trip preserving message boundaries.
        const auto m1 = bytesOf("hello");
        const auto m2 = bytesOf("world!");
        TS_REQUIRE(t, a.send(m1).value() == 5);
        TS_REQUIRE(t, a.send(m2).value() == 6);

        std::array<std::byte, 16> buf{};
        auto r1 = b.receive(buf);
        TS_REQUIRE(t, r1.has_value() && r1->bytesReceived == 5 && !r1->peerHalfClosed);
        auto r2 = b.receive(buf);
        TS_REQUIRE(t, r2.has_value() && r2->bytesReceived == 6 && !r2->peerHalfClosed);

        // Buffer smaller than message + attached handle -> MessageTruncated & NO fd leak!
        auto extraPair = Endpoint::createPair();
        TS_REQUIRE(t, extraPair.has_value());
        std::vector<Endpoint> atts;
        atts.push_back(std::move(extraPair->second));
        const auto big = bytesOf("0123456789ABCDEF");
        const auto sendRec = a.sendWithEndpoints(big, atts, TransferMode::Duplicate);
        TS_REQUIRE(t, sendRec.ok());

        std::array<std::byte, 4> smallBuf{};
        const auto truncRes = b.receive(smallBuf, 1);
        TS_REQUIRE(t, !truncRes.has_value() && truncRes.error().code == IpcErrc::MessageTruncated);

        // Valid payload but attachment count exceeds receiver limit -> TooManyAttachments & NO fd leak!
        const auto sendRec2 = a.sendWithEndpoints(m1, atts, TransferMode::Duplicate);
        TS_REQUIRE(t, sendRec2.ok());
        const auto tooMany = b.receive(buf, 0);
        TS_REQUIRE(t, !tooMany.has_value() && tooMany.error().code == IpcErrc::TooManyAttachments);

        // Peer half-close observed cleanly.
        TS_REQUIRE(t, a.shutdownWrite().has_value());
        const auto eof = b.receive(buf);
        TS_REQUIRE(t, eof.has_value() && eof->peerHalfClosed && eof->bytesReceived == 0);
    }
    TS_REQUIRE(t, detail::IpcTestAccess::liveOpenFdCount() == baselineFds);
}

void testScmRightsTransferConfirmationAndPendingLimits(TianShu::TestSupport::TestCounter& t)
{
    const std::size_t baselineFds = detail::IpcTestAccess::liveOpenFdCount();
    {
        // Without confirmation protocol enabled, Transfer mode MUST be rejected BEFORE first byte!
        auto noConfirm = Endpoint::createPair({.enableConfirmationProtocol = false});
        TS_REQUIRE(t, noConfirm.has_value());
        auto payloadPair = Endpoint::createPair();
        TS_REQUIRE(t, payloadPair.has_value());
        std::vector<Endpoint> att1;
        att1.push_back(std::move(payloadPair->second));

        const auto msg = bytesOf("xfer");
        const auto rejTransfer = noConfirm->first.sendWithEndpoints(msg, att1, TransferMode::Transfer);
        TS_REQUIRE(t, !rejTransfer.ok());
        TS_REQUIRE(t, rejTransfer.error()->code == IpcErrc::TransferProtocolUnavailable);
        TS_REQUIRE(t, rejTransfer.bytesSent() == 0);
        TS_REQUIRE(t, att1[0].isOpen());

        // With confirmation protocol enabled and maxPendingTransfers = 1:
        auto confirmed = Endpoint::createPair({
            .mode = EndpointMode::Message,
            .maxAttachments = 4,
            .maxPendingTransfers = 1,
            .enableConfirmationProtocol = true});
        TS_REQUIRE(t, confirmed.has_value());
        auto& [sender, receiver] = *confirmed;

        // Real SCM_RIGHTS send!
        const auto rec1 = sender.sendWithEndpoints(msg, att1, TransferMode::Transfer);
        TS_REQUIRE(t, rec1.ok() && rec1.bytesSent() == 4);
        TS_REQUIRE(t, rec1.attachments().size() == 1);
        TS_REQUIRE(t, rec1.attachments()[0].state == AttachmentTransferState::SentPendingConfirmation);
        TS_REQUIRE(t, sender.pendingTransferCount() == 1);

        // Receipt stays readable even after input buffers/attachment array are destroyed (M11)!
        const HandleTransferReceipt copiedReceipt = rec1;
        att1.clear();
        TS_REQUIRE(t, copiedReceipt.attachments().size() == 1);
        TS_REQUIRE(t, copiedReceipt.attachments()[0].originalIndex == 0);

        // Pending limit reached -> reject second Transfer BEFORE sending first byte!
        auto p2 = Endpoint::createPair();
        TS_REQUIRE(t, p2.has_value());
        std::vector<Endpoint> att2;
        att2.push_back(std::move(p2->second));
        const auto overLimit = sender.sendWithEndpoints(msg, att2, TransferMode::Transfer);
        TS_REQUIRE(t, !overLimit.ok() && overLimit.error()->code == IpcErrc::PendingLimitReached);
        TS_REQUIRE(t, overLimit.bytesSent() == 0);

        // Receiver actually receives the passed Endpoint and communicates over it!
        std::array<std::byte, 32> buf{};
        auto recv = receiver.receive(buf, 2);
        TS_REQUIRE(t, recv.has_value() && recv->bytesReceived == 4);
        TS_REQUIRE(t, recv->receivedEndpoints.size() == 1);

        const auto ping = bytesOf("ping");
        TS_REQUIRE(t, payloadPair->first.send(ping).value() == 4);
        auto pong = recv->receivedEndpoints[0].receive(buf);
        TS_REQUIRE(t, pong.has_value() && pong->bytesReceived == 4);
        TS_REQUIRE(t, std::memcmp(buf.data(), "ping", 4) == 0);

        // Idempotent query + confirm clears pending slot.
        TS_REQUIRE(t, sender.queryPendingTransfer(rec1.transferId()).has_value());
        auto confirmedRec = sender.confirmTransfer(rec1.transferId(), true);
        TS_REQUIRE(t, confirmedRec.has_value());
        TS_REQUIRE(t, confirmedRec->attachments()[0].state == AttachmentTransferState::ConfirmedReceived);
        TS_REQUIRE(t, sender.pendingTransferCount() == 0);
        TS_REQUIRE(t, !sender.queryPendingTransfer(rec1.transferId()).has_value());
    }
    TS_REQUIRE(t, detail::IpcTestAccess::liveOpenFdCount() == baselineFds);
}

void testPartialStreamSendDisconnectUncertain(TianShu::TestSupport::TestCounter& t)
{
    const std::size_t baselineFds = detail::IpcTestAccess::liveOpenFdCount();
    {
        auto streamPair = Endpoint::createPair({
            .mode = EndpointMode::ByteStream,
            .maxPendingTransfers = 4,
            .enableConfirmationProtocol = true});
        TS_REQUIRE(t, streamPair.has_value());
        auto attPair = Endpoint::createPair();
        TS_REQUIRE(t, attPair.has_value());
        std::vector<Endpoint> atts;
        atts.push_back(std::move(attPair->second));

        // PAL10: ByteStream sends first byte + attachment, then disconnects before suffix completes!
        detail::IpcTestAccess::injectPartialSendThenDisconnect(streamPair->first, 1);
        const auto payload = bytesOf("ABCD");
        const auto rec = streamPair->first.sendWithEndpoints(payload, atts, TransferMode::Transfer);
        TS_REQUIRE(t, !rec.ok());
        TS_REQUIRE(t, rec.error()->code == IpcErrc::Disconnected);
        TS_REQUIRE(t, rec.bytesRequested() == 4);
        TS_REQUIRE(t, rec.bytesSent() == 1);
        TS_REQUIRE(t, rec.hasPendingOrUncertainAttachments());
        TS_REQUIRE(t, rec.attachments().size() == 1);
        TS_REQUIRE(t, rec.attachments()[0].state == AttachmentTransferState::DisconnectedUncertain);
        TS_REQUIRE(t, rec.attachments()[0].localDisposition == LocalHandleDisposition::StillOwned);
        // Pending record preserved for verification (never blind resend!).
        TS_REQUIRE(t, streamPair->first.queryPendingTransfer(rec.transferId()).has_value());
    }
    TS_REQUIRE(t, detail::IpcTestAccess::liveOpenFdCount() == baselineFds);
}

} // namespace

int main()
{
    TianShu::TestSupport::TestCounter t;
    testMessageModeHalfCloseAndTruncationCleanup(t);
    testScmRightsTransferConfirmationAndPendingLimits(t);
    testPartialStreamSendDisconnectUncertain(t);
    return t.finish("C29.IPC");
}
