#include <tianshu/text/utf.hpp>
#include "test_assert.hpp"

#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <vector>

namespace {

using namespace TianShu::Text::Utf;
using TianShu::TestSupport::TestCounter;

void testChunkedConsistency(TestCounter& t)
{
    // Reference UTF-8 sequence containing 1-, 2-, 3-, and 4-byte scalars including U+FFFD & U+1F600
    const std::vector<char8_t> utf8{
        u8'A',
        char8_t{0xC3}, char8_t{0xA9},                         // U+00E9
        char8_t{0xEF}, char8_t{0xBF}, char8_t{0xBD},          // legal U+FFFD (X18)
        char8_t{0xF0}, char8_t{0x9F}, char8_t{0x98}, char8_t{0x80}, // U+1F600 -> 2 UTF-16 units
        u8'Z'
    };

    // Whole-chunk reference transcode UTF-8 -> UTF-16 with mappings
    std::array<char16_t, 32> refOut{};
    std::array<OffsetMapping, 32> refMap{};
    const auto whole = transcode(utf8, refOut, refMap, true);
    TS_CHECK(t, whole.status() == TranscodeStatus::Completed);
    TS_CHECK(t, whole.consumed() == utf8.size());
    TS_CHECK(t, whole.written() == 6); // A(1) + e'(1) + FFFD(1) + 1F600(2) + Z(1)
    TS_CHECK(t, whole.mappingsWritten() == 5);

    // X18: interior offset mapping lookup rejected, boundary accepted
    const auto refMapView = std::span<const OffsetMapping>{refMap.data(), whole.mappingsWritten()};
    TS_CHECK(t, map_input_offset(refMapView, 0) == 0);
    TS_CHECK(t, map_input_offset(refMapView, 6) == 3);
    TS_CHECK(t, !map_input_offset(refMapView, 7).has_value()); // inside 4-byte scalar
    TS_CHECK(t, map_input_offset(refMapView, 10) == 5);

    // Split at EVERY possible 1-byte chunk boundary and compare to whole-chunk result!
    std::vector<char16_t> chunkOut;
    std::vector<OffsetMapping> chunkMap;
    std::vector<char8_t> pending;
    std::uint64_t inBase = 0;
    std::uint64_t outBase = 0;

    for (std::size_t i = 0; i < utf8.size(); ++i) {
        pending.push_back(utf8[i]);
        const bool isFinal = (i + 1 == utf8.size());
        std::array<char16_t, 4> outBuf{};
        std::array<OffsetMapping, 4> mapBuf{};
        const auto r = transcode(pending, outBuf, mapBuf, isFinal, inBase, outBase);
        if (isFinal) {
            TS_CHECK(t, r.status() == TranscodeStatus::Completed);
        } else {
            TS_CHECK(t, r.status() == TranscodeStatus::Completed || r.status() == TranscodeStatus::NeedInput);
        }
        chunkOut.insert(chunkOut.end(), outBuf.begin(), outBuf.begin() + static_cast<std::ptrdiff_t>(r.written()));
        chunkMap.insert(chunkMap.end(), mapBuf.begin(), mapBuf.begin() + static_cast<std::ptrdiff_t>(r.mappingsWritten()));
        pending.erase(pending.begin(), pending.begin() + static_cast<std::ptrdiff_t>(r.consumed()));
        inBase += r.consumed();
        outBase += r.written();
    }
    TS_CHECK(t, pending.empty());
    TS_CHECK(t, chunkOut.size() == whole.written());
    TS_CHECK(t, std::equal(chunkOut.begin(), chunkOut.end(), refOut.begin()));
    TS_CHECK(t, chunkMap.size() == whole.mappingsWritten());
    TS_CHECK(t, std::equal(chunkMap.begin(), chunkMap.end(), refMap.begin()));
}

void testStrictErrorPriorityAndMappingShortage(TestCounter& t)
{
    // Strict priority even when output is empty (M09 / X16 / X18)
    {
        const std::array<char8_t, 2> overlong{char8_t{0xC0}, char8_t{0x80}};
        std::span<char16_t> emptyOut{};
        const auto r = transcode(overlong, emptyOut, true);
        TS_CHECK(t, r.status() == TranscodeStatus::InvalidEncoding && r.firstErrorOffset() == 0);
    }
    {
        const std::array<char8_t, 2> trunc{char8_t{0xE2}, char8_t{0x82}};
        std::span<char16_t> emptyOut{};
        const auto rNonFinal = transcode(trunc, emptyOut, false, 10);
        TS_CHECK(t, rNonFinal.status() == TranscodeStatus::NeedInput && !rNonFinal.firstErrorOffset().has_value());
        const auto rFinal = transcode(trunc, emptyOut, true, 10);
        TS_CHECK(t, rFinal.status() == TranscodeStatus::Truncated && rFinal.firstErrorOffset() == 10);
    }

    // M09: both output AND mapping short simultaneously -> both missing counts reported!
    {
        const std::array<char8_t, 4> emoji{char8_t{0xF0}, char8_t{0x9F}, char8_t{0x98}, char8_t{0x80}};
        std::array<char16_t, 1> shortOut{};
        std::span<OffsetMapping> emptyMap{};
        const auto rBoth = transcode(emoji, shortOut, emptyMap, true);
        TS_CHECK(t, rBoth.status() == TranscodeStatus::NeedOutput);
        TS_CHECK(t, rBoth.consumed() == 0 && rBoth.written() == 0 && rBoth.mappingsWritten() == 0);
        TS_CHECK(t, rBoth.missingOutputUnits() == 1 && rBoth.missingMappingEntries() == 1);

        // Fix output only -> mapping still reported missing
        std::array<char16_t, 2> okOut{};
        const auto rMapOnly = transcode(emoji, okOut, emptyMap, true);
        TS_CHECK(t, rMapOnly.status() == TranscodeStatus::NeedOutput);
        TS_CHECK(t, rMapOnly.missingOutputUnits() == 0 && rMapOnly.missingMappingEntries() == 1);

        // Omit mapping parameter completely -> succeeds with missingMappingEntries == 0
        const auto rNoMap = transcode(emoji, okOut, true);
        TS_CHECK(t, rNoMap.status() == TranscodeStatus::Completed && rNoMap.written() == 2 &&
            rNoMap.missingMappingEntries() == 0);
    }

    // X16: emoji (4 UTF-8 -> 2 UTF-16), then resubmit 'A' with empty output then real output
    {
        const std::array<char8_t, 4> emoji{char8_t{0xF0}, char8_t{0x9F}, char8_t{0x98}, char8_t{0x80}};
        std::array<char16_t, 2> out1{};
        std::array<OffsetMapping, 1> map1{};
        const auto r1 = transcode(emoji, out1, map1, false, 0, 0);
        TS_CHECK(t, r1.status() == TranscodeStatus::Completed && r1.consumed() == 4 && r1.written() == 2);

        const std::array<char8_t, 1> letterA{u8'A'};
        std::span<char16_t> emptyOut{};
        std::array<OffsetMapping, 1> map2{};
        const auto r2a = transcode(letterA, emptyOut, map2, true, 4, 2);
        TS_CHECK(t, r2a.status() == TranscodeStatus::NeedOutput && r2a.consumed() == 0 && r2a.mappingsWritten() == 0);

        std::array<char16_t, 1> out2{};
        const auto r2b = transcode(letterA, out2, map2, true, 4, 2);
        TS_CHECK(t, r2b.status() == TranscodeStatus::Completed && r2b.consumed() == 1 && r2b.written() == 1 &&
            r2b.mappingsWritten() == 1 && map2[0] == (OffsetMapping{4, 2}));

        // Output base offset overflow must return InvalidRange without wrapping or writing
        const auto umax = std::numeric_limits<std::uint64_t>::max();
        out2[0] = u'X';
        const auto rOv = transcode(letterA, out2, map2, true, 4, umax);
        TS_CHECK(t, rOv.status() == TranscodeStatus::InvalidRange && rOv.consumed() == 0 &&
            rOv.written() == 0 && out2[0] == u'X');
    }

    // X05: UTF-16 surrogate split between units and output/mapping zero-then-restore
    {
        const std::array<char16_t, 1> hi{char16_t{0xD83D}};
        const std::array<char16_t, 2> pair{char16_t{0xD83D}, char16_t{0xDE00}};
        std::array<char8_t, 4> out{};
        std::array<OffsetMapping, 2> map{};

        const auto rHi = transcode(hi, out, map, false, 0, 0);
        TS_CHECK(t, rHi.status() == TranscodeStatus::NeedInput && rHi.consumed() == 0);

        const auto rZero = transcode(pair, std::span<char8_t>{}, std::span<OffsetMapping>{}, true, 0, 0);
        TS_CHECK(t, rZero.status() == TranscodeStatus::NeedOutput &&
            rZero.missingOutputUnits() == 4 && rZero.missingMappingEntries() == 1);

        const auto rDone = transcode(pair, out, map, true, 0, 0);
        TS_CHECK(t, rDone.status() == TranscodeStatus::Completed && rDone.consumed() == 2 &&
            rDone.written() == 4 && rDone.mappingsWritten() == 1 && map[0] == (OffsetMapping{0, 0}));
    }

    // UTF-32 surrogate and out-of-range rejection
    {
        const std::array<char32_t, 2> bad1{char32_t{0x41}, char32_t{0xD800}};
        const auto v1 = validate(bad1, true, 100);
        TS_CHECK(t, v1.status() == TranscodeStatus::InvalidEncoding && v1.consumed() == 1 &&
            v1.firstErrorOffset() == 101);

        const std::array<char32_t, 1> bad2{char32_t{0x110000}};
        const auto v2 = validate(bad2, true, 5);
        TS_CHECK(t, v2.status() == TranscodeStatus::InvalidEncoding && v2.firstErrorOffset() == 5);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testChunkedConsistency(t);
    testStrictErrorPriorityAndMappingShortage(t);
    return t.finish("C02_Text_Utf");
}
