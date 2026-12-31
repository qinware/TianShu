#include "file_mapping_internal.hpp"
#include "../files/files_internal.hpp"

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace TianShu::IO {
namespace {

MappingErrc mapErrno(int err) noexcept
{
    switch (err) {
    case EACCES:
    case EPERM:
        return MappingErrc::PermissionDenied;
    case ENOMEM:
        return MappingErrc::AllocationFailed;
    case ENODEV:
    case ENOSYS:
        return MappingErrc::Unsupported;
    case EINVAL:
    case EOVERFLOW:
        return MappingErrc::InvalidRange;
    default:
        return MappingErrc::SystemError;
    }
}

void releaseNativeMapping(
    void* rawBase, std::size_t rawSpan, int auxFd,
    std::atomic<int>& unmapCounter, int (*auxCloseHook)(int) noexcept) noexcept
{
    if (rawBase != nullptr && rawSpan > 0) {
        (void)::munmap(rawBase, rawSpan);
        unmapCounter.fetch_add(1, std::memory_order_relaxed);
    }
    if (auxFd >= 0) {
        // Even if aux close returns an error, rawBase is already cleared so unmap is never repeated.
        if (auxCloseHook != nullptr) {
            (void)auxCloseHook(auxFd);
        } else {
            (void)::close(auxFd);
        }
    }
}

} // namespace

namespace detail {

void MappingState::tryReleaseNativeLocked() noexcept
{
    if (!ownerReleased || activeSlices != 0) {
        return;
    }
    void* base = rawBase;
    const std::size_t span = rawSpan;
    const int fd = auxFd;
    auto* hook = auxCloseHook;
    rawBase = nullptr;
    rawSpan = 0;
    logicalData = nullptr;
    auxFd = -1;
    releaseNativeMapping(base, span, fd, unmapCount, hook);
}

MappingState::~MappingState() noexcept
{
    void* base = rawBase;
    const std::size_t span = rawSpan;
    const int fd = auxFd;
    auto* hook = auxCloseHook;
    rawBase = nullptr;
    rawSpan = 0;
    auxFd = -1;
    releaseNativeMapping(base, span, fd, unmapCount, hook);
}

void FileMappingInternalAccess::setAuxCloseHookForTest(
    FileMapping& mapping, int (*fn)(int) noexcept) noexcept
{
    if (!mapping.m_state) {
        return;
    }
    std::scoped_lock lock{mapping.m_state->mutex};
    mapping.m_state->auxCloseHook = fn;
}

int FileMappingInternalAccess::unmapCountForTest(const FileMapping& mapping) noexcept
{
    if (!mapping.m_state) {
        return 0;
    }
    return mapping.m_state->unmapCount.load(std::memory_order_relaxed);
}

std::shared_ptr<MappingState> FileMappingInternalAccess::stateForTest(
    const FileMapping& mapping) noexcept
{
    return mapping.m_state;
}

} // namespace detail

MappedSlice::MappedSlice(
    std::shared_ptr<detail::MappingState> state,
    const std::byte* data,
    std::size_t size,
    bool valid) noexcept
    : m_state(std::move(state))
    , m_data(data)
    , m_size(size)
    , m_valid(valid)
{
}

MappedSlice::MappedSlice(MappedSlice&& other) noexcept
    : m_state(std::move(other.m_state))
    , m_data(other.m_data)
    , m_size(other.m_size)
    , m_valid(other.m_valid)
{
    other.m_data = nullptr;
    other.m_size = 0;
    other.m_valid = false;
}

MappedSlice::~MappedSlice() noexcept
{
    if (m_state) {
        std::scoped_lock lock{m_state->mutex};
        if (m_state->activeSlices > 0) {
            --m_state->activeSlices;
        }
        m_state->tryReleaseNativeLocked();
    }
    m_data = nullptr;
    m_size = 0;
    m_valid = false;
}

FileMapping::FileMapping(std::shared_ptr<detail::MappingState> state) noexcept
    : m_state(std::move(state))
{
}

FileMapping::FileMapping(FileMapping&& other) noexcept
    : m_state(std::move(other.m_state))
{
}

FileMapping::~FileMapping() noexcept
{
    close();
}

std::size_t FileMapping::granularity() noexcept
{
    const long pageSize = ::sysconf(_SC_PAGESIZE);
    return pageSize > 0 ? static_cast<std::size_t>(pageSize) : 0;
}

std::expected<FileMapping, MappingError> FileMapping::mapReadOnly(
    const File& file,
    std::uint64_t offset,
    std::size_t length,
    FileMappingOptions options) noexcept
{
    if (length > std::numeric_limits<std::uint64_t>::max() - offset) {
        return std::unexpected(MappingError{MappingErrc::InvalidRange});
    }
    if (!file.isOpen()) {
        return std::unexpected(MappingError{MappingErrc::Closed});
    }

    const auto fileSize = file.size();
    if (!fileSize) {
        return std::unexpected(MappingError{
            fileSize.error().code == FileErrc::PermissionDenied
                ? MappingErrc::PermissionDenied
                : MappingErrc::SystemError,
            fileSize.error().nativeCode});
    }
    if (offset > *fileSize || length > *fileSize - offset) {
        return std::unexpected(MappingError{MappingErrc::InvalidRange});
    }

    // Legal empty interval does NOT create a native mmap or require stability guarantee.
    if (length == 0) {
        try {
            auto state = std::make_shared<detail::MappingState>();
            state->emptyMapping = true;
            state->logicalSize = 0;
            return FileMapping{std::move(state)};
        } catch (...) {
            return std::unexpected(MappingError{MappingErrc::AllocationFailed});
        }
    }

    // PAL03: refuse direct read-only memory view when range stability is not guaranteed.
    if (options.stability != MappingStability::ExternalRangeGuaranteed) {
        return std::unexpected(MappingError{MappingErrc::RangeNotGuaranteed});
    }

    const std::size_t g = granularity();
    if (g == 0) {
        return std::unexpected(MappingError{MappingErrc::Unsupported});
    }

    const std::uint64_t delta64 = offset % static_cast<std::uint64_t>(g);
    const std::uint64_t base64 = offset - delta64;
    if (base64 > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max())) {
        return std::unexpected(MappingError{MappingErrc::InvalidRange});
    }
    const auto delta = static_cast<std::size_t>(delta64);
    if (length > std::numeric_limits<std::size_t>::max() - delta) {
        return std::unexpected(MappingError{MappingErrc::InvalidRange});
    }
    const std::size_t span = delta + length;

    auto dupRes = detail::FileInternalAccess::dupNativeFd(file);
    if (!dupRes) {
        return std::unexpected(MappingError{
            dupRes.error().code == FileErrc::Closed ? MappingErrc::Closed : MappingErrc::SystemError,
            dupRes.error().nativeCode});
    }
    const int auxFd = *dupRes;

    // Prepare control state BEFORE mmap so allocation failure leaves zero leaked mappings.
    std::shared_ptr<detail::MappingState> state;
    try {
        state = std::make_shared<detail::MappingState>();
    } catch (...) {
        ::close(auxFd);
        return std::unexpected(MappingError{MappingErrc::AllocationFailed});
    }

    void* mapped = ::mmap(nullptr, span, PROT_READ, MAP_PRIVATE, auxFd, static_cast<off_t>(base64));
    if (mapped == MAP_FAILED) {
        const int err = errno;
        ::close(auxFd);
        return std::unexpected(MappingError{mapErrno(err), err});
    }

    state->rawBase = mapped;
    state->rawSpan = span;
    state->logicalData = static_cast<const std::byte*>(mapped) + delta;
    state->logicalSize = length;
    state->auxFd = auxFd;
    return FileMapping{std::move(state)};
}

bool FileMapping::isOpen() const noexcept
{
    if (!m_state) {
        return false;
    }
    std::scoped_lock lock{m_state->mutex};
    return !m_state->closed;
}

std::size_t FileMapping::size() const noexcept
{
    if (!m_state) {
        return 0;
    }
    std::scoped_lock lock{m_state->mutex};
    return m_state->closed ? 0 : m_state->logicalSize;
}

std::size_t FileMapping::mappedSpanBytes() const noexcept
{
    if (!m_state) {
        return 0;
    }
    std::scoped_lock lock{m_state->mutex};
    return m_state->rawSpan;
}

std::expected<MappedSlice, MappingError> FileMapping::slice(
    std::size_t offset, std::size_t length) const noexcept
{
    if (!m_state) {
        return std::unexpected(MappingError{MappingErrc::Closed});
    }
    std::scoped_lock lock{m_state->mutex};
    if (m_state->closed) {
        // PAL03: once closed, reject ALL new slice derivations including zero-length!
        return std::unexpected(MappingError{MappingErrc::Closed});
    }
    if (offset > m_state->logicalSize || length > m_state->logicalSize - offset) {
        return std::unexpected(MappingError{MappingErrc::InvalidRange});
    }
    ++m_state->activeSlices;
    const std::byte* ptr = m_state->logicalData != nullptr ? (m_state->logicalData + offset) : nullptr;
    return MappedSlice{m_state, ptr, length, true};
}

void FileMapping::close() noexcept
{
    if (!m_state) {
        return;
    }
    std::scoped_lock lock{m_state->mutex};
    if (!m_state->closed) {
        m_state->closed = true;
        m_state->ownerReleased = true;
        m_state->tryReleaseNativeLocked();
    }
}

} // namespace TianShu::IO
