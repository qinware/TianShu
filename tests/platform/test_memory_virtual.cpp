#include <tianshu/memory/virtual.hpp>
#include "memory_virtual_internal.hpp"
#include "test_assert.hpp"

#include <cstring>
#include <limits>
#include <type_traits>

namespace {

using namespace TianShu::Memory;

template <class R>
concept CanAccessibleView = requires(R&& r) { std::forward<R>(r).accessibleView(0, 1); };
static_assert(CanAccessibleView<VirtualRegion&>);
static_assert(!CanAccessibleView<VirtualRegion&&>);
static_assert(!CanAccessibleView<const VirtualRegion&&>);

void testZeroAndOverflowBoundaries(TianShu::TestSupport::TestCounter& t)
{
    const std::size_t ps = VirtualRegion::pageGranularity();
    TS_REQUIRE(t, ps >= 4096 && (ps & (ps - 1)) == 0);
    TS_REQUIRE(t, VirtualRegion::supportsSeparateReserveAndCommit());

    // Zero-length reserve: valid empty region with zero native operations.
    auto empty = VirtualRegion::reserve(0);
    TS_REQUIRE(t, empty.has_value());
    TS_REQUIRE(t, empty->isEmpty());
    TS_REQUIRE(t, empty->reservedBytes() == 0);
    TS_REQUIRE(t, empty->stats().nativeOpCount == 0);
    const auto emptyRel = empty->release();
    TS_REQUIRE(t, emptyRel.ok());
    TS_REQUIRE(t, emptyRel.disposition == VirtualReleaseDisposition::Consumed);
    TS_REQUIRE(t, empty->stats().nativeOpCount == 0);

    // Overflow before page rounding must be rejected cleanly.
    auto ov = VirtualRegion::reserve(std::numeric_limits<std::size_t>::max());
    TS_REQUIRE(t, !ov.has_value());
    TS_REQUIRE(t, ov.error().code == VirtualMemoryErrc::Overflow);

    // Absurd huge request rejected without crash.
    auto huge = VirtualRegion::reserve(std::numeric_limits<std::size_t>::max() / 2);
    TS_REQUIRE(t, !huge.has_value());
    TS_REQUIRE(t, huge.error().code == VirtualMemoryErrc::OutOfMemory);

    // Page boundary +/- 1 byte rounding: ps - 1 -> 1 page; ps + 1 -> 2 pages.
    auto r1 = VirtualRegion::reserve(ps - 1);
    TS_REQUIRE(t, r1.has_value() && r1->reservedBytes() == ps);
    auto r2 = VirtualRegion::reserve(ps + 1);
    TS_REQUIRE(t, r2.has_value() && r2->reservedBytes() == 2 * ps);
}

void testEnableRevokeAndViewLifecycle(TianShu::TestSupport::TestCounter& t)
{
    const std::size_t ps = VirtualRegion::pageGranularity();
    auto reg = VirtualRegion::reserve(4 * ps);
    TS_REQUIRE(t, reg.has_value());
    TS_REQUIRE(t, reg->reservedBytes() == 4 * ps);

    // Reserved pages cannot be viewed yet.
    auto denied = reg->accessibleView(0, ps);
    TS_REQUIRE(t, !denied.has_value());
    TS_REQUIRE(t, denied.error().code == VirtualMemoryErrc::PermissionDenied);

    // Unaligned enable rejected without mutating state.
    const auto unaligned = reg->enableAccess(1, ps);
    TS_REQUIRE(t, !unaligned.ok());
    TS_REQUIRE(t, unaligned.error()->code == VirtualMemoryErrc::NotPageAligned);

    // Enable middle two pages [ps, 3*ps).
    const auto en = reg->enableAccess(ps, 2 * ps);
    TS_REQUIRE(t, en.ok());
    TS_REQUIRE(t, en.changedBytes() == 2 * ps);
    TS_REQUIRE(t, en.segments().size() == 1);
    TS_REQUIRE(t, en.segments()[0] == (PageSegment{ps, 2 * ps, PageSegmentStatus::Changed}));

    auto view = reg->accessibleView(ps, 2 * ps);
    TS_REQUIRE(t, view.has_value());
    TS_REQUIRE(t, view->size() == 2 * ps);
    std::memset(view->data(), 0x5A, view->size());
    TS_REQUIRE(t, (*view)[0] == std::byte{0x5A});
    TS_REQUIRE(t, (*view)[2 * ps - 1] == std::byte{0x5A});

    // Stats report reserved, accessible, and native ops.
    const auto st = reg->stats();
    TS_REQUIRE(t, st.reservedBytes == 4 * ps);
    TS_REQUIRE(t, st.accessibleBytes == 2 * ps);
    TS_REQUIRE(t, st.unknownBytes == 0);
    if (st.residentBytes.has_value()) {
        TS_REQUIRE(t, *st.residentBytes >= 2 * ps);
    }

    // Revoke page 1 [ps, 2*ps); region remains reserved (not consumed)!
    const auto rev = reg->revokeAccess(ps, ps);
    TS_REQUIRE(t, rev.ok());
    TS_REQUIRE(t, rev.changedBytes() == ps);
    TS_REQUIRE(t, reg->reservedBytes() == 4 * ps);
    TS_REQUIRE(t, reg->stats().accessibleBytes == ps);

    // Page 1 denied, page 2 still accessible!
    TS_REQUIRE(t, !reg->accessibleView(ps, ps).has_value());
    auto p2 = reg->accessibleView(2 * ps, ps);
    TS_REQUIRE(t, p2.has_value() && (*p2)[0] == std::byte{0x5A});

    // Re-enable page 1 and re-initialize before reading.
    const auto reEn = reg->enableAccess(ps, ps);
    TS_REQUIRE(t, reEn.ok() && reEn.changedBytes() == ps);
    auto p1 = reg->accessibleView(ps, ps);
    TS_REQUIRE(t, p1.has_value());
    std::memset(p1->data(), 0xA5, p1->size());
    TS_REQUIRE(t, (*p1)[0] == std::byte{0xA5});

    // Idempotent release: first release consumes, second is a no-op with zero extra native ops.
    const auto rel1 = reg->release();
    TS_REQUIRE(t, rel1.ok() && rel1.disposition == VirtualReleaseDisposition::Consumed);
    const std::uint64_t opsAfterFirstRelease = reg->stats().nativeOpCount;
    const auto rel2 = reg->release();
    TS_REQUIRE(t, rel2.ok() && rel2.disposition == VirtualReleaseDisposition::Consumed);
    TS_REQUIRE(t, reg->stats().nativeOpCount == opsAfterFirstRelease);
}

void testPartialSegmentFailureAndRecordPrealloc(TianShu::TestSupport::TestCounter& t)
{
    const std::size_t ps = VirtualRegion::pageGranularity();
    auto reg = VirtualRegion::reserve(4 * ps);
    TS_REQUIRE(t, reg.has_value());

    // M09: Record capacity failure refuses BEFORE touching any page!
    const std::uint64_t opsBefore = reg->stats().nativeOpCount;
    detail::VirtualMemoryTestAccess::setFaultPlan(*reg, {.failRecordPrealloc = true});
    const auto capFail = reg->enableAccess(0, 4 * ps);
    TS_REQUIRE(t, !capFail.ok());
    TS_REQUIRE(t, capFail.error()->code == VirtualMemoryErrc::RecordCapacityExceeded);
    TS_REQUIRE(t, reg->stats().nativeOpCount == opsBefore);
    TS_REQUIRE(t, reg->stats().accessibleBytes == 0);
    detail::VirtualMemoryTestAccess::clearFaultPlan(*reg);

    // PAL05 & X10: Second-segment enable failure produces exact Changed + Unknown + Unchanged!
    detail::VirtualMemoryTestAccess::setFaultPlan(*reg, {.failEnableAtPageOffset = ps});
    const auto partial = reg->enableAccess(0, 4 * ps);
    TS_REQUIRE(t, !partial.ok());
    TS_REQUIRE(t, partial.hasUnknownSegments());
    TS_REQUIRE(t, partial.changedBytes() == ps);
    TS_REQUIRE(t, partial.unknownBytes() == ps);
    TS_REQUIRE(t, partial.unchangedBytes() == 2 * ps);
    const auto segs = partial.segments();
    TS_REQUIRE(t, segs.size() == 3);
    TS_REQUIRE(t, segs[0] == (PageSegment{0, ps, PageSegmentStatus::Changed}));
    TS_REQUIRE(t, segs[1] == (PageSegment{ps, ps, PageSegmentStatus::Unknown}));
    TS_REQUIRE(t, segs[2] == (PageSegment{2 * ps, 2 * ps, PageSegmentStatus::Unchanged}));

    // Unknown segment MUST refuse dereferenceable view and NOT be counted as released!
    auto viewUnknown = reg->accessibleView(ps, ps);
    TS_REQUIRE(t, !viewUnknown.has_value());
    TS_REQUIRE(t, viewUnknown.error().code == VirtualMemoryErrc::UnknownPageState);
    TS_REQUIRE(t, reg->reservedBytes() == 4 * ps);
    TS_REQUIRE(t, reg->stats().accessibleBytes == ps);
    TS_REQUIRE(t, reg->stats().unknownBytes == ps);

    // PAL09: Partial revoke failure leaves unknown page inaccessible until explicitly re-enabled.
    detail::VirtualMemoryTestAccess::clearFaultPlan(*reg);
    TS_REQUIRE(t, reg->enableAccess(ps, ps).ok()); // Explicitly re-enable unknown page
    detail::VirtualMemoryTestAccess::setFaultPlan(*reg, {.failRevokeAtPageOffset = ps});
    const auto revPartial = reg->revokeAccess(0, 2 * ps);
    TS_REQUIRE(t, !revPartial.ok());
    TS_REQUIRE(t, revPartial.changedBytes() == ps);
    TS_REQUIRE(t, revPartial.unknownBytes() == ps);
    TS_REQUIRE(t, reg->accessibleView(ps, ps).error().code == VirtualMemoryErrc::UnknownPageState);

    // Explicit re-enable recovers page 1 and requires caller initialization.
    detail::VirtualMemoryTestAccess::clearFaultPlan(*reg);
    TS_REQUIRE(t, reg->enableAccess(ps, ps).ok());
    auto recovered = reg->accessibleView(ps, ps);
    TS_REQUIRE(t, recovered.has_value());
    std::memset(recovered->data(), 0x33, recovered->size());

    // Release failure reports StillOwned so retry succeeds cleanly.
    detail::VirtualMemoryTestAccess::setFaultPlan(*reg, {.failReleaseOnce = true});
    const auto relFail = reg->release();
    TS_REQUIRE(t, !relFail.ok());
    TS_REQUIRE(t, relFail.disposition == VirtualReleaseDisposition::StillOwned);
    TS_REQUIRE(t, reg->reservedBytes() == 4 * ps);

    const auto relOk = reg->release();
    TS_REQUIRE(t, relOk.ok() && relOk.disposition == VirtualReleaseDisposition::Consumed);
}

} // namespace

int main()
{
    TianShu::TestSupport::TestCounter t;
    testZeroAndOverflowBoundaries(t);
    testEnableRevokeAndViewLifecycle(t);
    testPartialSegmentFailureAndRecordPrealloc(t);
    return t.finish("C25.Memory.Virtual");
}
