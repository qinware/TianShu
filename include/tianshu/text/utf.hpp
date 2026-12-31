#ifndef TIANSHU_TEXT_UTF_HPP
#define TIANSHU_TEXT_UTF_HPP

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace TianShu::Text::Utf {

enum class TranscodeStatus
{
    Completed,
    NeedInput,
    NeedOutput,
    InvalidEncoding,
    Truncated,
    InvalidRange
};

struct OffsetMapping
{
    std::uint64_t inputOffset = 0;
    std::uint64_t outputOffset = 0;

    [[nodiscard]] constexpr bool operator==(const OffsetMapping&) const noexcept = default;
};

class TranscodeResult
{
public:
    constexpr TranscodeResult(
        TranscodeStatus status,
        std::size_t consumed,
        std::size_t written,
        std::size_t mappingsWritten,
        std::size_t missingOutputUnits,
        std::size_t missingMappingEntries,
        std::optional<std::uint64_t> firstErrorOffset) noexcept
        : m_status(status)
        , m_consumed(consumed)
        , m_written(written)
        , m_mappingsWritten(mappingsWritten)
        , m_missingOutputUnits(missingOutputUnits)
        , m_missingMappingEntries(missingMappingEntries)
        , m_firstErrorOffset(firstErrorOffset)
    {
    }

    [[nodiscard]] constexpr TranscodeStatus status() const noexcept { return m_status; }
    [[nodiscard]] constexpr std::size_t consumed() const noexcept { return m_consumed; }
    [[nodiscard]] constexpr std::size_t written() const noexcept { return m_written; }
    [[nodiscard]] constexpr std::size_t mappingsWritten() const noexcept { return m_mappingsWritten; }
    [[nodiscard]] constexpr std::size_t missingOutputUnits() const noexcept { return m_missingOutputUnits; }
    [[nodiscard]] constexpr std::size_t missingMappingEntries() const noexcept { return m_missingMappingEntries; }
    [[nodiscard]] constexpr std::optional<std::uint64_t> firstErrorOffset() const noexcept
    {
        return m_firstErrorOffset;
    }

private:
    TranscodeStatus m_status;
    std::size_t m_consumed;
    std::size_t m_written;
    std::size_t m_mappingsWritten;
    std::size_t m_missingOutputUnits;
    std::size_t m_missingMappingEntries;
    std::optional<std::uint64_t> m_firstErrorOffset;
};

// Strict validation for UTF-8, UTF-16, and UTF-32 code-unit spans.
[[nodiscard]] TranscodeResult validate(
    std::span<const char8_t> input,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult validate(
    std::span<const char16_t> input,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult validate(
    std::span<const char32_t> input,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0) noexcept;

// Strict incremental transcoding without mapping output.
[[nodiscard]] TranscodeResult transcode(
    std::span<const char8_t> input,
    std::span<char8_t> output,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char8_t> input,
    std::span<char16_t> output,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char8_t> input,
    std::span<char32_t> output,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char16_t> input,
    std::span<char8_t> output,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char16_t> input,
    std::span<char16_t> output,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char16_t> input,
    std::span<char32_t> output,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char32_t> input,
    std::span<char8_t> output,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char32_t> input,
    std::span<char16_t> output,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char32_t> input,
    std::span<char32_t> output,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

// Strict incremental transcoding WITH explicit mapping output (even a 0-length span requests mapping).
[[nodiscard]] TranscodeResult transcode(
    std::span<const char8_t> input,
    std::span<char8_t> output,
    std::span<OffsetMapping> mappings,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char8_t> input,
    std::span<char16_t> output,
    std::span<OffsetMapping> mappings,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char8_t> input,
    std::span<char32_t> output,
    std::span<OffsetMapping> mappings,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char16_t> input,
    std::span<char8_t> output,
    std::span<OffsetMapping> mappings,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char16_t> input,
    std::span<char16_t> output,
    std::span<OffsetMapping> mappings,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char16_t> input,
    std::span<char32_t> output,
    std::span<OffsetMapping> mappings,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char32_t> input,
    std::span<char8_t> output,
    std::span<OffsetMapping> mappings,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char32_t> input,
    std::span<char16_t> output,
    std::span<OffsetMapping> mappings,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

[[nodiscard]] TranscodeResult transcode(
    std::span<const char32_t> input,
    std::span<char32_t> output,
    std::span<OffsetMapping> mappings,
    bool isFinal,
    std::uint64_t inputBaseOffset = 0,
    std::uint64_t outputBaseOffset = 0) noexcept;

// Resolves an exact scalar-boundary input offset against a sorted mapping table;
// returns std::nullopt when inputOffset falls inside a multi-unit scalar or outside the table.
[[nodiscard]] std::optional<std::uint64_t> map_input_offset(
    std::span<const OffsetMapping> mappings,
    std::uint64_t inputOffset) noexcept;

} // namespace TianShu::Text::Utf

#endif
