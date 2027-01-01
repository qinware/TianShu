#include <tianshu/io/file_mapping.hpp>
#include "../src/platform/file_mapping/file_mapping_internal.hpp"
#include "test_assert.hpp"

#include <atomic>
#include <cerrno>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {

using namespace TianShu::IO;
using TianShu::TestSupport::TestCounter;

// PAL03 / M07: MappedSlice is move-construct-only and forbids view() on temporaries
static_assert(!std::is_copy_constructible_v<MappedSlice>);
static_assert(!std::is_copy_assignable_v<MappedSlice>);
static_assert(std::is_nothrow_move_constructible_v<MappedSlice>);
static_assert(!std::is_move_assignable_v<MappedSlice>);
template<class S>
concept CanViewTempSlice = requires(S&& s) { std::move(s).view(); };
static_assert(!CanViewTempSlice<MappedSlice>);
static_assert(!CanViewTempSlice<const MappedSlice>);

std::atomic<int> g_auxCloseCalls{0};
int failingAuxClose(detail::NativeFileHandle fd) noexcept
{
    g_auxCloseCalls.fetch_add(1, std::memory_order_relaxed);
#if defined(_WIN32)
    (void)::CloseHandle(reinterpret_cast<HANDLE>(fd));
#else
    (void)::close(fd);
#endif
    errno = EIO;
    return -1;
}

std::filesystem::path makeTempDir(const char* name)
{
    const auto dir = std::filesystem::temp_directory_path() /
        (std::string("tianshu_test_") + name + "_" + std::to_string(TianShu::TestSupport::currentProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

void testCrossGranularityStabilityAndSingleUnmap(TestCounter& t)
{
    const std::size_t g = FileMapping::granularity();
    TS_REQUIRE(t, g > 0);

    const auto dir = makeTempDir("c07_mapping");
    const auto path = dir / "pages.bin";
    std::vector<std::byte> content(g * 2);
    for (std::size_t i = 0; i < content.size(); ++i) {
        content[i] = static_cast<std::byte>(i & 0xFFu);
    }
    // Distinct marker across page boundary [g-1, g+1)
    content[g - 1] = std::byte{0xA5};
    content[g] = std::byte{0x5A};
    {
        std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char*>(content.data()), static_cast<std::streamsize>(content.size()));
    }

    auto file = File::open(path);
    TS_REQUIRE(t, file.has_value());

    // PAL03: Unverified stability MUST reject non-empty mapping
    auto rejected = FileMapping::mapReadOnly(
        *file, g - 1, 2, {MappingStability::Unverified});
    TS_CHECK(t, !rejected && rejected.error().code == MappingErrc::RangeNotGuaranteed);

    // Legal empty mapping creates no native mmap
    auto emptyMap = FileMapping::mapReadOnly(*file, g, 0, {MappingStability::Unverified});
    TS_REQUIRE(t, emptyMap.has_value() && emptyMap->mappedSpanBytes() == 0);

    // Cross-page unaligned mapping: offset = g - 1, length = 2
    auto mapping = FileMapping::mapReadOnly(
        *file, g - 1, 2, {MappingStability::ExternalRangeGuaranteed});
    TS_REQUIRE(t, mapping.has_value() && mapping->size() == 2 && mapping->mappedSpanBytes() == g + 1);

    // Inject aux-fd close failure to prove munmap still executes EXACTLY ONCE (PAL03)
    g_auxCloseCalls.store(0);
    detail::FileMappingInternalAccess::setAuxCloseHookForTest(*mapping, &failingAuxClose);
    auto stateHandle = detail::FileMappingInternalAccess::stateForTest(*mapping);

    auto slice1 = mapping->slice(0, 2);
    TS_REQUIRE(t, slice1.has_value());

    // Close original file BEFORE closing mapping (independent aux fd)
    TS_CHECK(t, file->close().ok());

    // Close mapping while slice1 is still held: new derivations (even zero-length!) rejected!
    mapping->close();
    TS_CHECK(t, !mapping->isOpen());
    auto lateSlice = mapping->slice(0, 1);
    auto lateZero = mapping->slice(0, 0);
    TS_CHECK(t, !lateSlice && lateSlice.error().code == MappingErrc::Closed);
    TS_CHECK(t, !lateZero && lateZero.error().code == MappingErrc::Closed);

    // Existing slice remains valid and movable until dropped
    TS_CHECK(t, stateHandle->unmapCount.load() == 0);
    {
        MappedSlice moved = std::move(*slice1);
        TS_CHECK(t, !slice1->valid() && moved.valid());
        const auto v = moved.view();
        TS_CHECK(t, v.size() == 2 && v[0] == std::byte{0xA5} && v[1] == std::byte{0x5A});
        TS_CHECK(t, stateHandle->unmapCount.load() == 0);
    }

    // Last slice dropped: munmap called EXACTLY once even though aux close returned EIO!
    TS_CHECK(t, stateHandle->unmapCount.load() == 1 && g_auxCloseCalls.load() == 1);

    std::filesystem::remove_all(dir);
}

} // namespace

int main()
{
    TestCounter t;
    testCrossGranularityStabilityAndSingleUnmap(t);
    return t.finish("C07_IO_FileMapping");
}
