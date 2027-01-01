#ifndef TIANSHU_PLATFORM_FILE_MAPPING_INTERNAL_HPP
#define TIANSHU_PLATFORM_FILE_MAPPING_INTERNAL_HPP

#include <tianshu/io/file_mapping.hpp>
#include "../files/files_internal.hpp"

#include <atomic>
#include <cstddef>
#include <mutex>

namespace TianShu::IO::detail {

struct MappingState
{
    mutable std::mutex mutex;
    void* rawBase = nullptr;
    std::size_t rawSpan = 0;
    const std::byte* logicalData = nullptr;
    std::size_t logicalSize = 0;
    NativeFileHandle auxFd = kInvalidNativeFileHandle;
    bool closed = false;
    bool emptyMapping = false;
    std::size_t activeSlices = 0;
    bool ownerReleased = false;
    std::atomic<int> unmapCount{0};
    int (*auxCloseHook)(NativeFileHandle) noexcept = nullptr;

    ~MappingState() noexcept;
    void tryReleaseNativeLocked() noexcept;
};

struct FileMappingInternalAccess
{
    static void setAuxCloseHookForTest(FileMapping& mapping, int (*fn)(NativeFileHandle) noexcept) noexcept;
    static int unmapCountForTest(const FileMapping& mapping) noexcept;
    static std::shared_ptr<MappingState> stateForTest(const FileMapping& mapping) noexcept;
};

} // namespace TianShu::IO::detail

#endif
