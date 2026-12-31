#ifndef TIANSHU_INTERNAL_PROCESS_HPP
#define TIANSHU_INTERNAL_PROCESS_HPP

#include <tianshu/process.hpp>

#include <vector>

namespace TianShu::System::detail {

struct PreparedInheritBinding
{
    int sourceFd = -1;
    int targetSlot = -1;
    InheritMode mode = InheritMode::Transfer;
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
