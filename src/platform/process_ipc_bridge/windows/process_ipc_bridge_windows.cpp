#include "process_internal.hpp"
#include "ipc_internal.hpp"

#include <tianshu/ipc.hpp>
#include <tianshu/process.hpp>

#include <cstdint>
#include <expected>
#include <span>
#include <typeinfo>
#include <unordered_set>
#include <vector>

extern "C" bool tianshu_process_ipc_bridge_try_dispatch(
    const void* optionsVoid,
    void* childrenData,
    std::size_t childrenCount,
    const std::type_info* elementType,
    void* outResultVoid) noexcept
{
    using namespace TianShu::System;
    using namespace TianShu::System::detail;
    using TianShu::IPC::Endpoint;
    using TianShu::IPC::EndpointMode;
    using TianShu::IPC::detail::EndpointInternalAccess;

    if (elementType == nullptr || *elementType != typeid(Endpoint)) {
        return false;
    }

    const auto& options = *static_cast<const ProcessStartOptions*>(optionsVoid);
    auto& outResult =
        *static_cast<std::expected<Process, ProcessStartError>*>(outResultVoid);

    auto valid = ProcessInternalAccess::validateOptions(options, true);
    if (!valid) {
        outResult = std::unexpected(std::move(valid.error()));
        return true;
    }

    const auto& slots = options.inheritSlots();
    if (slots.size() != childrenCount) {
        outResult = std::unexpected(
            ProcessStartError{ProcessStartErrc::InheritCountMismatch, std::nullopt, {}});
        return true;
    }

    auto* childrenPtr = static_cast<Endpoint*>(childrenData);
    std::span<Endpoint> children(childrenPtr, childrenCount);

    std::vector<PreparedInheritBinding> bindings;
    std::vector<InheritEndpointOutcome> outcomes;
    try {
        bindings.reserve(childrenCount);
        outcomes.assign(childrenCount, InheritEndpointOutcome::NotAttempted);

        std::unordered_set<const void*> seenSources;
        for (std::size_t i = 0; i < childrenCount; ++i) {
            const void* id = EndpointInternalAccess::stateIdentity(children[i]);
            const auto handleVal = EndpointInternalAccess::nativeFd(children[i]);
            if (id == nullptr || handleVal == TianShu::IPC::detail::kInvalidNativeIpcHandle) {
                outResult = std::unexpected(
                    ProcessStartError{ProcessStartErrc::InvalidInheritSource, std::nullopt, {}});
                return true;
            }
            if (!seenSources.insert(id).second) {
                outResult = std::unexpected(
                    ProcessStartError{ProcessStartErrc::DuplicateInheritSource, std::nullopt, {}});
                return true;
            }
            const std::uint8_t modeByte =
                (children[i].capabilities().mode == EndpointMode::ByteStream) ? 0U : 1U;
            bindings.push_back(PreparedInheritBinding{
                static_cast<NativeInheritHandle>(handleVal),
                slots[i].targetSlot,
                slots[i].mode,
                modeByte});
        }
    } catch (...) {
        outResult = std::unexpected(ProcessStartError{ProcessStartErrc::SpawnFailed, std::nullopt, {}});
        return true;
    }

    const bool injectParentFailure = ProcessTestAccess::consumeBridgePostCreateFailure();
    std::vector<InheritEndpointOutcome> initialOutcomes;
    try {
        initialOutcomes = outcomes;
    } catch (...) {
        outResult = std::unexpected(ProcessStartError{ProcessStartErrc::SpawnFailed, std::nullopt, {}});
        return true;
    }
    auto proc = ProcessInternalAccess::spawnWithBindings(
        options, bindings, injectParentFailure, std::move(initialOutcomes));
    if (!proc) {
        outResult = std::unexpected(std::move(proc.error()));
        return true;
    }

    for (std::size_t i = 0; i < childrenCount; ++i) {
        if (slots[i].mode == InheritMode::Transfer) {
            const bool consumed = EndpointInternalAccess::consumeLocalOwnership(children[i]);
            outcomes[i] = consumed ? InheritEndpointOutcome::Transferred
                                   : InheritEndpointOutcome::Uncertain;
        } else {
            outcomes[i] = InheritEndpointOutcome::BorrowedActive;
        }
    }
    ProcessInternalAccess::setInheritOutcomes(*proc, std::move(outcomes));

    outResult.emplace(std::move(*proc));
    return true;
}
