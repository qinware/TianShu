#include "system_info_internal.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
#include <intrin.h>
#endif

#include <atomic>
#include <chrono>
#include <cstdint>
#include <limits>
#include <vector>

namespace TianShu::System {

namespace {

std::atomic<std::uint64_t> g_nextSampleId{1};
constexpr std::uint32_t kWinCpuDomain = 0;

std::uint64_t nextSampleId() noexcept
{
    return g_nextSampleId.fetch_add(1, std::memory_order_relaxed);
}

FieldResult<InstructionSetInfo> queryIsa(bool forceFail) noexcept
{
    const auto now = std::chrono::steady_clock::now();
    const std::uint64_t id = nextSampleId();
    if (forceFail) {
        return FieldResult<InstructionSetInfo>(
            FieldStatus::Unavailable,
            std::nullopt,
            SamplingContext(id, now, "cpu.isa", static_cast<std::int64_t>(ERROR_NOT_SUPPORTED)));
    }

    InstructionSetInfo info{};
#if defined(_M_X64) || defined(_M_IX86) || defined(__x86_64__) || defined(__i386__)
    int regs[4]{};
    ::__cpuid(regs, 0);
    const int maxLeaf = regs[0];
    if (maxLeaf >= 1) {
        ::__cpuid(regs, 1);
        const auto ecx1 = static_cast<std::uint32_t>(regs[2]);
        const auto edx1 = static_cast<std::uint32_t>(regs[3]);
        info.sse2 = (edx1 & (1U << 26U)) != 0U;
        info.aes = (ecx1 & (1U << 25U)) != 0U;
        const bool osxsave = (ecx1 & (1U << 27U)) != 0U;
        const bool avxHw = (ecx1 & (1U << 28U)) != 0U;
        unsigned long long xcr0 = 0;
        if (osxsave) {
            xcr0 = ::_xgetbv(0);
        }
        const bool osAvx = osxsave && ((xcr0 & 0x6ULL) == 0x6ULL);
        info.avx = avxHw && osAvx;
        if (maxLeaf >= 7) {
            int regs7[4]{};
            ::__cpuidex(regs7, 7, 0);
            const auto ebx7 = static_cast<std::uint32_t>(regs7[1]);
            info.avx2 = info.avx && ((ebx7 & (1U << 5U)) != 0U);
            const bool osAvx512 = osxsave && ((xcr0 & 0xE6ULL) == 0xE6ULL);
            info.avx512f = osAvx512 && ((ebx7 & (1U << 16U)) != 0U);
        }
    }
    return FieldResult<InstructionSetInfo>(
        FieldStatus::Known, info, SamplingContext(id, now, "cpu.isa.x86"));
#elif defined(_M_ARM64) || defined(__aarch64__)
    info.neon = true;
    return FieldResult<InstructionSetInfo>(
        FieldStatus::Known, info, SamplingContext(id, now, "cpu.isa.arm64"));
#else
    return FieldResult<InstructionSetInfo>(
        FieldStatus::Unknown, std::nullopt, SamplingContext(id, now, "cpu.isa.unknown"));
#endif
}

std::optional<std::uint64_t> queryJobMemoryLimit() noexcept
{
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION jeli{};
    DWORD retLen = 0;
    if (!::QueryInformationJobObject(
            nullptr, JobObjectExtendedLimitInformation, &jeli, sizeof(jeli), &retLen)) {
        return std::nullopt;
    }
    const DWORD flags = jeli.BasicLimitInformation.LimitFlags;
    std::optional<std::uint64_t> limit = std::nullopt;
    if ((flags & JOB_OBJECT_LIMIT_PROCESS_MEMORY) != 0U && jeli.ProcessMemoryLimit > 0) {
        limit = static_cast<std::uint64_t>(jeli.ProcessMemoryLimit);
    }
    if ((flags & JOB_OBJECT_LIMIT_JOB_MEMORY) != 0U && jeli.JobMemoryLimit > 0) {
        const auto jl = static_cast<std::uint64_t>(jeli.JobMemoryLimit);
        if (!limit.has_value() || jl < *limit) {
            limit = jl;
        }
    }
    return limit;
}

} // namespace

Snapshot::Snapshot() noexcept
    : m_pageGranularity(FieldStatus::Unknown, std::nullopt, SamplingContext())
    , m_allocationGranularity(FieldStatus::Unknown, std::nullopt, SamplingContext())
    , m_instructionSets(FieldStatus::Unknown, std::nullopt, SamplingContext())
    , m_physicalMemoryTotalBytes(FieldStatus::Unknown, std::nullopt, SamplingContext())
    , m_physicalMemoryAvailableBytes(FieldStatus::Unknown, std::nullopt, SamplingContext())
    , m_processMemoryLimitBytes(FieldStatus::Unknown, std::nullopt, SamplingContext())
{
}

Snapshot detail::SystemInfoTestAccess::queryWithOverrides(
    const SystemInfoOverrides& overrides) noexcept
{
    Snapshot snap;

    // 1. Page and allocation granularity (distinct on Windows: typically 4 KiB vs 64 KiB!)
    {
        const auto now = std::chrono::steady_clock::now();
        const std::uint64_t sid = nextSampleId();
        if (overrides.failPageSize) {
            snap.m_pageGranularity = FieldResult<std::size_t>(
                FieldStatus::Unavailable,
                std::nullopt,
                SamplingContext(sid, now, "windows.GetSystemInfo.pageSize", static_cast<std::int64_t>(ERROR_INVALID_PARAMETER)));
            snap.m_allocationGranularity = FieldResult<std::size_t>(
                FieldStatus::Unavailable,
                std::nullopt,
                SamplingContext(nextSampleId(), now, "windows.GetSystemInfo.allocationGranularity", static_cast<std::int64_t>(ERROR_INVALID_PARAMETER)));
        } else {
            SYSTEM_INFO si{};
            ::GetSystemInfo(&si);
            if (si.dwPageSize > 0 && si.dwAllocationGranularity > 0) {
                snap.m_pageGranularity = FieldResult<std::size_t>(
                    FieldStatus::Known,
                    static_cast<std::size_t>(si.dwPageSize),
                    SamplingContext(sid, now, "windows.GetSystemInfo.pageSize"));
                snap.m_allocationGranularity = FieldResult<std::size_t>(
                    FieldStatus::Known,
                    static_cast<std::size_t>(si.dwAllocationGranularity),
                    SamplingContext(nextSampleId(), now, "windows.GetSystemInfo.allocationGranularity"));
            } else {
                snap.m_pageGranularity = FieldResult<std::size_t>(
                    FieldStatus::Unavailable,
                    std::nullopt,
                    SamplingContext(sid, now, "windows.GetSystemInfo.pageSize"));
                snap.m_allocationGranularity = FieldResult<std::size_t>(
                    FieldStatus::Unavailable,
                    std::nullopt,
                    SamplingContext(nextSampleId(), now, "windows.GetSystemInfo.allocationGranularity"));
            }
        }
    }

    // 2. Instruction set
    snap.m_instructionSets = queryIsa(overrides.failInstructionSets);

    // 3. Process-available CPU set (domain=0, group=processor group, id=in-group bit index)
    {
        const auto now = std::chrono::steady_clock::now();
        const std::uint64_t sid = nextSampleId();
        if (overrides.failAffinity) {
            snap.m_availableCpusStatus = FieldStatus::Unavailable;
            snap.m_availableCpusContext = SamplingContext(
                sid, now, "windows.process.affinity", static_cast<std::int64_t>(ERROR_ACCESS_DENIED));
        } else if (overrides.overrideCpus.has_value()) {
            try {
                snap.m_availableCpus = *overrides.overrideCpus;
                snap.m_availableCpusStatus = FieldStatus::Known;
                snap.m_availableCpusContext = SamplingContext(sid, now, "windows.process.affinity");
            } catch (...) {
                snap.m_availableCpusStatus = FieldStatus::Unknown;
                snap.m_availableCpusContext = SamplingContext(
                    sid, now, "windows.process.affinity", static_cast<std::int64_t>(ERROR_OUTOFMEMORY));
            }
        } else if (overrides.emptyAffinity) {
            snap.m_availableCpus.clear();
            snap.m_availableCpusStatus = FieldStatus::Known;
            snap.m_availableCpusContext = SamplingContext(sid, now, "windows.process.affinity");
        } else {
            try {
                USHORT groupCount = 0;
                (void)::GetProcessGroupAffinity(::GetCurrentProcess(), &groupCount, nullptr);
                std::vector<USHORT> groups(groupCount, 0);
                if (groupCount > 0 &&
                    ::GetProcessGroupAffinity(::GetCurrentProcess(), &groupCount, groups.data())) {
                    if (groupCount == 1) {
                        DWORD_PTR procMask = 0;
                        DWORD_PTR sysMask = 0;
                        if (::GetProcessAffinityMask(::GetCurrentProcess(), &procMask, &sysMask)) {
                            const std::uint32_t grp = static_cast<std::uint32_t>(groups[0]);
                            for (std::uint32_t bit = 0; bit < sizeof(DWORD_PTR) * 8U; ++bit) {
                                if ((procMask & (DWORD_PTR{1} << bit)) != 0U) {
                                    snap.m_availableCpus.push_back(CpuId{kWinCpuDomain, grp, bit});
                                }
                            }
                            snap.m_availableCpusStatus = FieldStatus::Known;
                            snap.m_availableCpusContext =
                                SamplingContext(sid, now, "windows.process.affinity");
                        } else {
                            const DWORD err = ::GetLastError();
                            snap.m_availableCpusStatus = FieldStatus::Unavailable;
                            snap.m_availableCpusContext = SamplingContext(
                                sid, now, "windows.process.affinity", static_cast<std::int64_t>(err));
                        }
                    } else {
                        for (USHORT g : groups) {
                            const DWORD cnt = ::GetActiveProcessorCount(g);
                            for (DWORD cpu = 0; cpu < cnt; ++cpu) {
                                snap.m_availableCpus.push_back(
                                    CpuId{kWinCpuDomain, static_cast<std::uint32_t>(g), static_cast<std::uint32_t>(cpu)});
                            }
                        }
                        snap.m_availableCpusStatus = FieldStatus::Known;
                        snap.m_availableCpusContext =
                            SamplingContext(sid, now, "windows.process.group_affinity");
                    }
                } else {
                    const DWORD err = ::GetLastError();
                    snap.m_availableCpusStatus = FieldStatus::Unavailable;
                    snap.m_availableCpusContext = SamplingContext(
                        sid, now, "windows.process.affinity", static_cast<std::int64_t>(err));
                }
            } catch (...) {
                snap.m_availableCpus.clear();
                snap.m_availableCpusStatus = FieldStatus::Unknown;
                snap.m_availableCpusContext = SamplingContext(
                    sid, now, "windows.process.affinity", static_cast<std::int64_t>(ERROR_OUTOFMEMORY));
            }
        }
    }

    // 4. Physical machine memory total & available (strictly separate from process/job limits!)
    {
        const auto now = std::chrono::steady_clock::now();
        MEMORYSTATUSEX ms{};
        ms.dwLength = sizeof(ms);
        const bool ok = ::GlobalMemoryStatusEx(&ms) != FALSE;
        const DWORD err = ok ? ERROR_SUCCESS : ::GetLastError();

        if (overrides.failPhysicalTotal) {
            snap.m_physicalMemoryTotalBytes = FieldResult<std::uint64_t>(
                FieldStatus::Unknown,
                std::nullopt,
                SamplingContext(nextSampleId(), now, "windows.GlobalMemoryStatusEx.ullTotalPhys",
                    static_cast<std::int64_t>(ERROR_ACCESS_DENIED)));
        } else if (ok) {
            snap.m_physicalMemoryTotalBytes = FieldResult<std::uint64_t>(
                FieldStatus::Known,
                static_cast<std::uint64_t>(ms.ullTotalPhys),
                SamplingContext(nextSampleId(), now, "windows.GlobalMemoryStatusEx.ullTotalPhys"));
        } else {
            snap.m_physicalMemoryTotalBytes = FieldResult<std::uint64_t>(
                FieldStatus::Unknown,
                std::nullopt,
                SamplingContext(nextSampleId(), now, "windows.GlobalMemoryStatusEx.ullTotalPhys",
                    static_cast<std::int64_t>(err)));
        }

        if (overrides.failPhysicalAvailable) {
            snap.m_physicalMemoryAvailableBytes = FieldResult<std::uint64_t>(
                FieldStatus::Unavailable,
                std::nullopt,
                SamplingContext(nextSampleId(), now, "windows.GlobalMemoryStatusEx.ullAvailPhys",
                    static_cast<std::int64_t>(ERROR_ACCESS_DENIED)));
        } else if (ok) {
            snap.m_physicalMemoryAvailableBytes = FieldResult<std::uint64_t>(
                FieldStatus::Known,
                static_cast<std::uint64_t>(ms.ullAvailPhys),
                SamplingContext(nextSampleId(), now, "windows.GlobalMemoryStatusEx.ullAvailPhys"));
        } else {
            snap.m_physicalMemoryAvailableBytes = FieldResult<std::uint64_t>(
                FieldStatus::Unknown,
                std::nullopt,
                SamplingContext(nextSampleId(), now, "windows.GlobalMemoryStatusEx.ullAvailPhys",
                    static_cast<std::int64_t>(err)));
        }
    }

    // 5. Process/Job memory limit (NEVER fills physicalMemoryTotalBytes!)
    {
        const auto now = std::chrono::steady_clock::now();
        const std::uint64_t sid = nextSampleId();
        if (overrides.overrideProcessLimit.has_value()) {
            snap.m_processMemoryLimitBytes = FieldResult<std::uint64_t>(
                FieldStatus::Known,
                overrides.overrideProcessLimit,
                SamplingContext(sid, now, "windows.job.memory_limit"));
        } else if (const auto lim = queryJobMemoryLimit(); lim.has_value()) {
            snap.m_processMemoryLimitBytes = FieldResult<std::uint64_t>(
                FieldStatus::Known,
                lim,
                SamplingContext(sid, now, "windows.job.memory_limit"));
        } else {
            snap.m_processMemoryLimitBytes = FieldResult<std::uint64_t>(
                FieldStatus::Unknown,
                std::nullopt,
                SamplingContext(sid, now, "windows.job.memory_limit"));
        }
    }

    snap.m_coherentJointSnapshot = false;
    return snap;
}

Snapshot Snapshot::query() noexcept
{
    return detail::SystemInfoTestAccess::queryWithOverrides({});
}

} // namespace TianShu::System
