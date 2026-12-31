#include "process_internal.hpp"
#include "ipc_internal.hpp"

#include <tianshu/ipc.hpp>
#include <tianshu/process.hpp>

#include <cerrno>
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
    using TianShu::IPC::detail::EndpointInternalAccess;

    if (elementType == nullptr || *elementType != typeid(Endpoint)) {
        return false;
    }

    const auto& options = *static_cast<const ProcessStartOptions*>(optionsVoid);
    auto& outResult =
        *static_cast<std::expected<Process, ProcessStartError>*>(outResultVoid);

    // 1. Validate base ProcessStartOptions with inherit slots permitted.
    auto valid = ProcessInternalAccess::validateOptions(options, true);
    if (!valid) {
        outResult = std::unexpected(std::move(valid.error()));
        return true;
    }

    const auto& slots = options.inheritSlots();
    if (slots.size() != childrenCount) {
        outResult = std::unexpected(ProcessStartError{
            ProcessStartErrc::InheritCountMismatch,
            std::nullopt,
            "inheritSlots count does not match children span size"});
        return true;
    }

    auto* childrenPtr = static_cast<Endpoint*>(childrenData);
    std::span<Endpoint> children(childrenPtr, childrenCount);

    // 2. Validate every source Endpoint: non-null, open, and NO duplicate source identity!
    std::vector<PreparedInheritBinding> bindings;
    std::vector<InheritEndpointOutcome> outcomes;
    try {
        bindings.reserve(childrenCount);
        outcomes.assign(childrenCount, InheritEndpointOutcome::NotAttempted);

        std::unordered_set<const void*> seenSources;
        for (std::size_t i = 0; i < childrenCount; ++i) {
            const void* id = EndpointInternalAccess::stateIdentity(children[i]);
            const int fd = EndpointInternalAccess::nativeFd(children[i]);
            if (id == nullptr || fd < 0) {
                outResult = std::unexpected(ProcessStartError{
                    ProcessStartErrc::InvalidInheritSource,
                    std::nullopt,
                    "closed or moved-out IPC::Endpoint cannot be inherited"});
                return true;
            }
            if (!seenSources.insert(id).second) {
                outResult = std::unexpected(ProcessStartError{
                    ProcessStartErrc::DuplicateInheritSource,
                    std::nullopt,
                    "duplicate IPC::Endpoint source in children span"});
                return true;
            }
            bindings.push_back(PreparedInheritBinding{
                fd, slots[i].targetSlot, slots[i].mode});
        }
    } catch (...) {
        outResult = std::unexpected(ProcessStartError{ProcessStartErrc::SpawnFailed, ENOMEM});
        return true;
    }

    // 3. Perform protected spawn with fd bindings.
    const bool injectParentFailure = ProcessTestAccess::consumeBridgePostCreateFailure();
    auto proc = ProcessInternalAccess::spawnWithBindings(
        options, bindings, injectParentFailure, outcomes);
    if (!proc) {
        // Confirmed NOT created: original parent Endpoint objects remain untouched!
        outResult = std::unexpected(std::move(proc.error()));
        return true;
    }

    // 4. Child is CONFIRMED created: apply per-endpoint disposition (Transfer consumes parent copy,
    // Borrow leaves parent copy open).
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
