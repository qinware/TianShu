#include <tianshu/text/utf.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>

namespace TianShu::Text::Utf {
namespace {

enum class DecodeState
{
    Ok,
    NeedInput,
    Invalid
};

struct DecodedScalar
{
    DecodeState state = DecodeState::Invalid;
    char32_t scalar = 0;
    std::size_t units = 0;
};

constexpr DecodedScalar decodeOne(std::span<const char8_t> input) noexcept
{
    if (input.empty()) {
        return {DecodeState::NeedInput, 0, 0};
    }

    const auto b0 = static_cast<std::uint8_t>(input[0]);
    if (b0 <= 0x7Fu) {
        return {DecodeState::Ok, static_cast<char32_t>(b0), 1};
    }

    // Continuation bytes, overlong 2-byte leads (C0, C1), and leads > F4 are immediately invalid.
    if (b0 < 0xC2u || b0 > 0xF4u) {
        return {DecodeState::Invalid, 0, 0};
    }

    if (b0 <= 0xDFu) {
        if (input.size() < 2) {
            return {DecodeState::NeedInput, 0, 0};
        }
        const auto b1 = static_cast<std::uint8_t>(input[1]);
        if ((b1 & 0xC0u) != 0x80u) {
            return {DecodeState::Invalid, 0, 0};
        }
        const auto cp = (static_cast<char32_t>(b0 & 0x1Fu) << 6u) |
                        static_cast<char32_t>(b1 & 0x3Fu);
        return {DecodeState::Ok, cp, 2};
    }

    if (b0 <= 0xEFu) {
        if (input.size() < 2) {
            return {DecodeState::NeedInput, 0, 0};
        }
        const auto b1 = static_cast<std::uint8_t>(input[1]);
        // Validate second byte BEFORE requiring third byte so invalid prefix fails immediately.
        if ((b1 & 0xC0u) != 0x80u) {
            return {DecodeState::Invalid, 0, 0};
        }
        if ((b0 == 0xE0u && b1 < 0xA0u) || (b0 == 0xEDu && b1 >= 0xA0u)) {
            return {DecodeState::Invalid, 0, 0};
        }
        if (input.size() < 3) {
            return {DecodeState::NeedInput, 0, 0};
        }
        const auto b2 = static_cast<std::uint8_t>(input[2]);
        if ((b2 & 0xC0u) != 0x80u) {
            return {DecodeState::Invalid, 0, 0};
        }
        const auto cp = (static_cast<char32_t>(b0 & 0x0Fu) << 12u) |
                        (static_cast<char32_t>(b1 & 0x3Fu) << 6u) |
                        static_cast<char32_t>(b2 & 0x3Fu);
        return {DecodeState::Ok, cp, 3};
    }

    // 4-byte sequence (F0..F4)
    if (input.size() < 2) {
        return {DecodeState::NeedInput, 0, 0};
    }
    const auto b1 = static_cast<std::uint8_t>(input[1]);
    if ((b1 & 0xC0u) != 0x80u) {
        return {DecodeState::Invalid, 0, 0};
    }
    if ((b0 == 0xF0u && b1 < 0x90u) || (b0 == 0xF4u && b1 >= 0x90u)) {
        return {DecodeState::Invalid, 0, 0};
    }
    if (input.size() < 3) {
        return {DecodeState::NeedInput, 0, 0};
    }
    const auto b2 = static_cast<std::uint8_t>(input[2]);
    if ((b2 & 0xC0u) != 0x80u) {
        return {DecodeState::Invalid, 0, 0};
    }
    if (input.size() < 4) {
        return {DecodeState::NeedInput, 0, 0};
    }
    const auto b3 = static_cast<std::uint8_t>(input[3]);
    if ((b3 & 0xC0u) != 0x80u) {
        return {DecodeState::Invalid, 0, 0};
    }
    const auto cp = (static_cast<char32_t>(b0 & 0x07u) << 18u) |
                    (static_cast<char32_t>(b1 & 0x3Fu) << 12u) |
                    (static_cast<char32_t>(b2 & 0x3Fu) << 6u) |
                    static_cast<char32_t>(b3 & 0x3Fu);
    return {DecodeState::Ok, cp, 4};
}

constexpr DecodedScalar decodeOne(std::span<const char16_t> input) noexcept
{
    if (input.empty()) {
        return {DecodeState::NeedInput, 0, 0};
    }

    const auto u0 = static_cast<std::uint16_t>(input[0]);
    if (u0 < 0xD800u || u0 > 0xDFFFu) {
        return {DecodeState::Ok, static_cast<char32_t>(u0), 1};
    }
    if (u0 >= 0xDC00u) {
        // Lone low surrogate is immediately invalid.
        return {DecodeState::Invalid, 0, 0};
    }
    if (input.size() < 2) {
        return {DecodeState::NeedInput, 0, 0};
    }
    const auto u1 = static_cast<std::uint16_t>(input[1]);
    if (u1 < 0xDC00u || u1 > 0xDFFFu) {
        return {DecodeState::Invalid, 0, 0};
    }
    const auto cp = 0x10000u + ((static_cast<char32_t>(u0 - 0xD800u) << 10u) |
                                static_cast<char32_t>(u1 - 0xDC00u));
    return {DecodeState::Ok, cp, 2};
}

constexpr DecodedScalar decodeOne(std::span<const char32_t> input) noexcept
{
    if (input.empty()) {
        return {DecodeState::NeedInput, 0, 0};
    }
    const auto cp = static_cast<std::uint32_t>(input[0]);
    if (cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        return {DecodeState::Invalid, 0, 0};
    }
    return {DecodeState::Ok, static_cast<char32_t>(cp), 1};
}

template<class OutUnit>
constexpr std::size_t encodedLength(char32_t cp) noexcept;

template<>
constexpr std::size_t encodedLength<char8_t>(char32_t cp) noexcept
{
    if (cp <= 0x7Fu) {
        return 1;
    }
    if (cp <= 0x7FFu) {
        return 2;
    }
    if (cp <= 0xFFFFu) {
        return 3;
    }
    return 4;
}

template<>
constexpr std::size_t encodedLength<char16_t>(char32_t cp) noexcept
{
    return cp <= 0xFFFFu ? 1 : 2;
}

template<>
constexpr std::size_t encodedLength<char32_t>(char32_t) noexcept
{
    return 1;
}

inline void encodeOne(char32_t cp, std::span<char8_t> dst) noexcept
{
    const auto v = static_cast<std::uint32_t>(cp);
    if (v <= 0x7Fu) {
        dst[0] = static_cast<char8_t>(v);
    } else if (v <= 0x7FFu) {
        dst[0] = static_cast<char8_t>(0xC0u | (v >> 6u));
        dst[1] = static_cast<char8_t>(0x80u | (v & 0x3Fu));
    } else if (v <= 0xFFFFu) {
        dst[0] = static_cast<char8_t>(0xE0u | (v >> 12u));
        dst[1] = static_cast<char8_t>(0x80u | ((v >> 6u) & 0x3Fu));
        dst[2] = static_cast<char8_t>(0x80u | (v & 0x3Fu));
    } else {
        dst[0] = static_cast<char8_t>(0xF0u | (v >> 18u));
        dst[1] = static_cast<char8_t>(0x80u | ((v >> 12u) & 0x3Fu));
        dst[2] = static_cast<char8_t>(0x80u | ((v >> 6u) & 0x3Fu));
        dst[3] = static_cast<char8_t>(0x80u | (v & 0x3Fu));
    }
}

inline void encodeOne(char32_t cp, std::span<char16_t> dst) noexcept
{
    const auto v = static_cast<std::uint32_t>(cp);
    if (v <= 0xFFFFu) {
        dst[0] = static_cast<char16_t>(v);
    } else {
        const auto adj = v - 0x10000u;
        dst[0] = static_cast<char16_t>(0xD800u + (adj >> 10u));
        dst[1] = static_cast<char16_t>(0xDC00u + (adj & 0x3FFu));
    }
}

inline void encodeOne(char32_t cp, std::span<char32_t> dst) noexcept
{
    dst[0] = cp;
}

template<class InUnit>
TranscodeResult validateImpl(
    std::span<const InUnit> input,
    bool isFinal,
    std::uint64_t inputBaseOffset) noexcept
{
    if (input.size() > std::numeric_limits<std::uint64_t>::max() - inputBaseOffset) {
        return TranscodeResult{TranscodeStatus::InvalidRange, 0, 0, 0, 0, 0, std::nullopt};
    }

    std::size_t consumed = 0;
    while (consumed < input.size()) {
        const auto dec = decodeOne(input.subspan(consumed));
        if (dec.state == DecodeState::Invalid) {
            return TranscodeResult{
                TranscodeStatus::InvalidEncoding,
                consumed,
                0,
                0,
                0,
                0,
                inputBaseOffset + consumed
            };
        }
        if (dec.state == DecodeState::NeedInput) {
            if (isFinal) {
                return TranscodeResult{
                    TranscodeStatus::Truncated,
                    consumed,
                    0,
                    0,
                    0,
                    0,
                    inputBaseOffset + consumed
                };
            }
            return TranscodeResult{TranscodeStatus::NeedInput, consumed, 0, 0, 0, 0, std::nullopt};
        }
        consumed += dec.units;
    }
    return TranscodeResult{TranscodeStatus::Completed, consumed, 0, 0, 0, 0, std::nullopt};
}

template<class InUnit, class OutUnit>
TranscodeResult transcodeImpl(
    std::span<const InUnit> input,
    std::span<OutUnit> output,
    bool requestMapping,
    std::span<OffsetMapping> mappings,
    bool isFinal,
    std::uint64_t inputBaseOffset,
    std::uint64_t outputBaseOffset) noexcept
{
    if (input.size() > std::numeric_limits<std::uint64_t>::max() - inputBaseOffset) {
        return TranscodeResult{TranscodeStatus::InvalidRange, 0, 0, 0, 0, 0, std::nullopt};
    }

    std::size_t consumed = 0;
    std::size_t written = 0;
    std::size_t mapCount = 0;

    while (consumed < input.size()) {
        // Strict order: 1) illegal prefix, 2) incomplete/truncated, 3) output/mapping capacity.
        const auto dec = decodeOne(input.subspan(consumed));
        if (dec.state == DecodeState::Invalid) {
            return TranscodeResult{
                TranscodeStatus::InvalidEncoding,
                consumed,
                written,
                mapCount,
                0,
                0,
                inputBaseOffset + consumed
            };
        }
        if (dec.state == DecodeState::NeedInput) {
            if (isFinal) {
                return TranscodeResult{
                    TranscodeStatus::Truncated,
                    consumed,
                    written,
                    mapCount,
                    0,
                    0,
                    inputBaseOffset + consumed
                };
            }
            return TranscodeResult{
                TranscodeStatus::NeedInput,
                consumed,
                written,
                mapCount,
                0,
                0,
                std::nullopt
            };
        }

        const std::size_t neededOut = encodedLength<OutUnit>(dec.scalar);
        const std::uint64_t curOutAbs = outputBaseOffset + written;
        if (neededOut > std::numeric_limits<std::uint64_t>::max() - curOutAbs) {
            return TranscodeResult{
                TranscodeStatus::InvalidRange,
                consumed,
                written,
                mapCount,
                0,
                0,
                std::nullopt
            };
        }

        const std::size_t availOut = output.size() - written;
        const std::size_t missingOut = availOut < neededOut ? (neededOut - availOut) : 0;
        const std::size_t availMap = requestMapping ? (mappings.size() - mapCount) : 0;
        const std::size_t missingMap = (requestMapping && availMap < 1) ? 1 : 0;

        if (missingOut > 0 || missingMap > 0) {
            return TranscodeResult{
                TranscodeStatus::NeedOutput,
                consumed,
                written,
                mapCount,
                missingOut,
                missingMap,
                std::nullopt
            };
        }

        const std::uint64_t curInAbs = inputBaseOffset + consumed;
        encodeOne(dec.scalar, output.subspan(written, neededOut));
        if (requestMapping) {
            mappings[mapCount] = OffsetMapping{curInAbs, curOutAbs};
            ++mapCount;
        }
        consumed += dec.units;
        written += neededOut;
    }

    return TranscodeResult{
        TranscodeStatus::Completed,
        consumed,
        written,
        mapCount,
        0,
        0,
        std::nullopt
    };
}

} // namespace

TranscodeResult validate(
    std::span<const char8_t> input, bool isFinal, std::uint64_t inputBaseOffset) noexcept
{
    return validateImpl(input, isFinal, inputBaseOffset);
}

TranscodeResult validate(
    std::span<const char16_t> input, bool isFinal, std::uint64_t inputBaseOffset) noexcept
{
    return validateImpl(input, isFinal, inputBaseOffset);
}

TranscodeResult validate(
    std::span<const char32_t> input, bool isFinal, std::uint64_t inputBaseOffset) noexcept
{
    return validateImpl(input, isFinal, inputBaseOffset);
}

#define TIANSHU_DEFINE_TRANSCODE_PAIR(IN_T, OUT_T)                                                 \
    TranscodeResult transcode(                                                                     \
        std::span<const IN_T> input,                                                               \
        std::span<OUT_T> output,                                                                   \
        bool isFinal,                                                                              \
        std::uint64_t inputBaseOffset,                                                             \
        std::uint64_t outputBaseOffset) noexcept                                                   \
    {                                                                                              \
        return transcodeImpl(                                                                      \
            input, output, false, {}, isFinal, inputBaseOffset, outputBaseOffset);                 \
    }                                                                                              \
    TranscodeResult transcode(                                                                     \
        std::span<const IN_T> input,                                                               \
        std::span<OUT_T> output,                                                                   \
        std::span<OffsetMapping> mappings,                                                         \
        bool isFinal,                                                                              \
        std::uint64_t inputBaseOffset,                                                             \
        std::uint64_t outputBaseOffset) noexcept                                                   \
    {                                                                                              \
        return transcodeImpl(                                                                      \
            input, output, true, mappings, isFinal, inputBaseOffset, outputBaseOffset);            \
    }

TIANSHU_DEFINE_TRANSCODE_PAIR(char8_t, char8_t)
TIANSHU_DEFINE_TRANSCODE_PAIR(char8_t, char16_t)
TIANSHU_DEFINE_TRANSCODE_PAIR(char8_t, char32_t)
TIANSHU_DEFINE_TRANSCODE_PAIR(char16_t, char8_t)
TIANSHU_DEFINE_TRANSCODE_PAIR(char16_t, char16_t)
TIANSHU_DEFINE_TRANSCODE_PAIR(char16_t, char32_t)
TIANSHU_DEFINE_TRANSCODE_PAIR(char32_t, char8_t)
TIANSHU_DEFINE_TRANSCODE_PAIR(char32_t, char16_t)
TIANSHU_DEFINE_TRANSCODE_PAIR(char32_t, char32_t)

#undef TIANSHU_DEFINE_TRANSCODE_PAIR

std::optional<std::uint64_t> map_input_offset(
    std::span<const OffsetMapping> mappings, std::uint64_t inputOffset) noexcept
{
    const auto it = std::ranges::lower_bound(
        mappings, inputOffset, {}, &OffsetMapping::inputOffset);
    if (it == mappings.end() || it->inputOffset != inputOffset) {
        return std::nullopt;
    }
    return it->outputOffset;
}

} // namespace TianShu::Text::Utf
