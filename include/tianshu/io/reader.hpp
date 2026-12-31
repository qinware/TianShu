#ifndef TIANSHU_IO_READER_HPP
#define TIANSHU_IO_READER_HPP

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>

namespace TianShu::IO {

struct ReadResult
{
    std::size_t count;
    bool end;
};

enum class ReadErrc
{
    InvalidRange,
    Unavailable,
    PermissionDenied,
    SourceChanged,
    SourceFailure,
    Incomplete,
    InvalidResponse
};

struct ReadError
{
    ReadErrc code;
    std::optional<std::int64_t> nativeCode = std::nullopt;
};

template<class R>
concept Reader = std::is_class_v<R> && !std::is_volatile_v<R> &&
    requires(R& source, std::uint64_t offset, std::span<std::byte> target) {
        requires (!std::is_const_v<R> && requires {
            static_cast<std::expected<ReadResult, ReadError> (R::*)(
                std::uint64_t, std::span<std::byte>) noexcept>(&R::readAt);
        }) || requires {
            static_cast<std::expected<ReadResult, ReadError> (R::*)(
                std::uint64_t, std::span<std::byte>) const noexcept>(&R::readAt);
        };
        { source.readAt(std::uint64_t{offset}, std::span<std::byte>{target}) }
            noexcept -> std::same_as<std::expected<ReadResult, ReadError>>;
    };

template<Reader R>
[[nodiscard]] std::expected<void, ReadError> read_exact(
    R& source, std::uint64_t offset, std::span<std::byte> target) noexcept
{
    if (target.size() > std::numeric_limits<std::uint64_t>::max() - offset) {
        return std::unexpected(ReadError{ReadErrc::InvalidRange});
    }

    while (!target.empty()) {
        const auto part = source.readAt(std::uint64_t{offset}, std::span<std::byte>{target});
        if (!part) {
            return std::unexpected(part.error().code == ReadErrc::Incomplete
                ? ReadError{ReadErrc::InvalidResponse}
                : part.error());
        }
        const auto [count, end] = *part;
        if (count > target.size() || (count == 0 && !end)) {
            return std::unexpected(ReadError{ReadErrc::InvalidResponse});
        }
        target = target.subspan(count);
        if (end && !target.empty()) {
            return std::unexpected(ReadError{ReadErrc::Incomplete});
        }
        offset += count;
    }
    return {};
}

} // namespace TianShu::IO

#endif
