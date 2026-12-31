#ifndef TIANSHU_CONCURRENCY_THREADS_HPP
#define TIANSHU_CONCURRENCY_THREADS_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace TianShu::Concurrency {

namespace detail {
struct ThreadsTestAccess;
} // namespace detail

// Independent processor identifier (domain, group, in-domain id).
// Does NOT depend on SystemInfo.
struct CpuTarget
{
    std::uint32_t domain = 0;
    std::uint32_t group = 0;
    std::uint32_t id = 0;

    [[nodiscard]] constexpr bool operator==(const CpuTarget&) const noexcept = default;
};

enum class ThreadOpErrc
{
    Ok,
    InvalidArgument,
    NameTooLong,
    InvalidEncoding,
    UnknownCpuDomain,
    CpuUnavailable,
    TargetNotJoinable,
    PermissionDenied,
    Unsupported,
    ReadbackFailed,
    OperationFailed
};

enum class NameLengthUnit
{
    Utf8Bytes,
    Utf16CodeUnits
};

struct ThreadNameOptions
{
    bool allowTruncation = false;
};

class ThreadNameResult
{
public:
    ThreadNameResult(
        ThreadOpErrc error,
        NameLengthUnit lengthUnit,
        std::size_t maxLengthUnits,
        bool truncated,
        std::optional<std::string> appliedName = std::nullopt,
        std::optional<std::int64_t> nativeCode = std::nullopt) noexcept
        : m_error(error)
        , m_lengthUnit(lengthUnit)
        , m_maxLengthUnits(maxLengthUnits)
        , m_truncated(truncated)
        , m_appliedName(std::move(appliedName))
        , m_nativeCode(nativeCode)
    {
    }

    [[nodiscard]] bool ok() const noexcept { return m_error == ThreadOpErrc::Ok; }
    [[nodiscard]] ThreadOpErrc error() const noexcept { return m_error; }
    [[nodiscard]] NameLengthUnit lengthUnit() const noexcept { return m_lengthUnit; }
    [[nodiscard]] std::size_t maxLengthUnits() const noexcept { return m_maxLengthUnits; }
    [[nodiscard]] bool truncated() const noexcept { return m_truncated; }
    [[nodiscard]] const std::optional<std::string>& name() const & noexcept
    {
        return m_appliedName;
    }
    [[nodiscard]] const std::optional<std::int64_t>& nativeCode() const noexcept
    {
        return m_nativeCode;
    }

private:
    ThreadOpErrc m_error = ThreadOpErrc::OperationFailed;
    NameLengthUnit m_lengthUnit = NameLengthUnit::Utf8Bytes;
    std::size_t m_maxLengthUnits = 0;
    bool m_truncated = false;
    std::optional<std::string> m_appliedName = std::nullopt;
    std::optional<std::int64_t> m_nativeCode = std::nullopt;
};

enum class AffinityReadbackStatus
{
    Known,
    Unknown,
    Unavailable
};

class ThreadAffinityResult
{
public:
    ThreadAffinityResult(
        ThreadOpErrc setError,
        std::vector<CpuTarget> requested,
        AffinityReadbackStatus readbackStatus,
        std::vector<CpuTarget> effective,
        std::optional<std::int64_t> nativeCode = std::nullopt) noexcept
        : m_setError(setError)
        , m_requested(std::move(requested))
        , m_readbackStatus(readbackStatus)
        , m_effective(std::move(effective))
        , m_nativeCode(nativeCode)
    {
    }

    [[nodiscard]] bool setSucceeded() const noexcept { return m_setError == ThreadOpErrc::Ok; }
    [[nodiscard]] ThreadOpErrc setError() const noexcept { return m_setError; }
    [[nodiscard]] std::span<const CpuTarget> requestedCpus() const & noexcept
    {
        return std::span<const CpuTarget>(m_requested.data(), m_requested.size());
    }
    std::span<const CpuTarget> requestedCpus() const && = delete;

    [[nodiscard]] AffinityReadbackStatus readbackStatus() const noexcept
    {
        return m_readbackStatus;
    }
    [[nodiscard]] std::span<const CpuTarget> effectiveCpus() const & noexcept
    {
        return std::span<const CpuTarget>(m_effective.data(), m_effective.size());
    }
    std::span<const CpuTarget> effectiveCpus() const && = delete;

    [[nodiscard]] const std::optional<std::int64_t>& nativeCode() const noexcept
    {
        return m_nativeCode;
    }

private:
    ThreadOpErrc m_setError = ThreadOpErrc::OperationFailed;
    std::vector<CpuTarget> m_requested;
    AffinityReadbackStatus m_readbackStatus = AffinityReadbackStatus::Unknown;
    std::vector<CpuTarget> m_effective;
    std::optional<std::int64_t> m_nativeCode = std::nullopt;
};

// Explicit current-thread operations.
[[nodiscard]] ThreadNameResult set_current_thread_name(
    std::string_view name, ThreadNameOptions options = {}) noexcept;
[[nodiscard]] ThreadNameResult get_current_thread_name() noexcept;

[[nodiscard]] ThreadAffinityResult set_current_thread_affinity(
    std::span<const CpuTarget> cpus) noexcept;
[[nodiscard]] ThreadAffinityResult get_current_thread_affinity() noexcept;

// Explicit borrowed live std::thread / std::jthread operations.
// Rvalue targets are deleted; caller must keep the target joinable for the duration of the call.
[[nodiscard]] ThreadNameResult set_thread_name(
    std::thread& target, std::string_view name, ThreadNameOptions options = {}) noexcept;
ThreadNameResult set_thread_name(std::thread&&, std::string_view, ThreadNameOptions = {}) = delete;

[[nodiscard]] ThreadNameResult set_thread_name(
    std::jthread& target, std::string_view name, ThreadNameOptions options = {}) noexcept;
ThreadNameResult set_thread_name(std::jthread&&, std::string_view, ThreadNameOptions = {}) = delete;

[[nodiscard]] ThreadNameResult get_thread_name(std::thread& target) noexcept;
ThreadNameResult get_thread_name(std::thread&&) = delete;

[[nodiscard]] ThreadNameResult get_thread_name(std::jthread& target) noexcept;
ThreadNameResult get_thread_name(std::jthread&&) = delete;

[[nodiscard]] ThreadAffinityResult set_thread_affinity(
    std::thread& target, std::span<const CpuTarget> cpus) noexcept;
ThreadAffinityResult set_thread_affinity(std::thread&&, std::span<const CpuTarget>) = delete;

[[nodiscard]] ThreadAffinityResult set_thread_affinity(
    std::jthread& target, std::span<const CpuTarget> cpus) noexcept;
ThreadAffinityResult set_thread_affinity(std::jthread&&, std::span<const CpuTarget>) = delete;

[[nodiscard]] ThreadAffinityResult get_thread_affinity(std::thread& target) noexcept;
ThreadAffinityResult get_thread_affinity(std::thread&&) = delete;

[[nodiscard]] ThreadAffinityResult get_thread_affinity(std::jthread& target) noexcept;
ThreadAffinityResult get_thread_affinity(std::jthread&&) = delete;

} // namespace TianShu::Concurrency

#endif
