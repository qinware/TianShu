#include "io/memory_reader.hpp"
#include "test_assert.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace {

using namespace TianShu::Buffers;
using namespace TianShu::IO;
using TianShu::TestSupport::TestCounter;

// M02: MemoryReader must reject implicit construction from borrowed std::span
template<class S>
concept CanFromBuffer = requires(S s) { MemoryReader::fromBuffer(s); };
static_assert(!CanFromBuffer<std::span<const std::byte>>);

void testLogicalSliceBoundsAndLifetime(TestCounter& t)
{
    const std::array<std::byte, 8> raw{
        std::byte{0}, std::byte{1}, std::byte{2}, std::byte{3},
        std::byte{4}, std::byte{5}, std::byte{6}, std::byte{7}};

    std::optional<MemoryReader> readerA;
    std::optional<MemoryReader> readerB;
    {
        auto whole = Buffer::copyFrom(raw);
        TS_REQUIRE(t, whole.has_value());
        auto sliceA = whole->slice(2, 3); // bytes {2, 3, 4}
        auto sliceB = whole->slice(6, 2); // bytes {6, 7}
        TS_REQUIRE(t, sliceA.has_value() && sliceB.has_value());

        auto rA = MemoryReader::fromBuffer(std::move(*sliceA));
        auto rB = MemoryReader::fromBuffer(*sliceB);
        TS_REQUIRE(t, rA.has_value() && rB.has_value());
        readerA.emplace(std::move(*rA));
        readerB.emplace(std::move(*rB));
    }

    // Original whole buffer destroyed; logical slice bounds strictly enforced
    std::array<std::byte, 8> out{};
    out.fill(std::byte{0xCC});
    auto r1 = readerA->readAt(1, out);
    TS_REQUIRE(t, r1.has_value());
    TS_CHECK(t, r1->count == 2 && r1->end);
    TS_CHECK(t, out[0] == std::byte{3} && out[1] == std::byte{4} && out[2] == std::byte{0xCC});

    // Two non-adjacent slices on same underlying block cannot see each other
    std::array<std::byte, 2> outB{};
    TS_CHECK(t, read_exact(*readerB, 0, outB).has_value());
    TS_CHECK(t, outB[0] == std::byte{6} && outB[1] == std::byte{7});

    // Offset beyond logical end returns {0, true}, including 2^32
    auto pastEnd = readerA->readAt(4294967296ULL, std::span<std::byte>{out.data(), 1});
    TS_CHECK(t, pastEnd.has_value() && pastEnd->count == 0 && pastEnd->end);

    // Moved-out reader reports SourceFailure
    MemoryReader moved = std::move(*readerA);
    TS_CHECK(t, !readerA->hasSource() && moved.hasSource());
    auto afterMove = readerA->readAt(0, std::span<std::byte>{out.data(), 1});
    TS_CHECK(t, !afterMove && afterMove.error().code == ReadErrc::SourceFailure);
}

} // namespace

int main()
{
    TestCounter t;
    testLogicalSliceBoundsAndLifetime(t);
    return t.finish("C04_IO_MemoryReader");
}
