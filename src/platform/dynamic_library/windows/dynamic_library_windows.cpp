#include <tianshu/dynamic_library.hpp>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace TianShu::System {

namespace detail {

struct DynamicLibraryControl
{
    std::mutex mutex;
    std::condition_variable cv;
    HMODULE handle = nullptr;
    bool loaded = false;
    bool unloading = false;
    bool deferredClose = false;
    bool allowRuntimeUnload = true;
    bool quiescenceUnproven = false;
    std::size_t activeCalls = 0;
    std::size_t activeGuards = 0;
    std::size_t activeSymbols = 0;

    ~DynamicLibraryControl() noexcept
    {
        if (handle != nullptr && allowRuntimeUnload && !quiescenceUnproven) {
            (void)::FreeLibrary(handle);
            handle = nullptr;
            loaded = false;
        }
    }
};

namespace {

thread_local std::vector<const DynamicLibraryControl*> t_activeLibCalls;

bool isCurrentThreadInside(const DynamicLibraryControl* ctrl) noexcept
{
    return std::find(t_activeLibCalls.begin(), t_activeLibCalls.end(), ctrl) !=
           t_activeLibCalls.end();
}

void maybeDeferredCloseOutsideLock(const std::shared_ptr<DynamicLibraryControl>& ctrl) noexcept
{
    HMODULE handleToClose = nullptr;
    {
        std::lock_guard<std::mutex> lock(ctrl->mutex);
        if (ctrl->deferredClose && ctrl->loaded && ctrl->handle != nullptr &&
            ctrl->activeCalls == 0 && ctrl->activeGuards == 0 && ctrl->activeSymbols == 0 &&
            ctrl->allowRuntimeUnload && !ctrl->quiescenceUnproven) {
            handleToClose = ctrl->handle;
            ctrl->handle = nullptr;
            ctrl->loaded = false;
        }
        ctrl->cv.notify_all();
    }
    if (handleToClose != nullptr) {
        (void)::FreeLibrary(handleToClose);
    }
}

} // namespace

void retain_symbol_ref(const std::shared_ptr<DynamicLibraryControl>& control) noexcept
{
    if (!control) {
        return;
    }
    std::lock_guard<std::mutex> lock(control->mutex);
    ++control->activeSymbols;
}

void release_symbol_ref(const std::shared_ptr<DynamicLibraryControl>& control) noexcept
{
    if (!control) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(control->mutex);
        if (control->activeSymbols > 0) {
            --control->activeSymbols;
        }
    }
    maybeDeferredCloseOutsideLock(control);
}

void retain_load_guard(const std::shared_ptr<DynamicLibraryControl>& control) noexcept
{
    if (!control) {
        return;
    }
    std::lock_guard<std::mutex> lock(control->mutex);
    ++control->activeGuards;
}

void release_load_guard(const std::shared_ptr<DynamicLibraryControl>& control) noexcept
{
    if (!control) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(control->mutex);
        if (control->activeGuards > 0) {
            --control->activeGuards;
        }
    }
    maybeDeferredCloseOutsideLock(control);
}

bool enter_library_call(const std::shared_ptr<DynamicLibraryControl>& control) noexcept
{
    if (!control) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(control->mutex);
        if (!control->loaded || control->unloading) {
            return false;
        }
        ++control->activeCalls;
    }
    try {
        t_activeLibCalls.push_back(control.get());
    } catch (...) {
        std::lock_guard<std::mutex> lock(control->mutex);
        --control->activeCalls;
        control->cv.notify_all();
        return false;
    }
    return true;
}

void leave_library_call(const std::shared_ptr<DynamicLibraryControl>& control) noexcept
{
    if (!control) {
        return;
    }
    for (auto it = t_activeLibCalls.rbegin(); it != t_activeLibCalls.rend(); ++it) {
        if (*it == control.get()) {
            t_activeLibCalls.erase(std::next(it).base());
            break;
        }
    }
    {
        std::lock_guard<std::mutex> lock(control->mutex);
        if (control->activeCalls > 0) {
            --control->activeCalls;
        }
    }
    maybeDeferredCloseOutsideLock(control);
}

} // namespace detail

DynamicLibrary::DynamicLibrary(std::shared_ptr<detail::DynamicLibraryControl> control) noexcept
    : m_control(std::move(control))
{
}

DynamicLibrary::DynamicLibrary(DynamicLibrary&& other) noexcept
    : m_control(std::move(other.m_control))
{
}

DynamicLibrary::~DynamicLibrary() noexcept
{
    if (!m_control) {
        return;
    }
    HMODULE handleToClose = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_control->mutex);
        m_control->unloading = true;
        m_control->deferredClose = true;
        if (m_control->loaded && m_control->handle != nullptr &&
            m_control->activeCalls == 0 && m_control->activeGuards == 0 &&
            m_control->activeSymbols == 0 && m_control->allowRuntimeUnload &&
            !m_control->quiescenceUnproven && !detail::isCurrentThreadInside(m_control.get())) {
            handleToClose = m_control->handle;
            m_control->handle = nullptr;
            m_control->loaded = false;
        }
        m_control->cv.notify_all();
    }
    if (handleToClose != nullptr) {
        (void)::FreeLibrary(handleToClose);
    }
}

std::expected<DynamicLibrary, DynamicLibraryError> DynamicLibrary::open(
    const std::filesystem::path& path, DynamicLibraryOpenOptions options) noexcept
{
    try {
        const auto& native = path.native();
        if (native.empty() || native.find(L'\0') != std::wstring::npos) {
            return std::unexpected(
                DynamicLibraryError{DynamicLibraryErrc::InvalidPath, std::nullopt, "empty or embedded NUL"});
        }

        HMODULE handle = nullptr;
        if (path.is_absolute()) {
            // Restrict search to the DLL's own directory + safe default dirs (never CWD hijacking).
            handle = ::LoadLibraryExW(
                native.c_str(),
                nullptr,
                LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        } else {
            handle = ::LoadLibraryExW(native.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        }

        if (handle == nullptr) {
            const DWORD err = ::GetLastError();
            std::error_code ec;
            const bool exists = std::filesystem::exists(path, ec);
            const auto errc = (!exists || err == ERROR_MOD_NOT_FOUND || err == ERROR_FILE_NOT_FOUND)
                                  ? DynamicLibraryErrc::NotFound
                                  : DynamicLibraryErrc::LoadFailed;
            return std::unexpected(
                DynamicLibraryError{errc, static_cast<std::int64_t>(err), "LoadLibraryExW failed"});
        }

        auto ctrl = std::make_shared<detail::DynamicLibraryControl>();
        ctrl->handle = handle;
        ctrl->loaded = true;
        ctrl->allowRuntimeUnload = options.allowRuntimeUnload;
        return DynamicLibrary(std::move(ctrl));
    } catch (...) {
        return std::unexpected(DynamicLibraryError{
            DynamicLibraryErrc::LoadFailed, static_cast<std::int64_t>(ERROR_OUTOFMEMORY), {}});
    }
}

std::expected<void*, DynamicLibraryError> DynamicLibrary::resolveRawSymbol(
    std::string_view name) const noexcept
{
    if (!m_control) {
        return std::unexpected(DynamicLibraryError{DynamicLibraryErrc::Unloaded});
    }
    if (name.empty() || name.find('\0') != std::string_view::npos) {
        return std::unexpected(DynamicLibraryError{DynamicLibraryErrc::SymbolNotFound});
    }

    try {
        std::string zname(name);
        std::lock_guard<std::mutex> lock(m_control->mutex);
        if (!m_control->loaded || m_control->handle == nullptr) {
            return std::unexpected(DynamicLibraryError{DynamicLibraryErrc::Unloaded});
        }
        if (m_control->unloading) {
            return std::unexpected(DynamicLibraryError{DynamicLibraryErrc::Unloading});
        }

        FARPROC fp = ::GetProcAddress(m_control->handle, zname.c_str());
        if (fp == nullptr) {
            const DWORD err = ::GetLastError();
            return std::unexpected(DynamicLibraryError{
                DynamicLibraryErrc::SymbolNotFound,
                static_cast<std::int64_t>(err),
                "symbol not found"});
        }
        static_assert(sizeof(FARPROC) == sizeof(void*));
        return reinterpret_cast<void*>(fp);
    } catch (...) {
        return std::unexpected(DynamicLibraryError{
            DynamicLibraryErrc::LoadFailed, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }
}

std::expected<LibraryLoadGuard, DynamicLibraryError> DynamicLibrary::acquireLoadGuard() const noexcept
{
    if (!m_control) {
        return std::unexpected(DynamicLibraryError{DynamicLibraryErrc::Unloaded});
    }
    std::lock_guard<std::mutex> lock(m_control->mutex);
    if (!m_control->loaded) {
        return std::unexpected(DynamicLibraryError{DynamicLibraryErrc::Unloaded});
    }
    ++m_control->activeGuards;
    return LibraryLoadGuard(m_control, LibraryLoadGuard::AlreadyRetainedTag{});
}

void DynamicLibrary::markQuiescenceUnproven() noexcept
{
    if (!m_control) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_control->mutex);
    m_control->quiescenceUnproven = true;
}

void DynamicLibrary::requestUnload() noexcept
{
    if (!m_control) {
        return;
    }
    std::lock_guard<std::mutex> lock(m_control->mutex);
    m_control->unloading = true;
    m_control->cv.notify_all();
}

DynamicLibraryUnloadResult DynamicLibrary::unload(
    std::optional<std::chrono::steady_clock::time_point> deadline) noexcept
{
    if (!m_control) {
        return DynamicLibraryUnloadResult{
            LibraryUnloadDisposition::Unloaded, {}, std::nullopt};
    }

    if (detail::isCurrentThreadInside(m_control.get())) {
        std::lock_guard<std::mutex> lock(m_control->mutex);
        m_control->unloading = true;
        return DynamicLibraryUnloadResult{
            LibraryUnloadDisposition::StillLoaded,
            UnloadPendingReport{
                m_control->activeCalls, m_control->activeGuards, m_control->activeSymbols},
            DynamicLibraryError{DynamicLibraryErrc::SelfWaitRejected}};
    }

    HMODULE handleToClose = nullptr;
    {
        std::unique_lock<std::mutex> lock(m_control->mutex);
        m_control->unloading = true;

        auto drained = [&]() {
            return m_control->activeCalls == 0 && m_control->activeGuards == 0 &&
                   m_control->activeSymbols == 0;
        };

        if (!drained()) {
            if (deadline.has_value()) {
                (void)m_control->cv.wait_until(lock, *deadline, drained);
            } else {
                m_control->cv.wait(lock, drained);
            }
        }

        if (!drained()) {
            return DynamicLibraryUnloadResult{
                LibraryUnloadDisposition::StillLoaded,
                UnloadPendingReport{
                    m_control->activeCalls, m_control->activeGuards, m_control->activeSymbols},
                DynamicLibraryError{DynamicLibraryErrc::Timeout}};
        }

        if (!m_control->loaded || m_control->handle == nullptr) {
            return DynamicLibraryUnloadResult{
                LibraryUnloadDisposition::Unloaded, {}, std::nullopt};
        }

        if (!m_control->allowRuntimeUnload || m_control->quiescenceUnproven) {
            return DynamicLibraryUnloadResult{
                LibraryUnloadDisposition::RuntimeUnloadForbidden,
                {},
                DynamicLibraryError{DynamicLibraryErrc::QuiescenceUnproven}};
        }

        handleToClose = m_control->handle;
        m_control->handle = nullptr;
        m_control->loaded = false;
    }

    // Perform actual FreeLibrary strictly OUTSIDE the mutex from code outside the DLL!
    if (!::FreeLibrary(handleToClose)) {
        const DWORD err = ::GetLastError();
        return DynamicLibraryUnloadResult{
            LibraryUnloadDisposition::DispositionUncertain,
            {},
            DynamicLibraryError{
                DynamicLibraryErrc::UnloadFailed,
                static_cast<std::int64_t>(err),
                {}}};
    }

    return DynamicLibraryUnloadResult{
        LibraryUnloadDisposition::Unloaded, {}, std::nullopt};
}

bool DynamicLibrary::isLoaded() const noexcept
{
    if (!m_control) {
        return false;
    }
    std::lock_guard<std::mutex> lock(m_control->mutex);
    return m_control->loaded;
}

bool DynamicLibrary::isUnloading() const noexcept
{
    if (!m_control) {
        return true;
    }
    std::lock_guard<std::mutex> lock(m_control->mutex);
    return m_control->unloading;
}

UnloadPendingReport DynamicLibrary::pendingReport() const noexcept
{
    if (!m_control) {
        return {};
    }
    std::lock_guard<std::mutex> lock(m_control->mutex);
    return UnloadPendingReport{
        m_control->activeCalls, m_control->activeGuards, m_control->activeSymbols};
}

} // namespace TianShu::System
