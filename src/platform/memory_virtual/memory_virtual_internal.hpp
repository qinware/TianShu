#ifndef TIANSHU_INTERNAL_MEMORY_VIRTUAL_HPP
#define TIANSHU_INTERNAL_MEMORY_VIRTUAL_HPP

#include <tianshu/memory/virtual.hpp>

namespace TianShu::Memory::detail {

struct VirtualMemoryFaultPlan
{
    std::optional<std::size_t> failEnableAtPageOffset = std::nullopt;
    std::optional<std::size_t> failRevokeAtPageOffset = std::nullopt;
    bool failRecordPrealloc = false;
    bool failReleaseOnce = false;
};

struct VirtualMemoryTestAccess
{
    static void setFaultPlan(VirtualRegion& region, VirtualMemoryFaultPlan plan) noexcept;
    static void clearFaultPlan(VirtualRegion& region) noexcept;
};

} // namespace TianShu::Memory::detail

#endif
