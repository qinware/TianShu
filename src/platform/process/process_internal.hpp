#ifndef TIANSHU_INTERNAL_PROCESS_HPP
#define TIANSHU_INTERNAL_PROCESS_HPP

#include <tianshu/process.hpp>

#include <vector>

namespace TianShu::System::detail {

#if defined(_WIN32)
using NativeInheritHandle = std::intptr_t;
inline constexpr NativeInheritHandle kInvalidNativeInheritHandle = -1;
#else
using NativeInheritHandle = int;
inline constexpr NativeInheritHandle kInvalidNativeInheritHandle = -1;
#endif

struct PreparedInheritBinding
{
    NativeInheritHandle sourceFd = kInvalidNativeInheritHandle;
    int targetSlot = -1;
    InheritMode mode = InheritMode::Transfer;
#if defined(_WIN32)
    std::uint8_t endpointMode = 1; // 0 = ByteStream, 1 = Message
#endif
};

struct ProcessInternalAccess
{
    static std::expected<void, ProcessStartError> validateOptions(
        const ProcessStartOptions& options, bool allowInheritSlots) noexcept;

    static std::expected<Process, ProcessStartError> spawnWithBindings(
        const ProcessStartOptions& options,
        std::span<const PreparedInheritBinding> bindings,
        bool injectPostCreateParentFailure,
        std::vector<InheritEndpointOutcome> initialOutcomes) noexcept;

    static void setInheritOutcomes(
        Process& proc, std::vector<InheritEndpointOutcome> outcomes) noexcept;
};

struct ProcessTestAccess
{
    static std::expected<Process, ProcessStartError> startWithPostCreateParentFailure(
        const ProcessStartOptions& options) noexcept;
    static void setNextBridgePostCreateFailure(bool enable) noexcept;
    static bool consumeBridgePostCreateFailure() noexcept;
    static std::uint64_t waitpidReapCount(const Process& proc) noexcept;
};

} // namespace TianShu::System::detail

#endif
