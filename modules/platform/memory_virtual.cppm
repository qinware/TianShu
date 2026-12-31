module;

#include <tianshu/memory/virtual.hpp>

export module TianShu.Memory.Virtual;

export namespace TianShu::Memory {
using TianShu::Memory::VirtualMemoryErrc;
using TianShu::Memory::VirtualMemoryError;
using TianShu::Memory::PageSegmentStatus;
using TianShu::Memory::PageSegment;
using TianShu::Memory::VirtualReleaseDisposition;
using TianShu::Memory::VirtualReleaseResult;
using TianShu::Memory::PageAccessResult;
using TianShu::Memory::VirtualRegionStats;
using TianShu::Memory::VirtualRegion;
}
