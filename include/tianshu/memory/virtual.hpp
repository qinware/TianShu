#ifndef TIANSHU_MEMORY_VIRTUAL_HPP
#define TIANSHU_MEMORY_VIRTUAL_HPP

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <vector>

namespace TianShu::Memory {

namespace detail {
struct VirtualRegionState;
struct VirtualMemoryTestAccess;
} // namespace detail

enum class VirtualMemoryErrc
{
    InvalidRange,
    NotPageAligned,
    Overflow,
    OutOfMemory,
    PermissionDenied,
    Unsupported,
    RecordCapacityExceeded,
    UnknownPageState,
    OperationFailed,
    Closed
};

struct VirtualMemoryError
{
    VirtualMemoryErrc code;
    std::optional<std::int64_t> nativeCode = std::nullopt;
};

enum class PageSegmentStatus
{
    Changed,
    Unchanged,
    Unknown
};

struct PageSegment
{
    std::size_t offset = 0;
    std::size_t length = 0;
    PageSegmentStatus status = PageSegmentStatus::Unchanged;

    [[nodiscard]] constexpr bool operator==(const PageSegment&) const noexcept = default;
};

enum class VirtualReleaseDisposition
{
    Consumed,
    StillOwned,
    DispositionUncertain
};

struct VirtualReleaseResult
{
    VirtualReleaseDisposition disposition = VirtualReleaseDisposition::Consumed;
    std::optional<VirtualMemoryError> error = std::nullopt;

    [[nodiscard]] constexpr bool ok() const noexcept { return !error.has_value(); }
};

// Describes page access state changes by non-overlapping ascending byte-offset segments.
class PageAccessResult
{
public:
    PageAccessResult(
        std::vector<PageSegment> segments,
        std::optional<VirtualMemoryError> error = std::nullopt) noexcept
        : m_segments(std::move(segments))
        , m_error(error)
    {
    }

    [[nodiscard]] bool ok() const noexcept { return !m_error.has_value(); }
    [[nodiscard]] const std::optional<VirtualMemoryError>& error() const noexcept
    {
        return m_error;
    }
    [[nodiscard]] std::span<const PageSegment> segments() const & noexcept
    {
        return std::span<const PageSegment>(m_segments.data(), m_segments.size());
    }
    std::span<const PageSegment> segments() const && = delete;

    [[nodiscard]] bool hasUnknownSegments() const noexcept
    {
        for (const auto& s : m_segments) {
            if (s.status == PageSegmentStatus::Unknown) {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] std::size_t changedBytes() const noexcept
    {
        std::size_t sum = 0;
        for (const auto& s : m_segments) {
            if (s.status == PageSegmentStatus::Changed) {
                sum += s.length;
            }
        }
        return sum;
    }

    [[nodiscard]] std::size_t unchangedBytes() const noexcept
    {
        std::size_t sum = 0;
        for (const auto& s : m_segments) {
            if (s.status == PageSegmentStatus::Unchanged) {
                sum += s.length;
            }
        }
        return sum;
    }

    [[nodiscard]] std::size_t unknownBytes() const noexcept
    {
        std::size_t sum = 0;
        for (const auto& s : m_segments) {
            if (s.status == PageSegmentStatus::Unknown) {
                sum += s.length;
            }
        }
        return sum;
    }

private:
    std::vector<PageSegment> m_segments;
    std::optional<VirtualMemoryError> m_error = std::nullopt;
};

struct VirtualRegionStats
{
    std::size_t pageGranularity = 0;
    std::size_t reservedBytes = 0;
    std::size_t accessibleBytes = 0;
    std::size_t unknownBytes = 0;
    std::uint64_t nativeOpCount = 0;
    std::optional<std::size_t> residentBytes = std::nullopt;
};

class VirtualRegion
{
public:
    VirtualRegion(const VirtualRegion&) = delete;
    VirtualRegion& operator=(const VirtualRegion&) = delete;
    VirtualRegion(VirtualRegion&& other) noexcept;
    VirtualRegion& operator=(VirtualRegion&&) = delete;
    ~VirtualRegion() noexcept;

    [[nodiscard]] static std::size_t pageGranularity() noexcept;
    [[nodiscard]] static bool supportsSeparateReserveAndCommit() noexcept;

    // Zero-length reserve returns an empty region with zero native allocations/releases.
    [[nodiscard]] static std::expected<VirtualRegion, VirtualMemoryError> reserve(
        std::size_t requestedBytes) noexcept;

    [[nodiscard]] bool isEmpty() const noexcept;
    [[nodiscard]] std::size_t reservedBytes() const noexcept;

    // Pre-allocates worst-case segment records BEFORE touching any page.
    // Re-enabled pages must be re-initialized by the caller before reading.
    [[nodiscard]] PageAccessResult enableAccess(std::size_t offset, std::size_t length) noexcept;

    // Revoking access does NOT consume the reserved VirtualRegion ownership.
    [[nodiscard]] PageAccessResult revokeAccess(std::size_t offset, std::size_t length) noexcept;

    // Exposes writable byte view ONLY when every page in [offset, offset+length) is confirmed accessible.
    // Refuses Reserved or Unknown pages and refuses rvalue calls.
    [[nodiscard]] std::expected<std::span<std::byte>, VirtualMemoryError> accessibleView(
        std::size_t offset, std::size_t length) & noexcept;
    std::expected<std::span<std::byte>, VirtualMemoryError> accessibleView(
        std::size_t, std::size_t) && = delete;
    std::expected<std::span<std::byte>, VirtualMemoryError> accessibleView(
        std::size_t, std::size_t) const && = delete;

    // Releases the original reserved region using original base/length; idempotent after Consumed.
    [[nodiscard]] VirtualReleaseResult release() noexcept;

    [[nodiscard]] VirtualRegionStats stats() const noexcept;

private:
    friend struct detail::VirtualMemoryTestAccess;
    explicit VirtualRegion(detail::VirtualRegionState* state) noexcept;

    detail::VirtualRegionState* m_state = nullptr;
};

} // namespace TianShu::Memory

#endif
