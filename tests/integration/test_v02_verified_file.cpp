#include <tianshu/io/file_mapping.hpp>
#include <tianshu/io/files.hpp>
#include <tianshu/io/reader.hpp>
#include "test_assert.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using namespace TianShu::IO;
using TianShu::TestSupport::TestCounter;

// Caller-side IO.Reader adapter over an already-verified IO::File (V02: no re-open by path!)
struct VerifiedFileReaderAdapter
{
    const File* file = nullptr;

    std::expected<ReadResult, ReadError> readAt(
        std::uint64_t offset, std::span<std::byte> target) const noexcept
    {
        auto r = file->readAt(offset, target);
        if (!r) {
            return std::unexpected(ReadError{
                r.error().code == FileErrc::InvalidRange ? ReadErrc::InvalidRange : ReadErrc::SourceFailure,
                r.error().nativeCode});
        }
        return ReadResult{r->count, r->end};
    }
};
static_assert(Reader<VerifiedFileReaderAdapter>);

void testV02SameVerifiedFileReadAndMap(TestCounter& t)
{
    const std::size_t g = FileMapping::granularity();
    const auto dir = std::filesystem::temp_directory_path() /
        ("tianshu_test_v02_" + std::to_string(TianShu::TestSupport::currentProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    const auto pathA = dir / "same.bin";
    const auto pathB = dir / "replacement.bin";

    std::vector<std::byte> dataA(g + 16, std::byte{0x11});
    dataA[g - 1] = std::byte{0xCA};
    dataA[g] = std::byte{0xFE};
    std::vector<std::byte> dataB(g + 16, std::byte{0x99});

    {
        std::ofstream o1(pathA, std::ios::binary | std::ios::trunc);
        o1.write(reinterpret_cast<const char*>(dataA.data()), static_cast<std::streamsize>(dataA.size()));
        std::ofstream o2(pathB, std::ios::binary | std::ios::trunc);
        o2.write(reinterpret_cast<const char*>(dataB.data()), static_cast<std::streamsize>(dataB.size()));
    }

    auto fileA = File::open(pathA);
    TS_REQUIRE(t, fileA.has_value());
    VerifiedFileReaderAdapter reader{&(*fileA)};

    auto mapA = FileMapping::mapReadOnly(*fileA, g - 1, 2, {MappingStability::ExternalRangeGuaranteed});
    TS_REQUIRE(t, mapA.has_value());
    auto sliceA = mapA->slice(0, 2);
    TS_REQUIRE(t, sliceA.has_value());

    // Rebind pathA to B: BOTH positional read_exact and MappedSlice continue referring to A!
    TS_REQUIRE(t, TianShu::TestSupport::rebindPathForTest(pathB, pathA));

    std::array<std::byte, 2> readBytes{};
    TS_CHECK(t, read_exact(reader, g - 1, readBytes).has_value());
    const auto mappedBytes = sliceA->view();
    TS_CHECK(t, readBytes[0] == std::byte{0xCA} && readBytes[1] == std::byte{0xFE});
    TS_CHECK(t, mappedBytes[0] == std::byte{0xCA} && mappedBytes[1] == std::byte{0xFE});

    // When range stability cannot be guaranteed, mapping rejects while explicit read_exact still works!
    auto noMap = FileMapping::mapReadOnly(*fileA, g - 1, 2, {MappingStability::Unverified});
    TS_CHECK(t, !noMap && noMap.error().code == MappingErrc::RangeNotGuaranteed);
    std::array<std::byte, 2> fallbackBytes{};
    TS_CHECK(t, read_exact(reader, g - 1, fallbackBytes).has_value());
    TS_CHECK(t, fallbackBytes[0] == std::byte{0xCA} && fallbackBytes[1] == std::byte{0xFE});

    {
        MappedSlice dropSlice = std::move(*sliceA);
    }
    mapA->close();
    TS_CHECK(t, fileA->close().ok());
    std::filesystem::remove_all(dir);
}

} // namespace

int main()
{
    TestCounter t;
    testV02SameVerifiedFileReadAndMap(t);
    return t.finish("V02_VerifiedFile");
}
