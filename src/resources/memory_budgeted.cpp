#include <tianshu/memory/budgeted.hpp>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <limits>

namespace TianShu::Memory::detail {

std::expected<std::size_t, AllocationError> computeAlignedLayout(
    std::size_t payloadBytes,
    std::size_t payloadAlign,
    std::size_t headerSize,
    std::size_t headerAlign,
    std::size_t& outOffset,
    std::size_t& outRawAlign) noexcept
{
    if (payloadAlign == 0 || !std::has_single_bit(payloadAlign)) {
        return std::unexpected(AllocationError{
            AllocationStage::ParameterCheck, AllocationErrc::InvalidAlignment});
    }
    const std::size_t rawAlign = std::max(payloadAlign, headerAlign);
    // Checked align-up of headerSize to rawAlign without overflowing std::size_t.
    const std::size_t rem = headerSize % rawAlign;
    const std::size_t pad = rem == 0 ? 0 : (rawAlign - rem);
    if (pad > std::numeric_limits<std::size_t>::max() - headerSize) {
        return std::unexpected(AllocationError{
            AllocationStage::ParameterCheck, AllocationErrc::SizeOverflow});
    }
    const std::size_t offset = headerSize + pad;
    // Zero-byte PMR requests still request at least 1 payload byte at upstream.
    const std::size_t effectivePayload = payloadBytes == 0 ? 1 : payloadBytes;
    if (effectivePayload > std::numeric_limits<std::size_t>::max() - offset) {
        return std::unexpected(AllocationError{
            AllocationStage::ParameterCheck, AllocationErrc::SizeOverflow});
    }
    outOffset = offset;
    outRawAlign = rawAlign;
    return offset + effectivePayload;
}

} // namespace TianShu::Memory::detail
