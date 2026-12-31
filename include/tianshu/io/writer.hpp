#ifndef TIANSHU_IO_WRITER_HPP
#define TIANSHU_IO_WRITER_HPP

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <type_traits>

namespace TianShu::IO {

enum class WritePhase
{
    Write,
    Finish,
    Closed
};

enum class WriteErrc
{
    InvalidRange,
    PermissionDenied,
    TargetFailure,
    InvalidResponse,
    Closed
};

// Copyable read-only write failure observation distinguishing phase, reason, and confirmed prefix.
class WriteError
{
public:
    [[nodiscard]] static constexpr WriteError writeFailure(
        WriteErrc reason,
        std::optional<std::size_t> accepted,
        std::optional<std::int64_t> nativeCode = std::nullopt) noexcept
    {
        return WriteError{WritePhase::Write, reason, accepted, nativeCode};
    }

    [[nodiscard]] static constexpr WriteError finishFailure(
        WriteErrc reason,
        std::optional<std::int64_t> nativeCode = std::nullopt) noexcept
    {
        // Finish failure does not carry an accepted-byte count.
        return WriteError{WritePhase::Finish, reason, std::nullopt, nativeCode};
    }

    [[nodiscard]] static constexpr WriteError closed() noexcept
    {
        return WriteError{WritePhase::Closed, WriteErrc::Closed, std::size_t{0}, std::nullopt};
    }

    [[nodiscard]] constexpr WritePhase phase() const noexcept { return m_phase; }
    [[nodiscard]] constexpr WriteErrc reason() const noexcept { return m_reason; }
    [[nodiscard]] constexpr std::optional<std::size_t> accepted() const noexcept { return m_accepted; }
    [[nodiscard]] constexpr std::optional<std::int64_t> nativeCode() const noexcept { return m_nativeCode; }

    [[nodiscard]] constexpr bool operator==(const WriteError&) const noexcept = default;

private:
    constexpr WriteError(
        WritePhase phase,
        WriteErrc reason,
        std::optional<std::size_t> accepted,
        std::optional<std::int64_t> nativeCode) noexcept
        : m_phase(phase)
        , m_reason(reason)
        , m_accepted(accepted)
        , m_nativeCode(nativeCode)
    {
    }

    WritePhase m_phase;
    WriteErrc m_reason;
    std::optional<std::size_t> m_accepted;
    std::optional<std::int64_t> m_nativeCode;
};

// Sequential writer concept: unqualified mutable class with exact by-value span write() and finish().
template<class W>
concept Writer =
    std::is_class_v<W> && !std::is_const_v<W> && !std::is_volatile_v<W> &&
    requires(W& writer, std::span<const std::byte> source) {
        static_cast<std::expected<std::size_t, WriteError> (W::*)(
            std::span<const std::byte>) noexcept>(&W::write);
        static_cast<std::expected<void, WriteError> (W::*)() noexcept>(&W::finish);
        { writer.write(std::span<const std::byte>{source}) }
            noexcept -> std::same_as<std::expected<std::size_t, WriteError>>;
        { writer.finish() }
            noexcept -> std::same_as<std::expected<void, WriteError>>;
    };

// Continues ONLY on confirmed positive short writes; stops immediately on error or protocol violation.
template<Writer W>
[[nodiscard]] std::expected<void, WriteError> write_all(
    W& writer, std::span<const std::byte> source) noexcept
{
    while (!source.empty()) {
        const auto res = writer.write(std::span<const std::byte>{source});
        if (!res) {
            return std::unexpected(res.error());
        }
        const std::size_t count = *res;
        if (count == 0 || count > source.size()) {
            // Invalid response -> actual progress is unknown; stop immediately without calling finish.
            return std::unexpected(
                WriteError::writeFailure(WriteErrc::InvalidResponse, std::nullopt));
        }
        source = source.subspan(count);
    }
    return {};
}

} // namespace TianShu::IO

#endif
