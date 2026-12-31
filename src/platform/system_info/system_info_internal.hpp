#ifndef TIANSHU_INTERNAL_SYSTEM_INFO_HPP
#define TIANSHU_INTERNAL_SYSTEM_INFO_HPP

#include <tianshu/system_info.hpp>

namespace TianShu::System::detail {

struct SystemInfoOverrides
{
    bool failPageSize = false;
    bool failAffinity = false;
    bool emptyAffinity = false;
    bool failPhysicalTotal = false;
    bool failPhysicalAvailable = false;
    std::optional<std::uint64_t> overrideProcessLimit = std::nullopt;
    bool failInstructionSets = false;
    std::optional<std::vector<CpuId>> overrideCpus = std::nullopt;
};

struct SystemInfoTestAccess
{
    static Snapshot queryWithOverrides(const SystemInfoOverrides& overrides) noexcept;
};

} // namespace TianShu::System::detail

#endif
