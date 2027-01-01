#ifndef TIANSHU_INTERNAL_IPC_HPP
#define TIANSHU_INTERNAL_IPC_HPP

#include <tianshu/ipc.hpp>

namespace TianShu::IPC::detail {

#if defined(_WIN32)
using NativeIpcHandle = std::intptr_t;
inline constexpr NativeIpcHandle kInvalidNativeIpcHandle = -1;
#else
using NativeIpcHandle = int;
inline constexpr NativeIpcHandle kInvalidNativeIpcHandle = -1;
#endif

struct EndpointInternalAccess
{
    static const void* stateIdentity(const Endpoint& ep) noexcept;
    static NativeIpcHandle nativeFd(const Endpoint& ep) noexcept;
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
