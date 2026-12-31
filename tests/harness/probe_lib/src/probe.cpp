#include <tianshu_probe/probe.hpp>
#include "private_detail.hpp"

#include <typeinfo>

namespace TianShuProbe {

std::uint64_t ProbeValue::touchNonInline() const noexcept
{
    return id ^ priv::kMixSalt;
}

const void* probeTypeIdentityAddress() noexcept
{
    return &typeid(ProbeValue);
}

std::expected<ProbeValue, ProbeErrc> makeProbeValue(std::uint64_t id, int* destroyCount) noexcept
{
    if (id == std::numeric_limits<std::uint64_t>::max()) {
        return std::unexpected(ProbeErrc::InvalidRange);
    }
    return ProbeValue{id, destroyCount};
}

} // namespace TianShuProbe
