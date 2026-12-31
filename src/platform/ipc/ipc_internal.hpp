#ifndef TIANSHU_INTERNAL_IPC_HPP
#define TIANSHU_INTERNAL_IPC_HPP

#include <tianshu/ipc.hpp>

namespace TianShu::IPC::detail {

struct EndpointInternalAccess
{
    static const void* stateIdentity(const Endpoint& ep) noexcept;
    static int nativeFd(const Endpoint& ep) noexcept;
    static bool consumeLocalOwnership(Endpoint& ep) noexcept;
};

struct IpcTestAccess
{
    // Injects partial first-byte + attachment send followed by disconnect on next sendWithEndpoints.
    static void injectPartialSendThenDisconnect(Endpoint& ep, std::size_t firstChunkBytes) noexcept;
    static std::size_t liveOpenFdCount() noexcept;
};

} // namespace TianShu::IPC::detail

#endif
