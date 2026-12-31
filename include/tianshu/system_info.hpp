#ifndef TIANSHU_SYSTEM_INFO_HPP
#define TIANSHU_SYSTEM_INFO_HPP

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace TianShu::System {

namespace detail {
struct SystemInfoTestAccess;
} // namespace detail

enum class FieldStatus
{
    Known,
    Unknown,
    Unavailable
};

class SamplingContext
{
public:
    constexpr SamplingContext() noexcept = default;
    constexpr SamplingContext(
        std::uint64_t sampleId,
        std::chrono::steady_clock::time_point sampledAt,
        std::string_view scope,
        std::optional<std::int64_t> nativeError = std::nullopt) noexcept
        : m_sampleId(sampleId)
        , m_sampledAt(sampledAt)
        , m_scope(scope)
        , m_nativeError(nativeError)
    {
    }

    [[nodiscard]] constexpr std::uint64_t sampleId() const noexcept { return m_sampleId; }
    [[nodiscard]] constexpr std::chrono::steady_clock::time_point sampledAt() const noexcept
    {
        return m_sampledAt;
    }
    [[nodiscard]] constexpr std::string_view scope() const noexcept { return m_scope; }
    [[nodiscard]] constexpr const std::optional<std::int64_t>& nativeError() const noexcept
    {
        return m_nativeError;
    }

private:
    std::uint64_t m_sampleId = 0;
    std::chrono::steady_clock::time_point m_sampledAt{};
    std::string_view m_scope{};
    std::optional<std::int64_t> m_nativeError = std::nullopt;
};

template <class T>
class FieldResult
{
public:
    FieldResult(FieldStatus status, std::optional<T> value, SamplingContext context) noexcept
        : m_status(status)
        , m_value(std::move(value))
        , m_context(context)
    {
    }

    [[nodiscard]] FieldStatus status() const noexcept { return m_status; }
    [[nodiscard]] bool isKnown() const noexcept
    {
        return m_status == FieldStatus::Known && m_value.has_value();
    }
    [[nodiscard]] bool isUnknown() const noexcept { return m_status == FieldStatus::Unknown; }
    [[nodiscard]] bool isUnavailable() const noexcept
    {
        return m_status == FieldStatus::Unavailable;
    }
    [[nodiscard]] const std::optional<T>& value() const & noexcept { return m_value; }
    [[nodiscard]] const SamplingContext& context() const & noexcept { return m_context; }

private:
    FieldStatus m_status = FieldStatus::Unknown;
    std::optional<T> m_value = std::nullopt;
    SamplingContext m_context{};
};

// Processor identifier explicitly scoped by domain, group, and in-domain id.
// Positional index in an array must never be treated as processor identity.
struct CpuId
{
    std::uint32_t domain = 0;
    std::uint32_t group = 0;
    std::uint32_t id = 0;

    [[nodiscard]] constexpr bool operator==(const CpuId&) const noexcept = default;
};

struct InstructionSetInfo
{
    bool sse2 = false;
    bool avx = false;
    bool avx2 = false;
    bool avx512f = false;
    bool aes = false;
    bool neon = false;

    [[nodiscard]] constexpr bool operator==(const InstructionSetInfo&) const noexcept = default;
};

// Read-only system observation snapshot.
// Intentionally non-aggregate and non-structured-bindable so fields can evolve safely.
class Snapshot
{
public:
    Snapshot(const Snapshot&) = default;
    Snapshot(Snapshot&&) noexcept = default;
    Snapshot& operator=(const Snapshot&) = delete;
    Snapshot& operator=(Snapshot&&) = delete;
    ~Snapshot() = default;

    // Performs a one-shot query without creating threads or persistent subscriptions.
    [[nodiscard]] static Snapshot query() noexcept;

    [[nodiscard]] const FieldResult<std::size_t>& pageGranularity() const & noexcept
    {
        return m_pageGranularity;
    }
    [[nodiscard]] const FieldResult<std::size_t>& allocationGranularity() const & noexcept
    {
        return m_allocationGranularity;
    }
    [[nodiscard]] const FieldResult<InstructionSetInfo>& instructionSets() const & noexcept
    {
        return m_instructionSets;
    }

    // Distinct memory metrics: physical total is NEVER filled from process/cgroup limits.
    [[nodiscard]] const FieldResult<std::uint64_t>& physicalMemoryTotalBytes() const & noexcept
    {
        return m_physicalMemoryTotalBytes;
    }
    [[nodiscard]] const FieldResult<std::uint64_t>& physicalMemoryAvailableBytes() const & noexcept
    {
        return m_physicalMemoryAvailableBytes;
    }
    [[nodiscard]] const FieldResult<std::uint64_t>& processMemoryLimitBytes() const & noexcept
    {
        return m_processMemoryLimitBytes;
    }

    // Borrowed span of available CPUs is restricted to lvalue Snapshot instances.
    // Known-and-empty is a valid Known result.
    [[nodiscard]] FieldResult<std::span<const CpuId>> availableCpus() const & noexcept
    {
        if (m_availableCpusStatus == FieldStatus::Known) {
            return FieldResult<std::span<const CpuId>>(
                FieldStatus::Known,
                std::span<const CpuId>(m_availableCpus.data(), m_availableCpus.size()),
                m_availableCpusContext);
        }
        return FieldResult<std::span<const CpuId>>(
            m_availableCpusStatus,
            std::nullopt,
            m_availableCpusContext);
    }
    FieldResult<std::span<const CpuId>> availableCpus() const && = delete;
    FieldResult<std::span<const CpuId>> availableCpus() && = delete;

    // Returns true only when all fields were captured as a provably atomic joint snapshot.
    [[nodiscard]] bool isCoherentJointSnapshot() const noexcept
    {
        return m_coherentJointSnapshot;
    }

private:
    friend struct detail::SystemInfoTestAccess;

    Snapshot() noexcept;

    FieldResult<std::size_t> m_pageGranularity;
    FieldResult<std::size_t> m_allocationGranularity;
    FieldResult<InstructionSetInfo> m_instructionSets;
    FieldResult<std::uint64_t> m_physicalMemoryTotalBytes;
    FieldResult<std::uint64_t> m_physicalMemoryAvailableBytes;
    FieldResult<std::uint64_t> m_processMemoryLimitBytes;

    FieldStatus m_availableCpusStatus = FieldStatus::Unknown;
    std::vector<CpuId> m_availableCpus;
    SamplingContext m_availableCpusContext{};
    bool m_coherentJointSnapshot = false;
};

} // namespace TianShu::System

#endif
