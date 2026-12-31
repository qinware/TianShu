#ifndef TIANSHU_PROBE_PROBE_HPP
#define TIANSHU_PROBE_PROBE_HPP

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <limits>
#include <type_traits>

namespace TianShuProbe {

enum class ProbeErrc
{
    InvalidRange,
    Rejected
};

struct ProbeValue
{
    std::uint64_t id = 0;
    int* destroyCount = nullptr;

    explicit ProbeValue(std::uint64_t valueId, int* counter = nullptr) noexcept
        : id(valueId)
        , destroyCount(counter)
    {
    }

    ProbeValue(const ProbeValue&) = delete;
    ProbeValue& operator=(const ProbeValue&) = delete;

    ProbeValue(ProbeValue&& other) noexcept
        : id(other.id)
        , destroyCount(other.destroyCount)
    {
        other.destroyCount = nullptr;
    }

    ProbeValue& operator=(ProbeValue&&) = delete;

    ~ProbeValue() noexcept
    {
        if (destroyCount != nullptr) {
            ++(*destroyCount);
        }
    }

    [[nodiscard]] std::uint64_t touchNonInline() const noexcept;
};

// Non-inline function shared between header TU and named module TU (verifies A03).
[[nodiscard]] const void* probeTypeIdentityAddress() noexcept;
[[nodiscard]] std::expected<ProbeValue, ProbeErrc> makeProbeValue(
    std::uint64_t id, int* destroyCount) noexcept;

// Minimal external-provider concept mirroring strict signature + scalar call check.
template<class P>
concept ProbeProvider = std::is_class_v<P> && !std::is_volatile_v<P> &&
    requires(P& provider, std::uint64_t offset) {
        requires (!std::is_const_v<P> && requires {
            static_cast<std::expected<std::uint64_t, ProbeErrc> (P::*)(std::uint64_t) noexcept>(
                &P::fetch);
        }) || requires {
            static_cast<std::expected<std::uint64_t, ProbeErrc> (P::*)(std::uint64_t) const noexcept>(
                &P::fetch);
        };
        { provider.fetch(std::uint64_t{offset}) } noexcept
            -> std::same_as<std::expected<std::uint64_t, ProbeErrc>>;
    };

template<ProbeProvider P>
[[nodiscard]] std::expected<std::uint64_t, ProbeErrc> invokeProvider(
    P& provider, std::uint64_t offset) noexcept
{
    return provider.fetch(std::uint64_t{offset});
}

namespace detail {
inline constexpr int kPrivateHelperSentinel = 919;
} // namespace detail

} // namespace TianShuProbe

#endif
