#include <tianshu/ipc.hpp>
#include <tianshu/process.hpp>
#include "ipc_internal.hpp"
#include "process_internal.hpp"
#include "test_assert.hpp"

#include <array>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace {

using namespace TianShu::System;
using namespace TianShu::IPC;

int runV14Child(int slot)
{
    auto ep = Endpoint::openInheritedSlot(slot, {.mode = EndpointMode::Message});
    if (!ep) {
        return 40;
    }

    std::array<std::byte, 64> buf{};
    auto msg = ep->receive(buf, 1);
    if (!msg || msg->bytesReceived != 4 || std::memcmp(buf.data(), "PING", 4) != 0) {
        return 41;
    }

    // Echo back over inherited channel (and over received SCM_RIGHTS channel if provided).
    const char reply[] = "PONG";
    if (!ep->send(std::as_bytes(std::span<const char>(reply, 4)))) {
        return 42;
    }
    if (!msg->receivedEndpoints.empty()) {
        const char subReply[] = "SUB!";
        if (!msg->receivedEndpoints[0].send(std::as_bytes(std::span<const char>(subReply, 4)))) {
            return 43;
        }
    }
    return 0;
}

void testV14Case1ProtectedProcessIpcFlow(TianShu::TestSupport::TestCounter& t, const std::filesystem::path& self)
{
    const std::size_t baselineFds = TianShu::IPC::detail::IpcTestAccess::liveOpenFdCount();
    {
        auto pair = Endpoint::createPair({
            .mode = EndpointMode::Message,
            .enableConfirmationProtocol = true});
        TS_REQUIRE(t, pair.has_value());
        auto& [parentEp, childEp] = *pair;

        // 1. Pre-bind rejections MUST leave childEp intact!
        {
            // Count mismatch
            ProcessStartOptions badCount;
            badCount.setExecutable(self)
                .addArgument("--v14-child")
                .addArgument("3")
                .inheritWorkingDirectory()
                .inheritEnvironment()
                .addInheritSlot(3, InheritMode::Transfer)
                .addInheritSlot(4, InheritMode::Transfer);
            auto r1 = Process::start(badCount, std::span<Endpoint>(&childEp, 1));
            TS_REQUIRE(t, !r1.has_value() && r1.error().code == ProcessStartErrc::InheritCountMismatch);
            TS_REQUIRE(t, childEp.isOpen());

            // Duplicate target slot
            auto dummyPair = Endpoint::createPair();
            TS_REQUIRE(t, dummyPair.has_value());
            std::vector<Endpoint> two;
            two.push_back(std::move(dummyPair->first));
            two.push_back(std::move(dummyPair->second));
            ProcessStartOptions dupTarget;
            dupTarget.setExecutable(self)
                .inheritWorkingDirectory()
                .inheritEnvironment()
                .addInheritSlot(5, InheritMode::Transfer)
                .addInheritSlot(5, InheritMode::Transfer);
            auto r2 = Process::start(dupTarget, std::span<Endpoint>(two));
            TS_REQUIRE(t, !r2.has_value() && r2.error().code == ProcessStartErrc::DuplicateInheritTarget);
            TS_REQUIRE(t, two[0].isOpen() && two[1].isOpen());

            // Arbitrary raw int span rejected as Unsupported even when Process+IPC bridge IS linked!
            int rawFds[1] = {3};
            ProcessStartOptions oneSlot;
            oneSlot.setExecutable(self)
                .inheritWorkingDirectory()
                .inheritEnvironment()
                .addInheritSlot(3, InheritMode::Transfer);
            auto rRaw = Process::start(oneSlot, std::span<int>(rawFds));
            TS_REQUIRE(t, !rRaw.has_value() && rRaw.error().code == ProcessStartErrc::Unsupported);

            // Exec failure (nonexistent binary) leaves original Endpoint open and intact!
            ProcessStartOptions badExe;
            badExe.setExecutable("/nonexistent_v14_binary_xyz")
                .inheritWorkingDirectory()
                .inheritEnvironment()
                .addInheritSlot(3, InheritMode::Transfer);
            auto rBad = Process::start(badExe, std::span<Endpoint>(&childEp, 1));
            TS_REQUIRE(t, !rBad.has_value() && rBad.error().code == ProcessStartErrc::ExecFailed);
            TS_REQUIRE(t, childEp.isOpen());
        }

        // 2. Real cross-process communication over inherited IPC::Endpoint + nested SCM_RIGHTS!
        ProcessStartOptions opts;
        opts.setExecutable(self)
            .addArgument("--v14-child")
            .addArgument("3")
            .inheritWorkingDirectory()
            .inheritEnvironment()
            .addInheritSlot(3, InheritMode::Transfer);

        auto proc = Process::start(opts, std::span<Endpoint>(&childEp, 1));
        TS_REQUIRE(t, proc.has_value());
        TS_REQUIRE(t, proc->parentInitStatus() == ParentInitStatus::Ready);
        TS_REQUIRE(t, proc->inheritOutcomes().size() == 1);
        TS_REQUIRE(t, proc->inheritOutcomes()[0] == InheritEndpointOutcome::Transferred);
        // Transfer consumed parent's copy of childEp!
        TS_REQUIRE(t, !childEp.isOpen());

        // Send PING + a nested SCM_RIGHTS endpoint to the real child process!
        auto subPair = Endpoint::createPair({.mode = EndpointMode::Message});
        TS_REQUIRE(t, subPair.has_value());
        std::vector<Endpoint> subAtts;
        subAtts.push_back(std::move(subPair->second));
        const char ping[] = "PING";
        const auto sendRec = parentEp.sendWithEndpoints(
            std::as_bytes(std::span<const char>(ping, 4)), subAtts, TransferMode::Transfer);
        TS_REQUIRE(t, sendRec.ok());

        std::array<std::byte, 32> buf{};
        auto reply = parentEp.receive(buf);
        TS_REQUIRE(t, reply.has_value() && reply->bytesReceived == 4);
        TS_REQUIRE(t, std::memcmp(buf.data(), "PONG", 4) == 0);

        auto subReply = subPair->first.receive(buf);
        TS_REQUIRE(t, subReply.has_value() && subReply->bytesReceived == 4);
        TS_REQUIRE(t, std::memcmp(buf.data(), "SUB!", 4) == 0);

        TS_REQUIRE(t, parentEp.confirmTransfer(sendRec.transferId(), true).has_value());

        const auto exitSt = proc->wait(std::chrono::steady_clock::now() + std::chrono::seconds(5));
        TS_REQUIRE(t, exitSt.has_value() && exitSt->kind() == ProcessExitKind::Exited && exitSt->exitCode() == 0);
    }
    TS_REQUIRE(t, TianShu::IPC::detail::IpcTestAccess::liveOpenFdCount() == baselineFds);
}

void testV14PostCreateFailureAndTakeoverRejection(
    TianShu::TestSupport::TestCounter& t, const std::filesystem::path& self)
{
    auto pair = Endpoint::createPair({.mode = EndpointMode::Message});
    TS_REQUIRE(t, pair.has_value());
    auto& [parentEp, childEp] = *pair;

    ProcessStartOptions opts;
    opts.setExecutable(self)
        .addArgument("--v14-child")
        .addArgument("3")
        .inheritWorkingDirectory()
        .inheritEnvironment()
        .addInheritSlot(3, InheritMode::Transfer);

    // X09 & PAL06: Post-create parent failure via bridge STILL delivers live Process with wait rights!
    TianShu::System::detail::ProcessTestAccess::setNextBridgePostCreateFailure(true);
    auto proc = Process::start(opts, std::span<Endpoint>(&childEp, 1));
    TS_REQUIRE(t, proc.has_value());
    TS_REQUIRE(t, proc->parentInitStatus() == ParentInitStatus::Failed);
    TS_REQUIRE(t, proc->ownsWaitResponsibility());
    TS_REQUIRE(t, proc->inheritOutcomes()[0] == InheritEndpointOutcome::Transferred);
    TS_REQUIRE(t, !childEp.isOpen());

    // Rejected takeover preserves ownership; closing parentEp lets child exit cleanly and parent reaps!
    TS_REQUIRE(t, !proc->handoff([](Process&&) { return false; }).has_value());
    TS_REQUIRE(t, proc->ownsWaitResponsibility());
    TS_REQUIRE(t, parentEp.close().has_value());

    const auto st = proc->wait(std::chrono::steady_clock::now() + std::chrono::seconds(5));
    TS_REQUIRE(t, st.has_value() && st->kind() == ProcessExitKind::Exited);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc >= 3 && std::string(argv[1]) == "--v14-child") {
        return runV14Child(std::atoi(argv[2]));
    }
    const auto self = std::filesystem::canonical(argv[0]);
    TianShu::TestSupport::TestCounter t;
    testV14Case1ProtectedProcessIpcFlow(t, self);
    testV14PostCreateFailureAndTakeoverRejection(t, self);
    return t.finish("V14.ProcessIPC");
}
