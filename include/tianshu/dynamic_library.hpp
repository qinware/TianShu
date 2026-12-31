#ifndef TIANSHU_DYNAMIC_LIBRARY_HPP
#define TIANSHU_DYNAMIC_LIBRARY_HPP

#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace TianShu::System {

namespace detail {

struct DynamicLibraryControl;

template <class T>
struct IsCompleteFunctionSignature : std::false_type {};

template <class R, class... Args>
struct IsCompleteFunctionSignature<R(Args...)> : std::true_type {};

template <class R, class... Args>
struct IsCompleteFunctionSignature<R(Args...) noexcept> : std::true_type {};

void retain_symbol_ref(const std::shared_ptr<DynamicLibraryControl>& control) noexcept;
void release_symbol_ref(const std::shared_ptr<DynamicLibraryControl>& control) noexcept;

void retain_load_guard(const std::shared_ptr<DynamicLibraryControl>& control) noexcept;
void release_load_guard(const std::shared_ptr<DynamicLibraryControl>& control) noexcept;

bool enter_library_call(const std::shared_ptr<DynamicLibraryControl>& control) noexcept;
void leave_library_call(const std::shared_ptr<DynamicLibraryControl>& control) noexcept;

struct ScopedLibraryCallGuard
{
    std::shared_ptr<DynamicLibraryControl> control;
    bool active = false;

    explicit ScopedLibraryCallGuard(std::shared_ptr<DynamicLibraryControl> c) noexcept
        : control(std::move(c))
        , active(control ? enter_library_call(control) : false)
    {
    }

    ScopedLibraryCallGuard(const ScopedLibraryCallGuard&) = delete;
    ScopedLibraryCallGuard& operator=(const ScopedLibraryCallGuard&) = delete;

    ~ScopedLibraryCallGuard() noexcept
    {
        if (active && control) {
            leave_library_call(control);
        }
    }
};

} // namespace detail

template <class T>
concept CompleteFunctionSignature = detail::IsCompleteFunctionSignature<T>::value;

enum class DynamicLibraryErrc
{
    InvalidPath,
    NotFound,
    LoadFailed,
    SymbolNotFound,
    Unloading,
    Unloaded,
    SelfWaitRejected,
    QuiescenceUnproven,
    Timeout,
    UnloadFailed,
    Unsupported
};

struct DynamicLibraryError
{
    DynamicLibraryErrc code;
    std::optional<std::int64_t> nativeCode = std::nullopt;
    std::string detail{};
};

enum class LibraryVisibility
{
    Local,
    Global
};

struct DynamicLibraryOpenOptions
{
    LibraryVisibility visibility = LibraryVisibility::Local;
    bool resolveNow = true;
    bool allowRuntimeUnload = true;
};

struct UnloadPendingReport
{
    std::size_t activeCalls = 0;
    std::size_t activeGuards = 0;
    std::size_t activeSymbols = 0;
};

enum class LibraryUnloadDisposition
{
    Unloaded,
    StillLoaded,
    DispositionUncertain,
    RuntimeUnloadForbidden
};

struct DynamicLibraryUnloadResult
{
    LibraryUnloadDisposition disposition = LibraryUnloadDisposition::Unloaded;
    UnloadPendingReport pending{};
    std::optional<DynamicLibraryError> error = std::nullopt;

    [[nodiscard]] bool unloaded() const noexcept
    {
        return disposition == LibraryUnloadDisposition::Unloaded && !error.has_value();
    }
};

// Explicit RAII guard keeping a loaded library alive until cross-library outputs,
// weak-reference control blocks, exception objects, or thread-exit cleanups finish.
class LibraryLoadGuard
{
public:
    LibraryLoadGuard(const LibraryLoadGuard&) = delete;
    LibraryLoadGuard& operator=(const LibraryLoadGuard&) = delete;

    LibraryLoadGuard(LibraryLoadGuard&& other) noexcept
        : m_control(std::move(other.m_control))
    {
    }

    LibraryLoadGuard& operator=(LibraryLoadGuard&&) = delete;

    ~LibraryLoadGuard() noexcept
    {
        reset();
    }

    [[nodiscard]] bool active() const noexcept { return m_control != nullptr; }

    void reset() noexcept
    {
        if (m_control) {
            auto c = std::move(m_control);
            detail::release_load_guard(c);
        }
    }

private:
    friend class DynamicLibrary;

    struct AlreadyRetainedTag {};

    LibraryLoadGuard(std::shared_ptr<detail::DynamicLibraryControl> control, AlreadyRetainedTag) noexcept
        : m_control(std::move(control))
    {
    }

    std::shared_ptr<detail::DynamicLibraryControl> m_control;
};

template <class Signature>
class LibrarySymbol;

// Complete non-variadic function symbol bound to library lifetime and call admission.
// Intentionally provides NO raw pointer conversion or address getter (M12).
template <class R, class... Args>
class LibrarySymbol<R(Args...)>
{
public:
    LibrarySymbol(const LibrarySymbol& other) noexcept
        : m_control(other.m_control)
        , m_rawSym(other.m_rawSym)
    {
        if (m_control) {
            detail::retain_symbol_ref(m_control);
        }
    }

    LibrarySymbol(LibrarySymbol&& other) noexcept
        : m_control(std::move(other.m_control))
        , m_rawSym(std::exchange(other.m_rawSym, nullptr))
    {
    }

    LibrarySymbol& operator=(const LibrarySymbol&) = delete;
    LibrarySymbol& operator=(LibrarySymbol&&) = delete;

    ~LibrarySymbol() noexcept
    {
        if (m_control) {
            auto c = std::move(m_control);
            m_rawSym = nullptr;
            detail::release_symbol_ref(c);
        }
    }

    [[nodiscard]] bool valid() const noexcept { return m_control != nullptr && m_rawSym != nullptr; }

    // Lvalue-only guarded invocation; acquires admission before call and releases on return/throw.
    [[nodiscard]] std::expected<R, DynamicLibraryError> operator()(Args... args) const &
    {
        if (!valid()) {
            return std::unexpected(DynamicLibraryError{DynamicLibraryErrc::Unloaded});
        }
        detail::ScopedLibraryCallGuard guard(m_control);
        if (!guard.active) {
            return std::unexpected(DynamicLibraryError{DynamicLibraryErrc::Unloading});
        }
        using FnPtr = R (*)(Args...);
        static_assert(sizeof(FnPtr) == sizeof(void*));
        FnPtr fn = nullptr;
        std::memcpy(&fn, &m_rawSym, sizeof(fn));
        if constexpr (std::is_void_v<R>) {
            fn(std::forward<Args>(args)...);
            return {};
        } else {
            return fn(std::forward<Args>(args)...);
        }
    }

    std::expected<R, DynamicLibraryError> operator()(Args...) const && = delete;

private:
    friend class DynamicLibrary;

    LibrarySymbol(std::shared_ptr<detail::DynamicLibraryControl> control, void* rawSym) noexcept
        : m_control(std::move(control))
        , m_rawSym(rawSym)
    {
        if (m_control) {
            detail::retain_symbol_ref(m_control);
        }
    }

    std::shared_ptr<detail::DynamicLibraryControl> m_control;
    void* m_rawSym = nullptr;
};

template <class R, class... Args>
class LibrarySymbol<R(Args...) noexcept>
{
public:
    LibrarySymbol(const LibrarySymbol& other) noexcept
        : m_control(other.m_control)
        , m_rawSym(other.m_rawSym)
    {
        if (m_control) {
            detail::retain_symbol_ref(m_control);
        }
    }

    LibrarySymbol(LibrarySymbol&& other) noexcept
        : m_control(std::move(other.m_control))
        , m_rawSym(std::exchange(other.m_rawSym, nullptr))
    {
    }

    LibrarySymbol& operator=(const LibrarySymbol&) = delete;
    LibrarySymbol& operator=(LibrarySymbol&&) = delete;

    ~LibrarySymbol() noexcept
    {
        if (m_control) {
            auto c = std::move(m_control);
            m_rawSym = nullptr;
            detail::release_symbol_ref(c);
        }
    }

    [[nodiscard]] bool valid() const noexcept { return m_control != nullptr && m_rawSym != nullptr; }

    [[nodiscard]] std::expected<R, DynamicLibraryError> operator()(Args... args) const & noexcept
    {
        if (!valid()) {
            return std::unexpected(DynamicLibraryError{DynamicLibraryErrc::Unloaded});
        }
        detail::ScopedLibraryCallGuard guard(m_control);
        if (!guard.active) {
            return std::unexpected(DynamicLibraryError{DynamicLibraryErrc::Unloading});
        }
        using FnPtr = R (*)(Args...) noexcept;
        static_assert(sizeof(FnPtr) == sizeof(void*));
        FnPtr fn = nullptr;
        std::memcpy(&fn, &m_rawSym, sizeof(fn));
        if constexpr (std::is_void_v<R>) {
            fn(std::forward<Args>(args)...);
            return {};
        } else {
            return fn(std::forward<Args>(args)...);
        }
    }

    std::expected<R, DynamicLibraryError> operator()(Args...) const && = delete;

private:
    friend class DynamicLibrary;

    LibrarySymbol(std::shared_ptr<detail::DynamicLibraryControl> control, void* rawSym) noexcept
        : m_control(std::move(control))
        , m_rawSym(rawSym)
    {
        if (m_control) {
            detail::retain_symbol_ref(m_control);
        }
    }

    std::shared_ptr<detail::DynamicLibraryControl> m_control;
    void* m_rawSym = nullptr;
};

class DynamicLibrary
{
public:
    DynamicLibrary(const DynamicLibrary&) = delete;
    DynamicLibrary& operator=(const DynamicLibrary&) = delete;
    DynamicLibrary(DynamicLibrary&& other) noexcept;
    DynamicLibrary& operator=(DynamicLibrary&&) = delete;
    ~DynamicLibrary() noexcept;

    [[nodiscard]] static std::expected<DynamicLibrary, DynamicLibraryError> open(
        const std::filesystem::path& path,
        DynamicLibraryOpenOptions options = {}) noexcept;

    template <CompleteFunctionSignature Fn>
    [[nodiscard]] std::expected<LibrarySymbol<Fn>, DynamicLibraryError> symbol(
        std::string_view name) const noexcept
    {
        auto raw = resolveRawSymbol(name);
        if (!raw) {
            return std::unexpected(std::move(raw.error()));
        }
        return LibrarySymbol<Fn>(m_control, *raw);
    }

    // Acquire explicit keep-alive protection for cross-library outputs, weak-ref control blocks,
    // exception objects, or thread-exit cleanup (PAL11).
    [[nodiscard]] std::expected<LibraryLoadGuard, DynamicLibraryError> acquireLoadGuard() const noexcept;

    // Marks quiescence unproven so runtime dlclose will be refused while still stopping new calls.
    void markQuiescenceUnproven() noexcept;

    // Non-blocking unload request: stops all new business calls immediately.
    // Safe to call from inside an active library callback.
    void requestUnload() noexcept;

    // Waits for in-flight calls, cross-lib load guards, and symbol refs to drain, then calls
    // dlclose outside any lock. Rejects self-wait from inside an active callback.
    [[nodiscard]] DynamicLibraryUnloadResult unload(
        std::optional<std::chrono::steady_clock::time_point> deadline = std::nullopt) noexcept;

    [[nodiscard]] bool isLoaded() const noexcept;
    [[nodiscard]] bool isUnloading() const noexcept;
    [[nodiscard]] UnloadPendingReport pendingReport() const noexcept;

private:
    explicit DynamicLibrary(std::shared_ptr<detail::DynamicLibraryControl> control) noexcept;
    [[nodiscard]] std::expected<void*, DynamicLibraryError> resolveRawSymbol(
        std::string_view name) const noexcept;

    std::shared_ptr<detail::DynamicLibraryControl> m_control;
};

} // namespace TianShu::System

#endif
