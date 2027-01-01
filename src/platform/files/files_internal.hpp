#ifndef TIANSHU_PLATFORM_FILES_INTERNAL_HPP
#define TIANSHU_PLATFORM_FILES_INTERNAL_HPP

#include <tianshu/io/files.hpp>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <optional>

namespace TianShu::IO::detail {

#if defined(_WIN32)
using NativeFileHandle = std::intptr_t;
inline constexpr NativeFileHandle kInvalidNativeFileHandle = -1;
#else
using NativeFileHandle = int;
inline constexpr NativeFileHandle kInvalidNativeFileHandle = -1;
#endif

struct FileState
{
    mutable std::mutex mutex;
    NativeFileHandle fd = kInvalidNativeFileHandle;
    bool closed = false;
    std::uint64_t activeOps = 0;
    std::uint64_t activeDependents = 0;
    bool observationBound = false;
    bool observationClaimed = false;
    std::uint64_t nextObservationToken = 1;
    FileVersionEvidence boundEvidence{};
    // Controlled test hook (never exposed in public headers) to verify M10 close-with-error-consumed.
    int (*closeFn)(NativeFileHandle) noexcept = nullptr;
};

struct FileInternalAccess
{
    static std::shared_ptr<FileState> stateOf(const File& file) noexcept
    {
        return file.m_state;
    }

    static FileIdentity makeIdentity(std::uint64_t domain, std::uint64_t object) noexcept
    {
        return FileIdentity{domain, object};
    }

    static FileVersionEvidence makeEvidence(
        std::uint64_t domain,
        std::uint64_t object,
        std::uint64_t size,
        std::int64_t mtimeSec,
        std::int64_t mtimeNsec,
        std::int64_t ctimeSec,
        std::int64_t ctimeNsec,
        std::uint64_t token) noexcept
    {
        FileVersionEvidence ev;
        ev.m_domain = domain;
        ev.m_object = object;
        ev.m_size = size;
        ev.m_mtimeSec = mtimeSec;
        ev.m_mtimeNsec = mtimeNsec;
        ev.m_ctimeSec = ctimeSec;
        ev.m_ctimeNsec = ctimeNsec;
        ev.m_observationToken = token;
        ev.m_valid = true;
        return ev;
    }

    static std::uint64_t domainOf(const FileVersionEvidence& ev) noexcept { return ev.m_domain; }
    static std::uint64_t objectOf(const FileVersionEvidence& ev) noexcept { return ev.m_object; }
    static std::int64_t mtimeSecOf(const FileVersionEvidence& ev) noexcept { return ev.m_mtimeSec; }
    static std::int64_t mtimeNsecOf(const FileVersionEvidence& ev) noexcept { return ev.m_mtimeNsec; }
    static std::int64_t ctimeSecOf(const FileVersionEvidence& ev) noexcept { return ev.m_ctimeSec; }
    static std::int64_t ctimeNsecOf(const FileVersionEvidence& ev) noexcept { return ev.m_ctimeNsec; }

    // Acquires a duplicate native handle/fd under FileState lock for independent mapping lifetime.
    static std::expected<NativeFileHandle, FileError> dupNativeFd(const File& file) noexcept;

    // Exclusively claims the bound publication observation for FilePublication.
    static std::expected<FileVersionEvidence, FileError> claimBoundObservation(File& file) noexcept;
    static void unclaimBoundObservation(File& file, bool releaseBinding) noexcept;

    // Test-only hook for injecting close() failure while native handle/fd is consumed (M10).
    static void setCloseHookForTest(File& file, int (*fn)(NativeFileHandle) noexcept) noexcept;
    static NativeFileHandle nativeFdForTest(const File& file) noexcept;
};

} // namespace TianShu::IO::detail

#endif
