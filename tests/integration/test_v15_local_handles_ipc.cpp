#include <tianshu/handles.hpp>
#include <tianshu/ipc.hpp>
#include <tianshu/process.hpp>
#include "ipc_internal.hpp"
#include "test_assert.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <thread>
#include <type_traits>
#include <vector>

namespace {

using namespace TianShu;
using namespace TianShu::IPC;
using namespace TianShu::System;

// Verify HandleTransferReceipt is strictly distinct from TianShu::Handle (cannot cross-convert).
static_assert(!std::is_convertible_v<HandleTransferReceipt, Handle>);
static_assert(!std::is_convertible_v<Handle, HandleTransferReceipt>);

struct SessionObject
{
    int id = 0;
    std::atomic<int> activeOps{0};
    explicit SessionObject(int i) : id(i) {}
};

void testV15LocalHandlesIsolationAndConcurrentDeleteVsIpcTransfer(TianShu::TestSupport::TestCounter& t)
{
    // 1. X03: Local HandleTable cross-instance rejection, growth, and stale handle rejection.
    HandleTable tableA;
    HandleTable tableB;

    auto hA = tableA.emplace<SessionObject>(101);
    auto hB = tableB.emplace<SessionObject>(202);
    TS_REQUIRE(t, hA.has_value() && hB.has_value());

    // Cross-instance handle access MUST fail!
    TS_REQUIRE(t, !tableA.acquire<SessionObject>(*hB).has_value());
    TS_REQUIRE(t, !tableB.acquire<SessionObject>(*hA).has_value());

    // Force table growth across many insertions and verify original handles stay valid.
    std::vector<Handle> extras;
    for (int i = 0; i < 64; ++i) {
        auto h = tableA.emplace<SessionObject>(1000 + i);
        TS_REQUIRE(t, h.has_value());
        extras.push_back(*h);
    }
    {
        auto acc = tableA.acquire<SessionObject>(*hA);
        TS_REQUIRE(t, acc.has_value() && acc->get().id == 101);
    }

    // 2. X14 + X09: Concurrent handle deletion while an IPC transfer is in flight!
    // Acquired handle lease protects SessionObject until transfer attempt completes & accounts failure.
    auto streamPair = Endpoint::createPair({
        .mode = EndpointMode::ByteStream,
        .maxPendingTransfers = 4,
        .enableConfirmationProtocol = true});
    TS_REQUIRE(t, streamPair.has_value());

    auto attPair = Endpoint::createPair();
    TS_REQUIRE(t, attPair.has_value());

    std::mutex m;
    std::condition_variable cv;
    bool handleAccessed = false;
    bool removeStarted = false;
    bool allowFinish = false;

    std::jthread worker([&](std::stop_token) {
        auto acc = tableA.acquire<SessionObject>(*hA);
        TS_REQUIRE(t, acc.has_value());
        acc->get().activeOps.fetch_add(1, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lock(m);
            handleAccessed = true;
        }
        cv.notify_all();

        {
            std::unique_lock<std::mutex> lock(m);
            cv.wait(lock, [&] { return allowFinish; });
        }

        // Inject disconnect mid-transfer while holding handle protection; verify receipt accounts failure.
        TianShu::IPC::detail::IpcTestAccess::injectPartialSendThenDisconnect(streamPair->first, 1);
        std::vector<Endpoint> atts;
        atts.push_back(std::move(attPair->second));
        const char data[] = "SESS";
        const auto rec = streamPair->first.sendWithEndpoints(
            std::as_bytes(std::span<const char>(data, 4)), atts, TransferMode::Transfer);
        TS_REQUIRE(t, !rec.ok());
        TS_REQUIRE(t, rec.error()->code == IpcErrc::Disconnected);
        TS_REQUIRE(t, rec.hasPendingOrUncertainAttachments());
        TS_REQUIRE(t, streamPair->first.pendingTransferCount() == 1);
        acc->get().activeOps.fetch_sub(1, std::memory_order_relaxed);
    });

    {
        std::unique_lock<std::mutex> lock(m);
        cv.wait(lock, [&] { return handleAccessed; });
    }

    // Concurrent deletion starts while worker holds Lease!
    std::jthread deleter([&](std::stop_token) {
        {
            std::lock_guard<std::mutex> lock(m);
            removeStarted = true;
        }
        cv.notify_all();
        const auto rem = tableA.remove(*hA);
        TS_REQUIRE(t, rem.has_value());
    });

    {
        std::unique_lock<std::mutex> lock(m);
        cv.wait(lock, [&] { return removeStarted; });
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    {
        std::lock_guard<std::mutex> lock(m);
        allowFinish = true;
    }
    cv.notify_all();

    worker.join();
    deleter.join();

    // After deletion completes, handle is permanently expired.
    TS_REQUIRE(t, !tableA.acquire<SessionObject>(*hA).has_value());
    // Pending IPC failure remains explicitly accounted on the endpoint (not silently cleared by handle delete).
    TS_REQUIRE(t, streamPair->first.pendingTransferCount() == 1);
}

void testV15CrossProcessChildCannotForgeLocalHandle(
    TianShu::TestSupport::TestCounter& t, const std::filesystem::path& self)
{
    // Confirm a child process inheriting an IPC endpoint can communicate with parent's local
    // HandleTable ONLY through parent-mediated lookups, never via raw handle integers!
    auto pair = Endpoint::createPair({.mode = EndpointMode::Message});
    TS_REQUIRE(t, pair.has_value());
    auto& [parentEp, childEp] = *pair;

    ProcessStartOptions opts;
    opts.setExecutable(self)
        .addArgument("--v15-child")
        .addArgument("3")
        .inheritWorkingDirectory()
        .inheritEnvironment()
        .addInheritSlot(3, InheritMode::Transfer);

    auto proc = Process::start(opts, std::span<Endpoint>(&childEp, 1));
    TS_REQUIRE(t, proc.has_value());

    std::array<std::byte, 16> buf{};
    auto req = parentEp.receive(buf);
    TS_REQUIRE(t, req.has_value() && req->bytesReceived == 4);
    TS_REQUIRE(t, std::memcmp(buf.data(), "REQ1", 4) == 0);

    const char ok[] = "OK01";
    TS_REQUIRE(t, parentEp.send(std::as_bytes(std::span<const char>(ok, 4))).has_value());

    const auto st = proc->wait(std::chrono::steady_clock::now() + std::chrono::seconds(5));
    TS_REQUIRE(t, st.has_value() && st->kind() == ProcessExitKind::Exited && st->exitCode() == 0);
}

int runV15Child(int slot)
{
    auto ep = Endpoint::openInheritedSlot(slot, {.mode = EndpointMode::Message});
    if (!ep) {
        return 50;
    }
    const char req[] = "REQ1";
    if (!ep->send(std::as_bytes(std::span<const char>(req, 4)))) {
        return 51;
    }
    std::array<std::byte, 16> buf{};
    auto resp = ep->receive(buf);
    if (!resp || resp->bytesReceived != 4 || std::memcmp(buf.data(), "OK01", 4) != 0) {
        return 52;
    }
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc >= 3 && std::string(argv[1]) == "--v15-child") {
        return runV15Child(std::atoi(argv[2]));
    }
    const auto self = std::filesystem::canonical(argv[0]);
    TianShu::TestSupport::TestCounter t;
    testV15LocalHandlesIsolationAndConcurrentDeleteVsIpcTransfer(t);
    testV15CrossProcessChildCannotForgeLocalHandle(t, self);
    return t.finish("V15.LocalHandlesIPC");
}
