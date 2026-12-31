#ifndef TIANSHU_IO_BUFFERED_HPP
#define TIANSHU_IO_BUFFERED_HPP

// Interface dependency ONLY on IO.Reader! Never depends on Files, Buffers, or MemoryReader.
#include <tianshu/io/reader.hpp>

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace TianShu::IO {

namespace detail {

template<class T>
struct ExpectedHelper : std::false_type {};
template<class T, class E>
struct ExpectedHelper<std::expected<T, E>> : std::true_type
{
    using Value = T;
    using Error = E;
};

template<class T>
struct OptionalHelper : std::false_type {};
template<class T>
struct OptionalHelper<std::optional<T>> : std::true_type
{
    using Value = T;
};

template<class G>
struct GuardTraits
{
    static constexpr bool valid = false;
};

template<class G>
    requires (std::is_class_v<G> && !std::is_const_v<G> && !std::is_volatile_v<G>) &&
             requires(G& g, std::uint64_t p, std::size_t n, std::size_t c) {
                 g.acquire(p, n, c);
             }
struct GuardTraits<G>
{
    using AcquireRet = decltype(std::declval<G&>().acquire(
        std::uint64_t{0}, std::size_t{0}, std::size_t{0}));
    static constexpr bool isExp = ExpectedHelper<AcquireRet>::value;
    using Proof = typename std::conditional_t<
        isExp, ExpectedHelper<AcquireRet>, std::type_identity<void>>::Value;
    using Err = typename std::conditional_t<
        isExp, ExpectedHelper<AcquireRet>, std::type_identity<void>>::Error;
    static constexpr bool valid = isExp && std::same_as<Err, ReadError>;
};

} // namespace detail

// Explicit authorization & version-guarantee guard protocol from docs/modules/io.md#iobuffered.
template<class G>
concept BufferGuard =
    detail::GuardTraits<G>::valid &&
    requires(G& g, const typename detail::GuardTraits<G>::Proof& proof) {
        requires std::is_nothrow_move_constructible_v<typename detail::GuardTraits<G>::Proof>;
        requires std::is_nothrow_destructible_v<typename detail::GuardTraits<G>::Proof>;
        { proof.direct() } noexcept -> std::same_as<bool>;
        { proof.prefix() } noexcept -> std::same_as<std::size_t>;
        { proof.limit() } noexcept -> std::same_as<std::size_t>;
        { proof.retention() } noexcept;
        requires detail::OptionalHelper<decltype(proof.retention())>::value;
        { g.check(proof) } -> std::same_as<std::expected<void, ReadError>>;
    } &&
    requires(
        G& g,
        const typename detail::GuardTraits<G>::Proof& proof,
        const typename detail::OptionalHelper<
            decltype(std::declval<const typename detail::GuardTraits<G>::Proof&>().retention())>::Value& saved) {
        requires std::is_nothrow_move_constructible_v<
            typename detail::OptionalHelper<
                decltype(std::declval<const typename detail::GuardTraits<G>::Proof&>().retention())>::Value>;
        requires std::is_nothrow_destructible_v<
            typename detail::OptionalHelper<
                decltype(std::declval<const typename detail::GuardTraits<G>::Proof&>().retention())>::Value>;
        { g.matches(proof, saved) } -> std::same_as<std::expected<bool, ReadError>>;
    };

// Bounded window reader decorator.
// - No guard (G == void) or capacity == 0: strictly passthrough!
// - With explicit BufferGuard G&: verifies authorization, version match, failure-scope limit,
//   and rechecks version before returning cached data (M02, X04, X15, P05).
template<Reader R, class G = void>
    requires (std::is_void_v<G> || BufferGuard<G>)
class BufferedReader;

// Passthrough specialization (no explicit permission/version guard supplied).
template<Reader R>
class BufferedReader<R, void>
{
public:
    explicit BufferedReader(R& source, std::size_t capacity = 0) noexcept
        : m_source(&source)
        , m_capacity(capacity)
    {
    }

    // Reject temporary sources (M02).
    BufferedReader(R&&, std::size_t = 0) = delete;
    BufferedReader(const BufferedReader&) = delete;
    BufferedReader& operator=(const BufferedReader&) = delete;
    BufferedReader(BufferedReader&&) = delete;
    BufferedReader& operator=(BufferedReader&&) = delete;

    [[nodiscard]] std::size_t capacity() const noexcept { return m_capacity; }

    [[nodiscard]] std::expected<ReadResult, ReadError> readAt(
        std::uint64_t offset, std::span<std::byte> target) noexcept
    {
        if (target.size() > std::numeric_limits<std::uint64_t>::max() - offset) {
            return std::unexpected(ReadError{ReadErrc::InvalidRange});
        }
        if (target.empty()) {
            return ReadResult{0, false};
        }
        auto part = m_source->readAt(std::uint64_t{offset}, std::span<std::byte>{target});
        if (!part) {
            return std::unexpected(part.error().code == ReadErrc::Incomplete
                ? ReadError{ReadErrc::InvalidResponse}
                : part.error());
        }
        if (part->count > target.size() || (part->count == 0 && !part->end)) {
            return std::unexpected(ReadError{ReadErrc::InvalidResponse});
        }
        return *part;
    }

private:
    R* m_source = nullptr;
    std::size_t m_capacity = 0;
};

// Guarded caching specialization.
template<Reader R, BufferGuard G>
class BufferedReader<R, G>
{
    using Proof = typename detail::GuardTraits<G>::Proof;
    using Retention = typename detail::OptionalHelper<
        decltype(std::declval<const Proof&>().retention())>::Value;

public:
    BufferedReader(R& source, G& guard, std::size_t capacity)
        : m_source(&source)
        , m_guard(&guard)
        , m_capacity(capacity)
    {
        if (m_capacity > 0) {
            m_window.resize(m_capacity);
        }
    }

    // Reject temporary source or temporary guard (M02).
    BufferedReader(R&&, G&, std::size_t) = delete;
    BufferedReader(R&, G&&, std::size_t) = delete;
    BufferedReader(R&&, G&&, std::size_t) = delete;
    BufferedReader(const BufferedReader&) = delete;
    BufferedReader& operator=(const BufferedReader&) = delete;
    BufferedReader(BufferedReader&&) = delete;
    BufferedReader& operator=(BufferedReader&&) = delete;

    [[nodiscard]] std::size_t capacity() const noexcept { return m_capacity; }
    [[nodiscard]] bool hasValidWindow() const noexcept { return m_hasWindow; }

    void invalidate() noexcept
    {
        m_hasWindow = false;
        m_windowStart = 0;
        m_windowLen = 0;
        m_windowEnd = false;
        m_savedRetention.reset();
    }

    [[nodiscard]] std::expected<ReadResult, ReadError> readAt(
        std::uint64_t offset, std::span<std::byte> target) noexcept
    {
        if (target.size() > std::numeric_limits<std::uint64_t>::max() - offset) {
            return std::unexpected(ReadError{ReadErrc::InvalidRange});
        }
        if (target.empty()) {
            return ReadResult{0, false};
        }

        // 1. Acquire authorization & version proof for this request (exceptions isolated -> invalidate + SourceFailure).
        std::expected<Proof, ReadError> acquired = std::unexpected(ReadError{ReadErrc::SourceFailure});
        try {
            acquired = m_guard->acquire(std::uint64_t{offset}, std::size_t{target.size()}, std::size_t{m_capacity});
        } catch (...) {
            invalidate();
            return std::unexpected(ReadError{ReadErrc::SourceFailure});
        }
        if (!acquired) {
            invalidate();
            return std::unexpected(normalizeGuardError(acquired.error()));
        }
        const Proof& proof = *acquired;

        // Direct passthrough if guard demands direct or window capacity is 0.
        if (proof.direct() || m_capacity == 0) {
            return forwardDirect(offset, target, proof);
        }

        const std::size_t allowedPrefix = proof.prefix();
        const std::size_t allowedLimit = proof.limit();
        if (allowedPrefix == 0 || allowedPrefix > target.size() || allowedPrefix > allowedLimit) {
            invalidate();
            return std::unexpected(ReadError{ReadErrc::InvalidResponse});
        }

        // 2. Check existing cached window against current proof via guard.matches(proof, saved).
        if (m_hasWindow && m_savedRetention.has_value()) {
            std::expected<bool, ReadError> matchRes = std::unexpected(ReadError{ReadErrc::SourceFailure});
            try {
                matchRes = m_guard->matches(proof, *m_savedRetention);
            } catch (...) {
                invalidate();
                return std::unexpected(ReadError{ReadErrc::SourceFailure});
            }
            if (!matchRes) {
                invalidate();
                return std::unexpected(normalizeGuardError(matchRes.error()));
            }
            if (!*matchRes) {
                invalidate();
            } else if (offset >= m_windowStart && offset < m_windowStart + m_windowLen) {
                const auto delta = static_cast<std::size_t>(offset - m_windowStart);
                const std::size_t avail = m_windowLen - delta;
                const std::size_t deliver = std::min(avail, allowedPrefix);
                std::memcpy(target.data(), m_window.data() + delta, deliver);
                const bool reachedEnd = m_windowEnd && (delta + deliver == m_windowLen);

                // Recheck version AFTER copying cached bytes and BEFORE returning success!
                auto checkRes = runGuardCheck(proof);
                if (!checkRes) {
                    invalidate();
                    return std::unexpected(checkRes.error());
                }
                return ReadResult{deliver, reachedEnd};
            } else if (m_windowEnd && offset == m_windowStart + m_windowLen) {
                auto checkRes = runGuardCheck(proof);
                if (!checkRes) {
                    invalidate();
                    return std::unexpected(checkRes.error());
                }
                return ReadResult{0, true};
            }
        }

        // 3. Miss: determine safe read-ahead length (capped by capacity, UINT64_MAX - offset, and allowedLimit).
        const std::uint64_t maxRepresentable = std::numeric_limits<std::uint64_t>::max() - offset;
        const std::size_t maxRepSize = maxRepresentable > std::numeric_limits<std::size_t>::max()
            ? std::numeric_limits<std::size_t>::max()
            : static_cast<std::size_t>(maxRepresentable);
        const std::size_t fillSize = std::min({m_capacity, maxRepSize, allowedLimit});

        auto retention = proof.retention();
        // Only fill window if fillSize > allowedPrefix AND allowedPrefix < m_capacity AND guard supplied retention!
        if (!retention.has_value() || allowedPrefix >= m_capacity || fillSize <= allowedPrefix) {
            return forwardDirect(offset, target.subspan(0, allowedPrefix), proof);
        }

        // 4. Invalidate old window before filling; at most ONE underlying read call per readAt()!
        invalidate();
        auto raw = m_source->readAt(std::uint64_t{offset}, std::span<std::byte>{m_window.data(), fillSize});
        if (!raw) {
            return std::unexpected(raw.error().code == ReadErrc::Incomplete
                ? ReadError{ReadErrc::InvalidResponse}
                : raw.error());
        }
        if (raw->count > fillSize || (raw->count == 0 && !raw->end)) {
            return std::unexpected(ReadError{ReadErrc::InvalidResponse});
        }

        const std::size_t deliver = std::min(raw->count, allowedPrefix);
        if (deliver > 0) {
            std::memcpy(target.data(), m_window.data(), deliver);
        }
        // Only report end if we actually delivered up to the confirmed end of source!
        const bool reachedEnd = raw->end && (deliver == raw->count);

        // Recheck version BEFORE publishing window or returning success!
        auto checkRes = runGuardCheck(proof);
        if (!checkRes) {
            invalidate();
            return std::unexpected(checkRes.error());
        }

        m_windowStart = offset;
        m_windowLen = raw->count;
        m_windowEnd = raw->end;
        m_savedRetention = std::move(*retention);
        m_hasWindow = true;
        return ReadResult{deliver, reachedEnd};
    }

private:
    static ReadError normalizeGuardError(ReadError err) noexcept
    {
        if (err.code == ReadErrc::Incomplete) {
            return ReadError{ReadErrc::InvalidResponse};
        }
        return err;
    }

    std::expected<void, ReadError> runGuardCheck(const Proof& proof) noexcept
    {
        try {
            auto r = m_guard->check(proof);
            if (!r) {
                return std::unexpected(normalizeGuardError(r.error()));
            }
            return {};
        } catch (...) {
            return std::unexpected(ReadError{ReadErrc::SourceFailure});
        }
    }

    std::expected<ReadResult, ReadError> forwardDirect(
        std::uint64_t offset, std::span<std::byte> target, const Proof& proof) noexcept
    {
        auto raw = m_source->readAt(std::uint64_t{offset}, std::span<std::byte>{target});
        if (!raw) {
            return std::unexpected(raw.error().code == ReadErrc::Incomplete
                ? ReadError{ReadErrc::InvalidResponse}
                : raw.error());
        }
        if (raw->count > target.size() || (raw->count == 0 && !raw->end)) {
            return std::unexpected(ReadError{ReadErrc::InvalidResponse});
        }
        auto checkRes = runGuardCheck(proof);
        if (!checkRes) {
            invalidate();
            return std::unexpected(checkRes.error());
        }
        return *raw;
    }

    R* m_source = nullptr;
    G* m_guard = nullptr;
    std::size_t m_capacity = 0;
    std::vector<std::byte> m_window;
    std::uint64_t m_windowStart = 0;
    std::size_t m_windowLen = 0;
    bool m_windowEnd = false;
    bool m_hasWindow = false;
    std::optional<Retention> m_savedRetention;
};

} // namespace TianShu::IO

#endif
