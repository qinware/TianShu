#include "memory_virtual_internal.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>

#include <cstdint>
#include <limits>
#include <new>
#include <vector>

namespace TianShu::Memory {

namespace detail {

enum class PageState : std::uint8_t
{
    Reserved = 0,
    Accessible = 1,
    Unknown = 2
};

struct VirtualRegionState
{
    void* base = nullptr;
    std::size_t reservedBytes = 0;
    std::size_t pageSize = 0;
    std::vector<PageState> pages;
    std::uint64_t nativeOpCount = 0;
    bool released = true;
    VirtualMemoryFaultPlan faults{};
};

void VirtualMemoryTestAccess::setFaultPlan(
    VirtualRegion& region, VirtualMemoryFaultPlan plan) noexcept
{
    if (region.m_state != nullptr) {
        region.m_state->faults = plan;
    }
}

void VirtualMemoryTestAccess::clearFaultPlan(VirtualRegion& region) noexcept
{
    if (region.m_state != nullptr) {
        region.m_state->faults = {};
    }
}

} // namespace detail

namespace {

std::size_t queryWinPageSize() noexcept
{
    SYSTEM_INFO si{};
    ::GetSystemInfo(&si);
    return si.dwPageSize > 0 ? static_cast<std::size_t>(si.dwPageSize) : 4096U;
}

bool appendCoalescedSegment(
    std::vector<PageSegment>& segments,
    std::size_t offset,
    std::size_t length,
    PageSegmentStatus status) noexcept
{
    if (length == 0) {
        return true;
    }
    if (!segments.empty()) {
        auto& back = segments.back();
        if (back.status == status && back.offset + back.length == offset) {
            back.length += length;
            return true;
        }
    }
    try {
        segments.push_back(PageSegment{offset, length, status});
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace

VirtualRegion::VirtualRegion(detail::VirtualRegionState* state) noexcept
    : m_state(state)
{
}

VirtualRegion::VirtualRegion(VirtualRegion&& other) noexcept
    : m_state(other.m_state)
{
    other.m_state = nullptr;
}

VirtualRegion::~VirtualRegion() noexcept
{
    if (m_state != nullptr) {
        (void)release();
        delete m_state;
        m_state = nullptr;
    }
}

std::size_t VirtualRegion::pageGranularity() noexcept
{
    return queryWinPageSize();
}

bool VirtualRegion::supportsSeparateReserveAndCommit() noexcept
{
    return true;
}

std::expected<VirtualRegion, VirtualMemoryError> VirtualRegion::reserve(
    std::size_t requestedBytes) noexcept
{
    const std::size_t pageSize = queryWinPageSize();
    if (pageSize == 0) {
        return std::unexpected(VirtualMemoryError{VirtualMemoryErrc::Unsupported, std::nullopt});
    }

    auto* state = new (std::nothrow) detail::VirtualRegionState{};
    if (state == nullptr) {
        return std::unexpected(
            VirtualMemoryError{VirtualMemoryErrc::OutOfMemory, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }
    state->pageSize = pageSize;

    // Zero-length reserve: valid empty region with zero native allocations or releases.
    if (requestedBytes == 0) {
        state->reservedBytes = 0;
        state->released = true;
        return VirtualRegion(state);
    }

    // Overflow check before rounding up to page multiple.
    if (requestedBytes > std::numeric_limits<std::size_t>::max() - (pageSize - 1)) {
        delete state;
        return std::unexpected(VirtualMemoryError{VirtualMemoryErrc::Overflow, std::nullopt});
    }

    const std::size_t alignedBytes = ((requestedBytes + pageSize - 1) / pageSize) * pageSize;
    const std::size_t pageCount = alignedBytes / pageSize;

    if (pageCount > (std::size_t{1} << 30U)) {
        delete state;
        return std::unexpected(
            VirtualMemoryError{VirtualMemoryErrc::OutOfMemory, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }

    try {
        state->pages.assign(pageCount, detail::PageState::Reserved);
    } catch (...) {
        delete state;
        return std::unexpected(
            VirtualMemoryError{VirtualMemoryErrc::OutOfMemory, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }

    void* ptr = ::VirtualAlloc(nullptr, alignedBytes, MEM_RESERVE, PAGE_NOACCESS);
    if (ptr == nullptr) {
        const DWORD err = ::GetLastError();
        delete state;
        const auto code = (err == ERROR_NOT_ENOUGH_MEMORY || err == ERROR_OUTOFMEMORY ||
                           err == ERROR_COMMITMENT_LIMIT)
                              ? VirtualMemoryErrc::OutOfMemory
                              : VirtualMemoryErrc::OperationFailed;
        return std::unexpected(VirtualMemoryError{code, static_cast<std::int64_t>(err)});
    }

    state->base = ptr;
    state->reservedBytes = alignedBytes;
    state->released = false;
    state->nativeOpCount = 1;
    return VirtualRegion(state);
}

bool VirtualRegion::isEmpty() const noexcept
{
    return m_state == nullptr || m_state->reservedBytes == 0 || m_state->released;
}

std::size_t VirtualRegion::reservedBytes() const noexcept
{
    return (m_state != nullptr && !m_state->released) ? m_state->reservedBytes : 0;
}

PageAccessResult VirtualRegion::enableAccess(std::size_t offset, std::size_t length) noexcept
{
    if (m_state == nullptr || m_state->released) {
        return PageAccessResult({}, VirtualMemoryError{VirtualMemoryErrc::Closed, std::nullopt});
    }
    if (length == 0) {
        if (offset > m_state->reservedBytes) {
            return PageAccessResult(
                {}, VirtualMemoryError{VirtualMemoryErrc::InvalidRange, std::nullopt});
        }
        if ((offset % m_state->pageSize) != 0) {
            return PageAccessResult(
                {}, VirtualMemoryError{VirtualMemoryErrc::NotPageAligned, std::nullopt});
        }
        return PageAccessResult({}, std::nullopt);
    }
    if (offset > m_state->reservedBytes || length > m_state->reservedBytes - offset) {
        return PageAccessResult(
            {}, VirtualMemoryError{VirtualMemoryErrc::InvalidRange, std::nullopt});
    }
    if ((offset % m_state->pageSize) != 0 || (length % m_state->pageSize) != 0) {
        return PageAccessResult(
            {}, VirtualMemoryError{VirtualMemoryErrc::NotPageAligned, std::nullopt});
    }

    const std::size_t firstPage = offset / m_state->pageSize;
    const std::size_t pageCount = length / m_state->pageSize;

    // Pre-allocate worst-case segment records BEFORE touching any page!
    std::vector<PageSegment> segments;
    if (m_state->faults.failRecordPrealloc) {
        return PageAccessResult(
            {}, VirtualMemoryError{VirtualMemoryErrc::RecordCapacityExceeded, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }
    try {
        segments.reserve(pageCount);
    } catch (...) {
        return PageAccessResult(
            {}, VirtualMemoryError{VirtualMemoryErrc::RecordCapacityExceeded, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }

    std::optional<VirtualMemoryError> opError = std::nullopt;
    auto* baseBytes = static_cast<std::byte*>(m_state->base);

    for (std::size_t i = 0; i < pageCount; ++i) {
        const std::size_t pageIndex = firstPage + i;
        const std::size_t pageOffset = pageIndex * m_state->pageSize;

        if (opError.has_value()) {
            appendCoalescedSegment(segments, pageOffset, m_state->pageSize, PageSegmentStatus::Unchanged);
            continue;
        }

        if (m_state->faults.failEnableAtPageOffset.has_value() &&
            *m_state->faults.failEnableAtPageOffset == (i * m_state->pageSize)) {
            m_state->pages[pageIndex] = detail::PageState::Unknown;
            ++m_state->nativeOpCount;
            appendCoalescedSegment(segments, pageOffset, m_state->pageSize, PageSegmentStatus::Unknown);
            opError = VirtualMemoryError{
                VirtualMemoryErrc::OutOfMemory, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)};
            continue;
        }

        if (m_state->pages[pageIndex] == detail::PageState::Accessible) {
            appendCoalescedSegment(segments, pageOffset, m_state->pageSize, PageSegmentStatus::Unchanged);
            continue;
        }

        ++m_state->nativeOpCount;
        if (::VirtualAlloc(baseBytes + pageOffset, m_state->pageSize, MEM_COMMIT, PAGE_READWRITE) == nullptr) {
            const DWORD err = ::GetLastError();
            m_state->pages[pageIndex] = detail::PageState::Unknown;
            appendCoalescedSegment(segments, pageOffset, m_state->pageSize, PageSegmentStatus::Unknown);
            const auto code = (err == ERROR_ACCESS_DENIED)
                                  ? VirtualMemoryErrc::PermissionDenied
                                  : ((err == ERROR_NOT_ENOUGH_MEMORY || err == ERROR_COMMITMENT_LIMIT)
                                         ? VirtualMemoryErrc::OutOfMemory
                                         : VirtualMemoryErrc::OperationFailed);
            opError = VirtualMemoryError{code, static_cast<std::int64_t>(err)};
            continue;
        }

        m_state->pages[pageIndex] = detail::PageState::Accessible;
        appendCoalescedSegment(segments, pageOffset, m_state->pageSize, PageSegmentStatus::Changed);
    }

    return PageAccessResult(std::move(segments), opError);
}

PageAccessResult VirtualRegion::revokeAccess(std::size_t offset, std::size_t length) noexcept
{
    if (m_state == nullptr || m_state->released) {
        return PageAccessResult({}, VirtualMemoryError{VirtualMemoryErrc::Closed, std::nullopt});
    }
    if (length == 0) {
        if (offset > m_state->reservedBytes) {
            return PageAccessResult(
                {}, VirtualMemoryError{VirtualMemoryErrc::InvalidRange, std::nullopt});
        }
        if ((offset % m_state->pageSize) != 0) {
            return PageAccessResult(
                {}, VirtualMemoryError{VirtualMemoryErrc::NotPageAligned, std::nullopt});
        }
        return PageAccessResult({}, std::nullopt);
    }
    if (offset > m_state->reservedBytes || length > m_state->reservedBytes - offset) {
        return PageAccessResult(
            {}, VirtualMemoryError{VirtualMemoryErrc::InvalidRange, std::nullopt});
    }
    if ((offset % m_state->pageSize) != 0 || (length % m_state->pageSize) != 0) {
        return PageAccessResult(
            {}, VirtualMemoryError{VirtualMemoryErrc::NotPageAligned, std::nullopt});
    }

    const std::size_t firstPage = offset / m_state->pageSize;
    const std::size_t pageCount = length / m_state->pageSize;

    std::vector<PageSegment> segments;
    if (m_state->faults.failRecordPrealloc) {
        return PageAccessResult(
            {}, VirtualMemoryError{VirtualMemoryErrc::RecordCapacityExceeded, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }
    try {
        segments.reserve(pageCount);
    } catch (...) {
        return PageAccessResult(
            {}, VirtualMemoryError{VirtualMemoryErrc::RecordCapacityExceeded, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }

    std::optional<VirtualMemoryError> opError = std::nullopt;
    auto* baseBytes = static_cast<std::byte*>(m_state->base);

    for (std::size_t i = 0; i < pageCount; ++i) {
        const std::size_t pageIndex = firstPage + i;
        const std::size_t pageOffset = pageIndex * m_state->pageSize;

        if (opError.has_value()) {
            appendCoalescedSegment(segments, pageOffset, m_state->pageSize, PageSegmentStatus::Unchanged);
            continue;
        }

        if (m_state->faults.failRevokeAtPageOffset.has_value() &&
            *m_state->faults.failRevokeAtPageOffset == (i * m_state->pageSize)) {
            m_state->pages[pageIndex] = detail::PageState::Unknown;
            ++m_state->nativeOpCount;
            appendCoalescedSegment(segments, pageOffset, m_state->pageSize, PageSegmentStatus::Unknown);
            opError = VirtualMemoryError{
                VirtualMemoryErrc::OperationFailed, static_cast<std::int64_t>(ERROR_IO_DEVICE)};
            continue;
        }

        if (m_state->pages[pageIndex] == detail::PageState::Reserved) {
            appendCoalescedSegment(segments, pageOffset, m_state->pageSize, PageSegmentStatus::Unchanged);
            continue;
        }

        ++m_state->nativeOpCount;
        // MEM_DECOMMIT returns pages to MEM_RESERVE state without releasing the reserved address range!
        if (!::VirtualFree(baseBytes + pageOffset, m_state->pageSize, MEM_DECOMMIT)) {
            const DWORD err = ::GetLastError();
            m_state->pages[pageIndex] = detail::PageState::Unknown;
            appendCoalescedSegment(segments, pageOffset, m_state->pageSize, PageSegmentStatus::Unknown);
            opError = VirtualMemoryError{
                VirtualMemoryErrc::OperationFailed, static_cast<std::int64_t>(err)};
            continue;
        }

        m_state->pages[pageIndex] = detail::PageState::Reserved;
        appendCoalescedSegment(segments, pageOffset, m_state->pageSize, PageSegmentStatus::Changed);
    }

    return PageAccessResult(std::move(segments), opError);
}

std::expected<std::span<std::byte>, VirtualMemoryError> VirtualRegion::accessibleView(
    std::size_t offset, std::size_t length) & noexcept
{
    if (m_state == nullptr || m_state->released) {
        return std::unexpected(VirtualMemoryError{VirtualMemoryErrc::Closed, std::nullopt});
    }
    if (offset > m_state->reservedBytes || length > m_state->reservedBytes - offset) {
        return std::unexpected(VirtualMemoryError{VirtualMemoryErrc::InvalidRange, std::nullopt});
    }
    if (length == 0) {
        return std::span<std::byte>{};
    }

    const std::size_t firstPage = offset / m_state->pageSize;
    const std::size_t lastPage = (offset + length - 1) / m_state->pageSize;
    for (std::size_t p = firstPage; p <= lastPage; ++p) {
        if (m_state->pages[p] == detail::PageState::Unknown) {
            return std::unexpected(
                VirtualMemoryError{VirtualMemoryErrc::UnknownPageState, std::nullopt});
        }
        if (m_state->pages[p] != detail::PageState::Accessible) {
            return std::unexpected(
                VirtualMemoryError{VirtualMemoryErrc::PermissionDenied, std::nullopt});
        }
    }

    auto* baseBytes = static_cast<std::byte*>(m_state->base);
    return std::span<std::byte>(baseBytes + offset, length);
}

VirtualReleaseResult VirtualRegion::release() noexcept
{
    if (m_state == nullptr || m_state->released) {
        return VirtualReleaseResult{VirtualReleaseDisposition::Consumed, std::nullopt};
    }

    if (m_state->faults.failReleaseOnce) {
        m_state->faults.failReleaseOnce = false;
        ++m_state->nativeOpCount;
        return VirtualReleaseResult{
            VirtualReleaseDisposition::StillOwned,
            VirtualMemoryError{
                VirtualMemoryErrc::OperationFailed, static_cast<std::int64_t>(ERROR_INVALID_PARAMETER)}};
    }

    ++m_state->nativeOpCount;
    // Windows MEM_RELEASE requires dwSize == 0 to release the entire original reservation.
    if (!::VirtualFree(m_state->base, 0, MEM_RELEASE)) {
        const DWORD err = ::GetLastError();
        return VirtualReleaseResult{
            VirtualReleaseDisposition::StillOwned,
            VirtualMemoryError{VirtualMemoryErrc::OperationFailed, static_cast<std::int64_t>(err)}};
    }

    m_state->base = nullptr;
    m_state->reservedBytes = 0;
    m_state->pages.clear();
    m_state->released = true;
    return VirtualReleaseResult{VirtualReleaseDisposition::Consumed, std::nullopt};
}

VirtualRegionStats VirtualRegion::stats() const noexcept
{
    VirtualRegionStats s{};
    if (m_state == nullptr) {
        s.pageGranularity = queryWinPageSize();
        return s;
    }

    s.pageGranularity = m_state->pageSize;
    s.nativeOpCount = m_state->nativeOpCount;
    if (m_state->released || m_state->reservedBytes == 0) {
        return s;
    }

    s.reservedBytes = m_state->reservedBytes;
    for (const auto p : m_state->pages) {
        if (p == detail::PageState::Accessible) {
            s.accessibleBytes += m_state->pageSize;
        } else if (p == detail::PageState::Unknown) {
            s.unknownBytes += m_state->pageSize;
        }
    }

    // Query real residency via K32QueryWorkingSetEx.
    try {
        std::vector<PSAPI_WORKING_SET_EX_INFORMATION> info(m_state->pages.size());
        auto* baseBytes = static_cast<std::byte*>(m_state->base);
        for (std::size_t i = 0; i < info.size(); ++i) {
            info[i].VirtualAddress = baseBytes + i * m_state->pageSize;
            info[i].VirtualAttributes.Flags = 0;
        }
        const DWORD cb = static_cast<DWORD>(info.size() * sizeof(PSAPI_WORKING_SET_EX_INFORMATION));
        if (::K32QueryWorkingSetEx(::GetCurrentProcess(), info.data(), cb)) {
            std::size_t resident = 0;
            for (const auto& entry : info) {
                if (entry.VirtualAttributes.Valid != 0U) {
                    resident += m_state->pageSize;
                }
            }
            s.residentBytes = resident;
        }
    } catch (...) {
        s.residentBytes = std::nullopt;
    }

    return s;
}

} // namespace TianShu::Memory
