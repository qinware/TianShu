#include <tianshu/buffers.hpp>
#include <tianshu/io/reader.hpp>
#include <tianshu/text/utf.hpp>
#include "io/memory_reader.hpp"
#include "test_assert.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

namespace {

using namespace TianShu::Buffers;
using namespace TianShu::IO;
using namespace TianShu::Text::Utf;
using TianShu::TestSupport::TestCounter;

// Small chunk-limiting external reader wrapper for source substitution comparison
struct ChunkedViewSource
{
    std::span<const std::byte> data;
    std::size_t maxStep = 2;

    std::expected<ReadResult, ReadError> readAt(
        std::uint64_t offset, std::span<std::byte> target) const noexcept
    {
        if (target.size() > std::numeric_limits<std::uint64_t>::max() - offset) {
            return std::unexpected(ReadError{ReadErrc::InvalidRange});
        }
        if (target.empty()) {
            return ReadResult{0, false};
        }
        if (offset >= data.size()) {
            return ReadResult{0, true};
        }
        const auto rest = data.subspan(static_cast<std::size_t>(offset));
        const auto n = std::min({rest.size(), target.size(), maxStep});
        std::memcpy(target.data(), rest.data(), n);
        return ReadResult{n, n == rest.size()};
    }
};

struct StreamUtf16LeResult
{
    std::vector<char8_t> utf8;
    std::vector<OffsetMapping> mappings;
    TranscodeStatus finalStatus = TranscodeStatus::Completed;
    std::optional<std::uint64_t> firstErrorOffset;
    bool trailingOddByte = false;
    std::uint64_t trailingOddBytePos = 0;
};

// Reads UTF-16LE bytes via any IO::Reader in arbitrary chunk sizes, assembling code units in byte layer
template<Reader R>
StreamUtf16LeResult decodeUtf16LeFromReader(R& reader, std::size_t readChunkBytes)
{
    StreamUtf16LeResult out;
    std::vector<std::byte> byteCarry;
    std::vector<char16_t> unitCarry;
    std::uint64_t readOffset = 0;
    std::uint64_t inUnitBase = 0;
    std::uint64_t outUnitBase = 0;
    std::vector<std::byte> chunk(readChunkBytes);

    bool eof = false;
    while (!eof) {
        auto r = reader.readAt(readOffset, chunk);
        if (!r) {
            out.finalStatus = TranscodeStatus::InvalidRange;
            return out;
        }
        readOffset += r->count;
        eof = r->end;
        byteCarry.insert(byteCarry.end(), chunk.begin(), chunk.begin() + static_cast<std::ptrdiff_t>(r->count));

        // Assemble complete 16-bit LE code units; odd trailing byte stays in byte layer!
        const std::size_t fullUnits = byteCarry.size() / 2;
        for (std::size_t i = 0; i < fullUnits; ++i) {
            const auto lo = static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(byteCarry[2 * i]));
            const auto hi = static_cast<std::uint16_t>(std::to_integer<std::uint8_t>(byteCarry[2 * i + 1]));
            unitCarry.push_back(static_cast<char16_t>(lo | (hi << 8)));
        }
        byteCarry.erase(byteCarry.begin(), byteCarry.begin() + static_cast<std::ptrdiff_t>(fullUnits * 2));

        const bool unitsFinal = eof && byteCarry.empty();
        std::array<char8_t, 8> dst{};
        std::array<OffsetMapping, 8> maps{};
        while (true) {
            const auto tr = transcode(unitCarry, dst, maps, unitsFinal, inUnitBase, outUnitBase);
            out.utf8.insert(out.utf8.end(), dst.begin(), dst.begin() + static_cast<std::ptrdiff_t>(tr.written()));
            out.mappings.insert(out.mappings.end(), maps.begin(), maps.begin() + static_cast<std::ptrdiff_t>(tr.mappingsWritten()));
            unitCarry.erase(unitCarry.begin(), unitCarry.begin() + static_cast<std::ptrdiff_t>(tr.consumed()));
            inUnitBase += tr.consumed();
            outUnitBase += tr.written();
            out.finalStatus = tr.status();
            out.firstErrorOffset = tr.firstErrorOffset();
            if (tr.status() == TranscodeStatus::NeedOutput) {
                continue;
            }
            if (tr.status() == TranscodeStatus::InvalidEncoding || tr.status() == TranscodeStatus::Truncated) {
                return out;
            }
            break;
        }

        if (eof && !byteCarry.empty()) {
            out.trailingOddByte = true;
            out.trailingOddBytePos = readOffset - byteCarry.size();
            return out;
        }
    }
    return out;
}

void testV01SegmentedText(TestCounter& t)
{
    // X05: UTF-16LE bytes for U+1F600 (3D D8 00 DE) + U+FFFD (FD FF) + 'Z' (5A 00)
    const std::array<std::byte, 8> utf16le{
        std::byte{0x3D}, std::byte{0xD8}, std::byte{0x00}, std::byte{0xDE},
        std::byte{0xFD}, std::byte{0xFF}, std::byte{0x5A}, std::byte{0x00}};

    auto buf = Buffer::copyFrom(utf16le);
    TS_REQUIRE(t, buf.has_value());
    auto memReader = MemoryReader::fromBuffer(std::move(*buf));
    TS_REQUIRE(t, memReader.has_value());
    ChunkedViewSource extSource{utf16le, 1};

    // Swapping source (MemoryReader vs ChunkedViewSource) and chunk sizes (1, 3, 8) yields identical text & mappings!
    const auto resMem1 = decodeUtf16LeFromReader(*memReader, 1);
    const auto resMem3 = decodeUtf16LeFromReader(*memReader, 3);
    const auto resExt1 = decodeUtf16LeFromReader(extSource, 1);

    TS_CHECK(t, resMem1.finalStatus == TranscodeStatus::Completed && !resMem1.trailingOddByte);
    TS_CHECK(t, resMem1.utf8 == resMem3.utf8 && resMem1.utf8 == resExt1.utf8);
    TS_CHECK(t, resMem1.mappings == resMem3.mappings && resMem1.mappings == resExt1.mappings);
    TS_CHECK(t, resMem1.mappings.size() == 3);
    TS_CHECK(t, resMem1.mappings[0] == (OffsetMapping{0, 0})); // U+1F600 (2 u16 -> 4 u8)
    TS_CHECK(t, resMem1.mappings[1] == (OffsetMapping{2, 4})); // U+FFFD  (1 u16 -> 3 u8)
    TS_CHECK(t, resMem1.mappings[2] == (OffsetMapping{3, 7})); // 'Z'     (1 u16 -> 1 u8)

    // X05: Odd trailing byte (3 bytes: 3D D8 00) stays in byte layer, NOT fabricated into a code unit!
    const std::array<std::byte, 3> oddBytes{std::byte{0x3D}, std::byte{0xD8}, std::byte{0x00}};
    auto oddBuf = Buffer::copyFrom(oddBytes);
    TS_REQUIRE(t, oddBuf.has_value());
    auto oddReader = MemoryReader::fromBuffer(std::move(*oddBuf));
    TS_REQUIRE(t, oddReader.has_value());
    const auto oddRes = decodeUtf16LeFromReader(*oddReader, 1);
    TS_CHECK(t, oddRes.trailingOddByte && oddRes.trailingOddBytePos == 2);

    // X18: Raw passthrough does NOT silently modify bytes; explicit transcoding distinguishes legal U+FFFD vs E2 82 truncation
    const std::array<std::byte, 5> rawBytes{
        std::byte{0xEF}, std::byte{0xBF}, std::byte{0xBD}, std::byte{0xE2}, std::byte{0x82}};
    auto rawBuf = Buffer::copyFrom(rawBytes);
    TS_REQUIRE(t, rawBuf.has_value());
    auto rawReader = MemoryReader::fromBuffer(std::move(*rawBuf));
    TS_REQUIRE(t, rawReader.has_value());
    std::array<std::byte, 5> passthrough{};
    TS_CHECK(t, read_exact(*rawReader, 0, passthrough).has_value());
    TS_CHECK(t, std::ranges::equal(rawBytes, passthrough));

    std::array<char8_t, 5> asU8{};
    std::memcpy(asU8.data(), passthrough.data(), passthrough.size());
    std::array<char16_t, 8> dst16{};
    const auto trRaw = transcode(asU8, dst16, true);
    TS_CHECK(t, trRaw.status() == TranscodeStatus::Truncated && trRaw.consumed() == 3 &&
        trRaw.written() == 1 && dst16[0] == char16_t{0xFFFD} && trRaw.firstErrorOffset() == 3);
}

} // namespace

int main()
{
    TestCounter t;
    testV01SegmentedText(t);
    return t.finish("V01_SegmentedText");
}
