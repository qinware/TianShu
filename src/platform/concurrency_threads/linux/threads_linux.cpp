#include "threads_internal.hpp"

#include <array>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <fstream>
#include <pthread.h>
#include <sched.h>
#include <string>
#include <unistd.h>
#include <vector>

namespace TianShu::Concurrency {

namespace {

constexpr std::size_t kLinuxMaxThreadNameBytes = 15;
constexpr std::uint32_t kLinuxCpuDomain = 0;
constexpr std::uint32_t kLinuxCpuGroup = 0;

std::size_t truncateUtf8Boundary(std::string_view input, std::size_t maxBytes) noexcept
{
    if (input.size() <= maxBytes) {
        return input.size();
    }
    std::size_t len = maxBytes;
    while (len > 0 && (static_cast<unsigned char>(input[len]) & 0xC0U) == 0x80U) {
        --len;
    }
    return len;
}

ThreadNameResult setNameImpl(
    pthread_t handle, std::string_view name, ThreadNameOptions options) noexcept
{
    if (name.find('\0') != std::string_view::npos) {
        return ThreadNameResult(
            ThreadOpErrc::InvalidArgument,
            NameLengthUnit::Utf8Bytes,
            kLinuxMaxThreadNameBytes,
            false);
    }

    bool truncated = false;
    std::size_t effectiveLen = name.size();
    if (effectiveLen > kLinuxMaxThreadNameBytes) {
        if (!options.allowTruncation) {
            return ThreadNameResult(
                ThreadOpErrc::NameTooLong,
                NameLengthUnit::Utf8Bytes,
                kLinuxMaxThreadNameBytes,
                false);
        }
        effectiveLen = truncateUtf8Boundary(name, kLinuxMaxThreadNameBytes);
        truncated = true;
    }

    std::array<char, kLinuxMaxThreadNameBytes + 1> buf{};
    if (effectiveLen > 0) {
        std::memcpy(buf.data(), name.data(), effectiveLen);
    }
    buf[effectiveLen] = '\0';

    const int rc = ::pthread_setname_np(handle, buf.data());
    if (rc != 0) {
        const auto errc = (rc == ERANGE) ? ThreadOpErrc::NameTooLong
                        : (rc == EPERM || rc == EACCES) ? ThreadOpErrc::PermissionDenied
                        : (rc == ESRCH) ? ThreadOpErrc::TargetNotJoinable
                        : ThreadOpErrc::OperationFailed;
        return ThreadNameResult(
            errc,
            NameLengthUnit::Utf8Bytes,
            kLinuxMaxThreadNameBytes,
            false,
            std::nullopt,
            rc);
    }

    try {
        return ThreadNameResult(
            ThreadOpErrc::Ok,
            NameLengthUnit::Utf8Bytes,
            kLinuxMaxThreadNameBytes,
            truncated,
            std::string(buf.data(), effectiveLen));
    } catch (...) {
        return ThreadNameResult(
            ThreadOpErrc::Ok,
            NameLengthUnit::Utf8Bytes,
            kLinuxMaxThreadNameBytes,
            truncated);
    }
}

ThreadNameResult getNameImpl(pthread_t handle) noexcept
{
    std::array<char, kLinuxMaxThreadNameBytes + 1> buf{};
    const int rc = ::pthread_getname_np(handle, buf.data(), buf.size());
    if (rc != 0) {
        const auto errc = (rc == ESRCH) ? ThreadOpErrc::TargetNotJoinable
                        : (rc == EPERM || rc == EACCES) ? ThreadOpErrc::PermissionDenied
                        : ThreadOpErrc::OperationFailed;
        return ThreadNameResult(
            errc,
            NameLengthUnit::Utf8Bytes,
            kLinuxMaxThreadNameBytes,
            false,
            std::nullopt,
            rc);
    }

    try {
        return ThreadNameResult(
            ThreadOpErrc::Ok,
            NameLengthUnit::Utf8Bytes,
            kLinuxMaxThreadNameBytes,
            false,
            std::string(buf.data()));
    } catch (...) {
        return ThreadNameResult(
            ThreadOpErrc::OperationFailed,
            NameLengthUnit::Utf8Bytes,
            kLinuxMaxThreadNameBytes,
            false,
            std::nullopt,
            ENOMEM);
    }
}

std::optional<std::vector<CpuTarget>> readAffinityImpl(pthread_t handle, int& outErr) noexcept
{
    cpu_set_t set;
    CPU_ZERO(&set);
    const int rc = ::pthread_getaffinity_np(handle, sizeof(set), &set);
    if (rc != 0) {
        outErr = rc;
        return std::nullopt;
    }

    try {
        std::vector<CpuTarget> result;
        for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
            if (CPU_ISSET(cpu, &set)) {
                result.push_back(CpuTarget{
                    kLinuxCpuDomain,
                    kLinuxCpuGroup,
                    static_cast<std::uint32_t>(cpu)});
            }
        }
        outErr = 0;
        return result;
    } catch (...) {
        outErr = ENOMEM;
        return std::nullopt;
    }
}

bool parseCpuListToSet(const std::string& text, cpu_set_t& outSet) noexcept
{
    CPU_ZERO(&outSet);
    std::size_t pos = 0;
    bool any = false;
    while (pos < text.size()) {
        while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == ',' ||
                                     text[pos] == '\n' || text[pos] == '\r')) {
            ++pos;
        }
        if (pos >= text.size()) {
            break;
        }
        std::size_t start = 0;
        const auto r1 = std::from_chars(text.data() + pos, text.data() + text.size(), start);
        if (r1.ec != std::errc{}) {
            return false;
        }
        pos = static_cast<std::size_t>(r1.ptr - text.data());
        std::size_t end = start;
        if (pos < text.size() && text[pos] == '-') {
            ++pos;
            const auto r2 = std::from_chars(text.data() + pos, text.data() + text.size(), end);
            if (r2.ec != std::errc{} || end < start) {
                return false;
            }
            pos = static_cast<std::size_t>(r2.ptr - text.data());
        }
        for (std::size_t cpu = start; cpu <= end && cpu < static_cast<std::size_t>(CPU_SETSIZE); ++cpu) {
            CPU_SET(static_cast<int>(cpu), &outSet);
            any = true;
        }
    }
    return any;
}

bool queryOnlineAllowedCpuSet(cpu_set_t& outSet) noexcept
{
    try {
        std::ifstream online("/sys/devices/system/cpu/online");
        if (online.is_open()) {
            std::string line;
            if (std::getline(online, line) && parseCpuListToSet(line, outSet)) {
                return true;
            }
        }
    } catch (...) {
        CPU_ZERO(&outSet);
    }

    CPU_ZERO(&outSet);
    const long n = ::sysconf(_SC_NPROCESSORS_CONF);
    if (n > 0) {
        const long limit = std::min<long>(n, CPU_SETSIZE);
        for (long i = 0; i < limit; ++i) {
            CPU_SET(static_cast<int>(i), &outSet);
        }
        return true;
    }
    return ::sched_getaffinity(0, sizeof(outSet), &outSet) == 0;
}

ThreadAffinityResult setAffinityImpl(
    pthread_t handle,
    std::span<const CpuTarget> cpus,
    bool forceReadbackFailure) noexcept
{
    std::vector<CpuTarget> reqCopy;
    try {
        reqCopy.assign(cpus.begin(), cpus.end());
    } catch (...) {
        return ThreadAffinityResult(
            ThreadOpErrc::OperationFailed,
            {},
            AffinityReadbackStatus::Unknown,
            {},
            ENOMEM);
    }

    if (cpus.empty()) {
        return ThreadAffinityResult(
            ThreadOpErrc::InvalidArgument,
            std::move(reqCopy),
            AffinityReadbackStatus::Unknown,
            {});
    }

    // Re-verify online CPU availability at operation time (never trust stale snapshot blindly,
    // and never confuse current thread's previously narrowed mask with system/cgroup allowed CPUs).
    cpu_set_t availableMask;
    CPU_ZERO(&availableMask);
    if (!queryOnlineAllowedCpuSet(availableMask)) {
        const int err = errno;
        return ThreadAffinityResult(
            ThreadOpErrc::OperationFailed,
            std::move(reqCopy),
            AffinityReadbackStatus::Unknown,
            {},
            err);
    }

    cpu_set_t targetMask;
    CPU_ZERO(&targetMask);
    for (const auto& target : cpus) {
        if (target.domain != kLinuxCpuDomain || target.group != kLinuxCpuGroup) {
            return ThreadAffinityResult(
                ThreadOpErrc::UnknownCpuDomain,
                std::move(reqCopy),
                AffinityReadbackStatus::Unknown,
                {});
        }
        if (target.id >= static_cast<std::uint32_t>(CPU_SETSIZE) ||
            !CPU_ISSET(static_cast<int>(target.id), &availableMask)) {
            return ThreadAffinityResult(
                ThreadOpErrc::CpuUnavailable,
                std::move(reqCopy),
                AffinityReadbackStatus::Unknown,
                {});
        }
        CPU_SET(static_cast<int>(target.id), &targetMask);
    }

    const int rc = ::pthread_setaffinity_np(handle, sizeof(targetMask), &targetMask);
    if (rc != 0) {
        const auto errc = (rc == EINVAL) ? ThreadOpErrc::CpuUnavailable
                        : (rc == EPERM || rc == EACCES) ? ThreadOpErrc::PermissionDenied
                        : (rc == ESRCH) ? ThreadOpErrc::TargetNotJoinable
                        : ThreadOpErrc::OperationFailed;
        return ThreadAffinityResult(
            errc,
            std::move(reqCopy),
            AffinityReadbackStatus::Unknown,
            {},
            rc);
    }

    // Set succeeded! Now read back independently (PAL09: set ok + readback unknown can coexist).
    if (forceReadbackFailure) {
        return ThreadAffinityResult(
            ThreadOpErrc::Ok,
            std::move(reqCopy),
            AffinityReadbackStatus::Unknown,
            {},
            EACCES);
    }

    int rbErr = 0;
    auto effective = readAffinityImpl(handle, rbErr);
    if (!effective.has_value()) {
        return ThreadAffinityResult(
            ThreadOpErrc::Ok,
            std::move(reqCopy),
            AffinityReadbackStatus::Unknown,
            {},
            rbErr);
    }

    return ThreadAffinityResult(
        ThreadOpErrc::Ok,
        std::move(reqCopy),
        AffinityReadbackStatus::Known,
        std::move(*effective));
}

ThreadAffinityResult getAffinityImpl(pthread_t handle) noexcept
{
    int err = 0;
    auto effective = readAffinityImpl(handle, err);
    if (!effective.has_value()) {
        const auto errc = (err == ESRCH) ? ThreadOpErrc::TargetNotJoinable
                        : (err == EPERM || err == EACCES) ? ThreadOpErrc::PermissionDenied
                        : ThreadOpErrc::ReadbackFailed;
        return ThreadAffinityResult(
            errc,
            {},
            AffinityReadbackStatus::Unknown,
            {},
            err);
    }
    return ThreadAffinityResult(
        ThreadOpErrc::Ok,
        {},
        AffinityReadbackStatus::Known,
        std::move(*effective));
}

} // namespace

ThreadNameResult set_current_thread_name(
    std::string_view name, ThreadNameOptions options) noexcept
{
    return setNameImpl(::pthread_self(), name, options);
}

ThreadNameResult get_current_thread_name() noexcept
{
    return getNameImpl(::pthread_self());
}

ThreadAffinityResult set_current_thread_affinity(std::span<const CpuTarget> cpus) noexcept
{
    return setAffinityImpl(::pthread_self(), cpus, false);
}

ThreadAffinityResult get_current_thread_affinity() noexcept
{
    return getAffinityImpl(::pthread_self());
}

ThreadNameResult set_thread_name(
    std::thread& target, std::string_view name, ThreadNameOptions options) noexcept
{
    if (!target.joinable()) {
        return ThreadNameResult(
            ThreadOpErrc::TargetNotJoinable,
            NameLengthUnit::Utf8Bytes,
            kLinuxMaxThreadNameBytes,
            false);
    }
    return setNameImpl(target.native_handle(), name, options);
}

ThreadNameResult set_thread_name(
    std::jthread& target, std::string_view name, ThreadNameOptions options) noexcept
{
    if (!target.joinable()) {
        return ThreadNameResult(
            ThreadOpErrc::TargetNotJoinable,
            NameLengthUnit::Utf8Bytes,
            kLinuxMaxThreadNameBytes,
            false);
    }
    return setNameImpl(target.native_handle(), name, options);
}

ThreadNameResult get_thread_name(std::thread& target) noexcept
{
    if (!target.joinable()) {
        return ThreadNameResult(
            ThreadOpErrc::TargetNotJoinable,
            NameLengthUnit::Utf8Bytes,
            kLinuxMaxThreadNameBytes,
            false);
    }
    return getNameImpl(target.native_handle());
}

ThreadNameResult get_thread_name(std::jthread& target) noexcept
{
    if (!target.joinable()) {
        return ThreadNameResult(
            ThreadOpErrc::TargetNotJoinable,
            NameLengthUnit::Utf8Bytes,
            kLinuxMaxThreadNameBytes,
            false);
    }
    return getNameImpl(target.native_handle());
}

ThreadAffinityResult set_thread_affinity(
    std::thread& target, std::span<const CpuTarget> cpus) noexcept
{
    if (!target.joinable()) {
        return ThreadAffinityResult(
            ThreadOpErrc::TargetNotJoinable,
            {},
            AffinityReadbackStatus::Unknown,
            {});
    }
    return setAffinityImpl(target.native_handle(), cpus, false);
}

ThreadAffinityResult set_thread_affinity(
    std::jthread& target, std::span<const CpuTarget> cpus) noexcept
{
    if (!target.joinable()) {
        return ThreadAffinityResult(
            ThreadOpErrc::TargetNotJoinable,
            {},
            AffinityReadbackStatus::Unknown,
            {});
    }
    return setAffinityImpl(target.native_handle(), cpus, false);
}

ThreadAffinityResult get_thread_affinity(std::thread& target) noexcept
{
    if (!target.joinable()) {
        return ThreadAffinityResult(
            ThreadOpErrc::TargetNotJoinable,
            {},
            AffinityReadbackStatus::Unknown,
            {});
    }
    return getAffinityImpl(target.native_handle());
}

ThreadAffinityResult get_thread_affinity(std::jthread& target) noexcept
{
    if (!target.joinable()) {
        return ThreadAffinityResult(
            ThreadOpErrc::TargetNotJoinable,
            {},
            AffinityReadbackStatus::Unknown,
            {});
    }
    return getAffinityImpl(target.native_handle());
}

ThreadAffinityResult detail::ThreadsTestAccess::setCurrentAffinityWithReadbackFailure(
    std::span<const CpuTarget> cpus) noexcept
{
    return setAffinityImpl(::pthread_self(), cpus, true);
}

} // namespace TianShu::Concurrency
