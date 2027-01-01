#include <tianshu/system_info.hpp>
#include "system_info_internal.hpp"
#include "test_assert.hpp"

#include <type_traits>

namespace {

using namespace TianShu::System;

// Verify Snapshot is NOT an aggregate (cannot be aggregate-initialized or structured-bound).
static_assert(!std::is_aggregate_v<Snapshot>);
static_assert(!std::is_default_constructible_v<Snapshot>);
static_assert(!std::is_copy_assignable_v<Snapshot>);
static_assert(!std::is_move_assignable_v<Snapshot>);

// Verify availableCpus() refuses rvalue Snapshot borrows.
template <class T>
concept CanBorrowCpus = requires(T&& snap) { std::forward<T>(snap).availableCpus(); };

static_assert(CanBorrowCpus<const Snapshot&>);
static_assert(!CanBorrowCpus<Snapshot&&>);
static_assert(!CanBorrowCpus<const Snapshot&&>);

void testLiveHostSnapshot(TianShu::TestSupport::TestCounter& t)
{
    const Snapshot snap = Snapshot::query();

    // Real page & allocation granularity must be Known and powers of 2 >= 4096.
    TS_REQUIRE(t, snap.pageGranularity().isKnown());
    const std::size_t ps = *snap.pageGranularity().value();
    TS_REQUIRE(t, ps >= 4096 && (ps & (ps - 1)) == 0);
    TS_REQUIRE(t, snap.allocationGranularity().isKnown());
    const std::size_t ag = *snap.allocationGranularity().value();
#if defined(_WIN32)
    TS_REQUIRE(t, ag >= ps && (ag & (ag - 1)) == 0 && (ag % ps) == 0);
#else
    TS_REQUIRE(t, ag == ps);
#endif
    TS_REQUIRE(t, !snap.pageGranularity().context().scope().empty());
    TS_REQUIRE(t, snap.pageGranularity().context().sampleId() > 0);

    // Real OS affinity query must return >= 1 CPU with domain/group/id.
    const auto cpus = snap.availableCpus();
    TS_REQUIRE(t, cpus.isKnown());
    TS_REQUIRE(t, !cpus.value()->empty());
    for (const auto& cpu : *cpus.value()) {
        TS_REQUIRE(t, cpu.domain == 0);
#if !defined(_WIN32)
        TS_REQUIRE(t, cpu.group == 0);
#endif
    }

    // Real OS physical memory total should be known and > 0.
    TS_REQUIRE(t, snap.physicalMemoryTotalBytes().isKnown());
    TS_REQUIRE(t, *snap.physicalMemoryTotalBytes().value() > 0);

    // Independent OS queries never falsely claim atomic joint consistency.
    TS_REQUIRE(t, !snap.isCoherentJointSnapshot());
}

void testPartialFailureIsolationAndKnownEmpty(TianShu::TestSupport::TestCounter& t)
{
    // PAL05: single field failure must NOT discard other fields!
    detail::SystemInfoOverrides ov{};
    ov.failAffinity = true;
    ov.failInstructionSets = true;
    const Snapshot partial = detail::SystemInfoTestAccess::queryWithOverrides(ov);

    TS_REQUIRE(t, partial.availableCpus().isUnavailable());
    TS_REQUIRE(t, !partial.availableCpus().value().has_value());
    TS_REQUIRE(t, partial.availableCpus().context().nativeError().has_value());
    TS_REQUIRE(t, partial.instructionSets().isUnavailable());

    // Other fields remain Known!
    TS_REQUIRE(t, partial.pageGranularity().isKnown());
    TS_REQUIRE(t, partial.physicalMemoryTotalBytes().isKnown());

    // M09: Known-and-empty CPU set is distinct from Unknown/Unavailable.
    detail::SystemInfoOverrides emptyOv{};
    emptyOv.emptyAffinity = true;
    const Snapshot emptySnap = detail::SystemInfoTestAccess::queryWithOverrides(emptyOv);
    const auto emptyCpus = emptySnap.availableCpus();
    TS_REQUIRE(t, emptyCpus.isKnown());
    TS_REQUIRE(t, emptyCpus.value().has_value());
    TS_REQUIRE(t, emptyCpus.value()->empty());
}

void testPhysicalTotalVsProcessLimitBoundary(TianShu::TestSupport::TestCounter& t)
{
    // PAL09: When physical total is Unknown and process limit IS Known,
    // physicalMemoryTotalBytes MUST remain Unknown — NEVER filled with process limit!
    detail::SystemInfoOverrides ov{};
    ov.failPhysicalTotal = true;
    ov.overrideProcessLimit = 512ULL * 1024ULL * 1024ULL;
    const Snapshot snap = detail::SystemInfoTestAccess::queryWithOverrides(ov);

    TS_REQUIRE(t, snap.physicalMemoryTotalBytes().isUnknown());
    TS_REQUIRE(t, !snap.physicalMemoryTotalBytes().value().has_value());
    TS_REQUIRE(t, snap.processMemoryLimitBytes().isKnown());
    TS_REQUIRE(t, *snap.processMemoryLimitBytes().value() == 512ULL * 1024ULL * 1024ULL);
}

void testCpuSetChangeAcrossSamples(TianShu::TestSupport::TestCounter& t)
{
    // PAL09: CPU set can change between samples; each field keeps its own sampleId & context.
    detail::SystemInfoOverrides ov1{};
    ov1.overrideCpus = std::vector<CpuId>{{0, 0, 0}, {0, 0, 2}};
    const Snapshot s1 = detail::SystemInfoTestAccess::queryWithOverrides(ov1);

    detail::SystemInfoOverrides ov2{};
    ov2.overrideCpus = std::vector<CpuId>{{0, 0, 1}, {0, 0, 3}};
    const Snapshot s2 = detail::SystemInfoTestAccess::queryWithOverrides(ov2);

    const auto c1 = s1.availableCpus();
    const auto c2 = s2.availableCpus();
    TS_REQUIRE(t, c1.isKnown() && c2.isKnown());
    TS_REQUIRE(t, c1.context().sampleId() < c2.context().sampleId());
    TS_REQUIRE(t, (*c1.value())[1].id == 2); // id != positional index 1!
    TS_REQUIRE(t, (*c2.value())[0].id == 1);
}

} // namespace

int main()
{
    TianShu::TestSupport::TestCounter t;
    testLiveHostSnapshot(t);
    testPartialFailureIsolationAndKnownEmpty(t);
    testPhysicalTotalVsProcessLimitBoundary(t);
    testCpuSetChangeAcrossSamples(t);
    return t.finish("C24.SystemInfo");
}
