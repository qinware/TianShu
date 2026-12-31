#include "system_info_internal.hpp"

#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <sched.h>
#include <string>
#include <sys/resource.h>
#include <unistd.h>

namespace TianShu::System {

namespace {

std::atomic<std::uint64_t> g_nextSampleId{1};

constexpr std::uint32_t kLinuxCpuDomain = 0;
constexpr std::uint32_t kLinuxCpuGroup = 0;

std::uint64_t nextSampleId() noexcept
{
    return g_nextSampleId.fetch_add(1, std::memory_order_relaxed);
}

bool parseProcMeminfoKiB(const char* key, std::uint64_t& outBytes) noexcept
{
    try {
        std::ifstream file("/proc/meminfo");
        if (!file.is_open()) {
            return false;
        }
        const std::string prefix(key);
        std::string line;
        while (std::getline(file, line)) {
            if (line.rfind(prefix, 0) == 0) {
                const char* p = line.data() + prefix.size();
                const char* end = line.data() + line.size();
                while (p < end && (*p == ' ' || *p == '\t' || *p == ':')) {
                    ++p;
                }
                std::uint64_t kib = 0;
                const auto res = std::from_chars(p, end, kib);
                if (res.ec != std::errc{}) {
                    return false;
                }
                if (kib > std::numeric_limits<std::uint64_t>::max() / 1024ULL) {
                    return false;
                }
                outBytes = kib * 1024ULL;
                return true;
            }
        }
        return false;
    } catch (...) {
        return false;
    }
}

std::optional<std::uint64_t> readCgroupMemoryLimit() noexcept
{
    try {
        // Try cgroup v2 current process path via /proc/self/cgroup
        std::ifstream cg("/proc/self/cgroup");
        if (cg.is_open()) {
            std::string line;
            while (std::getline(cg, line)) {
                if (line.rfind("0::", 0) == 0) {
                    const std::string rel = line.substr(3);
                    const std::string maxPath = "/sys/fs/cgroup" + rel + "/memory.max";
                    std::ifstream maxFile(maxPath);
                    if (maxFile.is_open()) {
                        std::string token;
                        if (maxFile >> token && token != "max") {
                            std::uint64_t val = 0;
                            const auto res = std::from_chars(
                                token.data(), token.data() + token.size(), val);
                            if (res.ec == std::errc{} && val > 0) {
                                return val;
                            }
                        }
                    }
                    break;
                }
            }
        }
    } catch (...) {
        // Fallback to RLIMIT_AS below if cgroup paths are inaccessible or OOM occurs.
        return std::nullopt;
    }

    // Fallback to RLIMIT_AS if finite
    struct rlimit rl{};
    if (::getrlimit(RLIMIT_AS, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY) {
        return static_cast<std::uint64_t>(rl.rlim_cur);
    }
    return std::nullopt;
}

FieldResult<InstructionSetInfo> queryIsa(bool forceFail) noexcept
{
    const auto now = std::chrono::steady_clock::now();
    const std::uint64_t id = nextSampleId();
    if (forceFail) {
        return FieldResult<InstructionSetInfo>(
            FieldStatus::Unavailable,
            std::nullopt,
            SamplingContext(id, now, "cpu.isa", ENOTSUP));
    }

    InstructionSetInfo info{};
#if defined(__x86_64__) || defined(__i386__)
    __builtin_cpu_init();
    info.sse2 = __builtin_cpu_supports("sse2") != 0;
    info.avx = __builtin_cpu_supports("avx") != 0;
    info.avx2 = __builtin_cpu_supports("avx2") != 0;
    info.avx512f = __builtin_cpu_supports("avx512f") != 0;
    info.aes = __builtin_cpu_supports("aes") != 0;
    return FieldResult<InstructionSetInfo>(
        FieldStatus::Known, info, SamplingContext(id, now, "cpu.isa.x86"));
#elif defined(__aarch64__)
    info.neon = true;
    return FieldResult<InstructionSetInfo>(
        FieldStatus::Known, info, SamplingContext(id, now, "cpu.isa.arm64"));
#else
    return FieldResult<InstructionSetInfo>(
        FieldStatus::Unknown, std::nullopt, SamplingContext(id, now, "cpu.isa.unknown"));
#endif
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

    // 1. Page and allocation granularity
    {
        const auto now = std::chrono::steady_clock::now();
        const std::uint64_t sid = nextSampleId();
        if (overrides.failPageSize) {
            snap.m_pageGranularity = FieldResult<std::size_t>(
                FieldStatus::Unavailable,
                std::nullopt,
                SamplingContext(sid, now, "linux.sysconf.pagesize", EINVAL));
            snap.m_allocationGranularity = FieldResult<std::size_t>(
                FieldStatus::Unavailable,
                std::nullopt,
                SamplingContext(nextSampleId(), now, "linux.mmap.granularity", EINVAL));
        } else {
            errno = 0;
            const long ps = ::sysconf(_SC_PAGESIZE);
            if (ps > 0) {
                const auto gran = static_cast<std::size_t>(ps);
                snap.m_pageGranularity = FieldResult<std::size_t>(
                    FieldStatus::Known,
                    gran,
                    SamplingContext(sid, now, "linux.sysconf.pagesize"));
                snap.m_allocationGranularity = FieldResult<std::size_t>(
                    FieldStatus::Known,
                    gran,
                    SamplingContext(nextSampleId(), now, "linux.mmap.granularity"));
            } else {
                const int err = errno;
                snap.m_pageGranularity = FieldResult<std::size_t>(
                    FieldStatus::Unavailable,
                    std::nullopt,
                    SamplingContext(sid, now, "linux.sysconf.pagesize", err));
                snap.m_allocationGranularity = FieldResult<std::size_t>(
                    FieldStatus::Unavailable,
                    std::nullopt,
                    SamplingContext(nextSampleId(), now, "linux.mmap.granularity", err));
            }
        }
    }

    // 2. Instruction set
    snap.m_instructionSets = queryIsa(overrides.failInstructionSets);

    // 3. Process-available CPU set via sched_getaffinity (domain + group + id)
    {
        const auto now = std::chrono::steady_clock::now();
        const std::uint64_t sid = nextSampleId();
        if (overrides.failAffinity) {
            snap.m_availableCpusStatus = FieldStatus::Unavailable;
            snap.m_availableCpusContext =
                SamplingContext(sid, now, "linux.process.sched_getaffinity", EPERM);
        } else if (overrides.overrideCpus.has_value()) {
            try {
                snap.m_availableCpus = *overrides.overrideCpus;
                snap.m_availableCpusStatus = FieldStatus::Known;
                snap.m_availableCpusContext =
                    SamplingContext(sid, now, "linux.process.sched_getaffinity");
            } catch (...) {
                snap.m_availableCpusStatus = FieldStatus::Unknown;
                snap.m_availableCpusContext =
                    SamplingContext(sid, now, "linux.process.sched_getaffinity", ENOMEM);
            }
        } else if (overrides.emptyAffinity) {
            snap.m_availableCpus.clear();
            snap.m_availableCpusStatus = FieldStatus::Known;
            snap.m_availableCpusContext =
                SamplingContext(sid, now, "linux.process.sched_getaffinity");
        } else {
            cpu_set_t set;
            CPU_ZERO(&set);
            if (::sched_getaffinity(0, sizeof(set), &set) == 0) {
                try {
                    for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
                        if (CPU_ISSET(cpu, &set)) {
                            snap.m_availableCpus.push_back(CpuId{
                                kLinuxCpuDomain,
                                kLinuxCpuGroup,
                                static_cast<std::uint32_t>(cpu)});
                        }
                    }
                    snap.m_availableCpusStatus = FieldStatus::Known;
                    snap.m_availableCpusContext =
                        SamplingContext(sid, now, "linux.process.sched_getaffinity");
                } catch (...) {
                    snap.m_availableCpus.clear();
                    snap.m_availableCpusStatus = FieldStatus::Unknown;
                    snap.m_availableCpusContext =
                        SamplingContext(sid, now, "linux.process.sched_getaffinity", ENOMEM);
                }
            } else {
                const int err = errno;
                snap.m_availableCpusStatus = FieldStatus::Unavailable;
                snap.m_availableCpusContext =
                    SamplingContext(sid, now, "linux.process.sched_getaffinity", err);
            }
        }
    }

    // 4. Physical machine memory total & available (strictly separate from process limits!)
    {
        const auto now = std::chrono::steady_clock::now();
        std::uint64_t totalBytes = 0;
        if (overrides.failPhysicalTotal) {
            snap.m_physicalMemoryTotalBytes = FieldResult<std::uint64_t>(
                FieldStatus::Unknown,
                std::nullopt,
                SamplingContext(nextSampleId(), now, "linux.proc.meminfo.MemTotal", EACCES));
        } else if (parseProcMeminfoKiB("MemTotal", totalBytes)) {
            snap.m_physicalMemoryTotalBytes = FieldResult<std::uint64_t>(
                FieldStatus::Known,
                totalBytes,
                SamplingContext(nextSampleId(), now, "linux.proc.meminfo.MemTotal"));
        } else {
            snap.m_physicalMemoryTotalBytes = FieldResult<std::uint64_t>(
                FieldStatus::Unknown,
                std::nullopt,
                SamplingContext(nextSampleId(), now, "linux.proc.meminfo.MemTotal"));
        }

        std::uint64_t availBytes = 0;
        if (overrides.failPhysicalAvailable) {
            snap.m_physicalMemoryAvailableBytes = FieldResult<std::uint64_t>(
                FieldStatus::Unavailable,
                std::nullopt,
                SamplingContext(nextSampleId(), now, "linux.proc.meminfo.MemAvailable", EACCES));
        } else if (parseProcMeminfoKiB("MemAvailable", availBytes)) {
            snap.m_physicalMemoryAvailableBytes = FieldResult<std::uint64_t>(
                FieldStatus::Known,
                availBytes,
                SamplingContext(nextSampleId(), now, "linux.proc.meminfo.MemAvailable"));
        } else {
            snap.m_physicalMemoryAvailableBytes = FieldResult<std::uint64_t>(
                FieldStatus::Unknown,
                std::nullopt,
                SamplingContext(nextSampleId(), now, "linux.proc.meminfo.MemAvailable"));
        }
    }

    // 5. Process/cgroup memory limit (NEVER fills physicalMemoryTotalBytes!)
    {
        const auto now = std::chrono::steady_clock::now();
        const std::uint64_t sid = nextSampleId();
        if (overrides.overrideProcessLimit.has_value()) {
            snap.m_processMemoryLimitBytes = FieldResult<std::uint64_t>(
                FieldStatus::Known,
                overrides.overrideProcessLimit,
                SamplingContext(sid, now, "linux.process.memory_limit"));
        } else if (const auto lim = readCgroupMemoryLimit(); lim.has_value()) {
            snap.m_processMemoryLimitBytes = FieldResult<std::uint64_t>(
                FieldStatus::Known,
                lim,
                SamplingContext(sid, now, "linux.process.memory_limit"));
        } else {
            snap.m_processMemoryLimitBytes = FieldResult<std::uint64_t>(
                FieldStatus::Unknown,
                std::nullopt,
                SamplingContext(sid, now, "linux.process.memory_limit"));
        }
    }

    // Linux queries are independent syscalls/files; never claim atomic joint consistency.
    snap.m_coherentJointSnapshot = false;
    return snap;
}

Snapshot Snapshot::query() noexcept
{
    return detail::SystemInfoTestAccess::queryWithOverrides({});
}

} // namespace TianShu::System
