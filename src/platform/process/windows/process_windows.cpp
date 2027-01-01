#include "process_internal.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cwctype>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

// Weak COFF bridge hook: resolved strongly ONLY when TianShu::Internal.ProcessIPCBridge is linked!
extern "C" bool tianshu_process_ipc_bridge_default_stub(
    const void*,
    void*,
    std::size_t,
    const std::type_info*,
    void*) noexcept
{
    return false;
}

extern "C" bool tianshu_process_ipc_bridge_try_dispatch(
    const void* options,
    void* childrenData,
    std::size_t childrenCount,
    const std::type_info* elementType,
    void* outResult) noexcept;

#pragma comment(linker, "/alternatename:tianshu_process_ipc_bridge_try_dispatch=tianshu_process_ipc_bridge_default_stub")

namespace TianShu::System {

namespace detail {

struct ProcessState
{
    std::mutex mutex;
    HANDLE processHandle = nullptr;
    DWORD pid = 0;
    std::atomic<std::uint64_t> activeOwnerToken{1};
    std::atomic<std::uint64_t> nextOwnerToken{2};
    ParentInitStatus parentInitStatus = ParentInitStatus::Ready;
    std::optional<ProcessStartError> parentInitError = std::nullopt;
    std::vector<InheritEndpointOutcome> inheritOutcomes{};
    std::optional<ProcessExitStatus> cachedExitStatus = std::nullopt;
    bool terminateRequested = false;
    std::uint64_t reapCount = 0;

    ~ProcessState() noexcept
    {
        if (processHandle != nullptr) {
            (void)::CloseHandle(processHandle);
            processHandle = nullptr;
        }
    }
};

namespace {

std::atomic<bool> g_injectBridgePostCreateFailure{false};

bool containsEmbeddedNul(const std::string& s) noexcept
{
    return s.find('\0') != std::string::npos;
}

bool containsEmbeddedNulW(const std::wstring& s) noexcept
{
    return s.find(L'\0') != std::wstring::npos;
}

bool utf8ToWideStrict(std::string_view input, std::wstring& out) noexcept
{
    out.clear();
    if (input.empty()) {
        return true;
    }
    if (input.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return false;
    }
    const int needed = ::MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), static_cast<int>(input.size()), nullptr, 0);
    if (needed <= 0) {
        return false;
    }
    try {
        out.resize(static_cast<std::size_t>(needed));
    } catch (...) {
        return false;
    }
    const int written = ::MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, input.data(), static_cast<int>(input.size()), out.data(), needed);
    return written == needed;
}

std::wstring toUpperCaseInsensitive(std::wstring_view s)
{
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        out.push_back(static_cast<wchar_t>(std::towupper(static_cast<std::wint_t>(ch))));
    }
    return out;
}

// Exact Windows CommandLineToArgvW round-trip argument quoting.
void appendQuotedArgW(std::wstring& cmdLine, std::wstring_view arg)
{
    if (!cmdLine.empty()) {
        cmdLine.push_back(L' ');
    }
    const bool needsQuotes =
        arg.empty() ||
        arg.find_first_of(L" \t\n\v\"") != std::wstring_view::npos;
    if (!needsQuotes) {
        cmdLine.append(arg);
        return;
    }
    cmdLine.push_back(L'"');
    std::size_t backslashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
        } else if (ch == L'"') {
            cmdLine.append(backslashes * 2 + 1, L'\\');
            cmdLine.push_back(L'"');
            backslashes = 0;
        } else {
            if (backslashes > 0) {
                cmdLine.append(backslashes, L'\\');
                backslashes = 0;
            }
            cmdLine.push_back(ch);
        }
    }
    if (backslashes > 0) {
        cmdLine.append(backslashes * 2, L'\\');
    }
    cmdLine.push_back(L'"');
}

struct CaseInsensitiveWideLess
{
    bool operator()(const std::wstring& a, const std::wstring& b) const noexcept
    {
        return ::CompareStringOrdinal(
                   a.data(), static_cast<int>(a.size()),
                   b.data(), static_cast<int>(b.size()),
                   TRUE) == CSTR_LESS_THAN;
    }
};

std::wstring formatHandleSlotValue(HANDLE h, std::uint8_t modeByte)
{
    char buf[48]{};
    std::snprintf(
        buf,
        sizeof(buf),
        "%llx:%u",
        static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(h)),
        static_cast<unsigned>(modeByte));
    std::string s(buf);
    return std::wstring(s.begin(), s.end());
}

void collectCurrentEnvironment(std::map<std::wstring, std::wstring, CaseInsensitiveWideLess>& envMap)
{
    LPWCH envStrings = ::GetEnvironmentStringsW();
    if (envStrings == nullptr) {
        return;
    }
    try {
        const wchar_t* p = envStrings;
        while (*p != L'\0') {
            const std::wstring_view entry(p);
            // Skip drive-relative hidden vars starting with '=' at position 0 unless keeping verbatim.
            const std::size_t eq = entry.find(L'=', entry.starts_with(L'=') ? 1U : 0U);
            if (eq != std::wstring_view::npos && eq > 0) {
                envMap.insert_or_assign(
                    std::wstring(entry.substr(0, eq)),
                    std::wstring(entry.substr(eq + 1)));
            }
            p += entry.size() + 1;
        }
    } catch (...) {
        ::FreeEnvironmentStringsW(envStrings);
        throw;
    }
    ::FreeEnvironmentStringsW(envStrings);
}

std::vector<wchar_t> buildUnicodeEnvBlock(
    const std::map<std::wstring, std::wstring, CaseInsensitiveWideLess>& envMap)
{
    std::vector<wchar_t> block;
    if (envMap.empty()) {
        block.push_back(L'\0');
        block.push_back(L'\0');
        return block;
    }
    for (const auto& [k, v] : envMap) {
        block.insert(block.end(), k.begin(), k.end());
        block.push_back(L'=');
        block.insert(block.end(), v.begin(), v.end());
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

ProcessStartErrc mapCreateProcessError(DWORD err) noexcept
{
    switch (err) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_BAD_EXE_FORMAT:
    case ERROR_ACCESS_DENIED:
    case ERROR_DIRECTORY:
    case ERROR_INVALID_NAME:
    case ERROR_NOT_ENOUGH_MEMORY:
        return ProcessStartErrc::ExecFailed;
    default:
        return ProcessStartErrc::SpawnFailed;
    }
}

ProcessExitStatus decodeWindowsExit(DWORD exitCode, bool terminateRequested) noexcept
{
    if (terminateRequested) {
        return ProcessExitStatus(ProcessExitKind::Terminated, std::nullopt, std::nullopt);
    }
    return ProcessExitStatus(ProcessExitKind::Exited, static_cast<int>(exitCode), std::nullopt);
}

} // namespace

std::expected<void, ProcessStartError> ProcessInternalAccess::validateOptions(
    const ProcessStartOptions& options, bool allowInheritSlots) noexcept
{
    try {
        const auto& exeNative = options.executable().native();
        if (exeNative.empty()) {
            return std::unexpected(
                ProcessStartError{ProcessStartErrc::MissingExecutable, std::nullopt, "missing executable"});
        }
        if (containsEmbeddedNulW(exeNative)) {
            return std::unexpected(
                ProcessStartError{ProcessStartErrc::InvalidPath, std::nullopt, "embedded NUL in executable"});
        }

        if (options.cwdPolicy() == ProcessCwdPolicy::Unspecified) {
            return std::unexpected(
                ProcessStartError{ProcessStartErrc::MissingCwdPolicy, std::nullopt, "cwd policy unspecified"});
        }
        if (options.cwdPolicy() == ProcessCwdPolicy::Explicit) {
            const auto& cwdNative = options.workingDirectory().native();
            if (cwdNative.empty() || containsEmbeddedNulW(cwdNative)) {
                return std::unexpected(
                    ProcessStartError{ProcessStartErrc::InvalidPath, std::nullopt, "invalid working directory"});
            }
        }

        if (options.envPolicy() == ProcessEnvPolicy::Unspecified) {
            return std::unexpected(
                ProcessStartError{ProcessStartErrc::MissingEnvPolicy, std::nullopt, "env policy unspecified"});
        }

        for (const auto& arg : options.arguments()) {
            if (containsEmbeddedNul(arg)) {
                return std::unexpected(
                    ProcessStartError{ProcessStartErrc::InvalidArgument, std::nullopt, "embedded NUL in arg"});
            }
            std::wstring tmp;
            if (!utf8ToWideStrict(arg, tmp)) {
                return std::unexpected(
                    ProcessStartError{ProcessStartErrc::InvalidArgument, std::nullopt, "invalid UTF-8 in arg"});
            }
        }

        if (options.envPolicy() == ProcessEnvPolicy::Replace) {
            std::unordered_set<std::wstring> seenUpperKeys;
            for (const auto& [k, v] : options.environment()) {
                if (k.empty() || k.find('=') != std::string::npos ||
                    containsEmbeddedNul(k) || containsEmbeddedNul(v)) {
                    return std::unexpected(ProcessStartError{
                        ProcessStartErrc::InvalidEnvironment, std::nullopt, "invalid env entry"});
                }
                std::wstring kw;
                std::wstring vw;
                if (!utf8ToWideStrict(k, kw) || !utf8ToWideStrict(v, vw)) {
                    return std::unexpected(ProcessStartError{
                        ProcessStartErrc::InvalidEnvironment, std::nullopt, "invalid UTF-8 in env entry"});
                }
                // Windows environment keys are case-insensitive (PAL10).
                if (!seenUpperKeys.insert(toUpperCaseInsensitive(kw)).second) {
                    return std::unexpected(ProcessStartError{
                        ProcessStartErrc::InvalidEnvironment, std::nullopt, "duplicate env key"});
                }
            }
        }

        if (!allowInheritSlots && !options.inheritSlots().empty()) {
            return std::unexpected(ProcessStartError{
                ProcessStartErrc::InheritCountMismatch,
                std::nullopt,
                "inherit slots require two-argument Process::start(options, children)"});
        }

        std::unordered_set<int> seenTargets;
        for (const auto& slot : options.inheritSlots()) {
            if (slot.targetSlot < 0) {
                return std::unexpected(ProcessStartError{
                    ProcessStartErrc::InvalidInheritSource, std::nullopt, "negative target slot"});
            }
            if (!seenTargets.insert(slot.targetSlot).second) {
                return std::unexpected(ProcessStartError{
                    ProcessStartErrc::DuplicateInheritTarget, std::nullopt, "duplicate target slot"});
            }
        }
        return {};
    } catch (...) {
        return std::unexpected(
            ProcessStartError{ProcessStartErrc::SpawnFailed, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }
}

std::expected<Process, ProcessStartError> ProcessInternalAccess::spawnWithBindings(
    const ProcessStartOptions& options,
    std::span<const PreparedInheritBinding> bindings,
    bool injectPostCreateParentFailure,
    std::vector<InheritEndpointOutcome> initialOutcomes) noexcept
{
    std::vector<HANDLE> duplicatedInheritable;
    auto closeDuplicated = [&]() noexcept {
        for (HANDLE h : duplicatedInheritable) {
            if (h != nullptr && h != INVALID_HANDLE_VALUE) {
                (void)::CloseHandle(h);
            }
        }
        duplicatedInheritable.clear();
    };

    try {
        const std::wstring exeW = options.executable().native();
        std::wstring cmdLine;
        appendQuotedArgW(cmdLine, exeW);
        for (const auto& arg : options.arguments()) {
            std::wstring argW;
            if (!utf8ToWideStrict(arg, argW)) {
                return std::unexpected(
                    ProcessStartError{ProcessStartErrc::InvalidArgument, std::nullopt, "invalid UTF-8 in arg"});
            }
            appendQuotedArgW(cmdLine, argW);
        }
        std::vector<wchar_t> cmdLineMut(cmdLine.begin(), cmdLine.end());
        cmdLineMut.push_back(L'\0');

        const bool hasExplicitCwd = options.cwdPolicy() == ProcessCwdPolicy::Explicit;
        const std::wstring cwdW = hasExplicitCwd ? options.workingDirectory().native() : std::wstring();

        // Duplicate approved handles as inheritable strictly for PROC_THREAD_ATTRIBUTE_HANDLE_LIST!
        duplicatedInheritable.reserve(bindings.size());
        std::vector<std::pair<int, std::pair<HANDLE, std::uint8_t>>> slotEnvEntries;
        slotEnvEntries.reserve(bindings.size());

        for (const auto& b : bindings) {
            HANDLE src = reinterpret_cast<HANDLE>(b.sourceFd);
            HANDLE dup = nullptr;
            if (!::DuplicateHandle(
                    ::GetCurrentProcess(),
                    src,
                    ::GetCurrentProcess(),
                    &dup,
                    0,
                    TRUE,
                    DUPLICATE_SAME_ACCESS)) {
                const DWORD err = ::GetLastError();
                closeDuplicated();
                return std::unexpected(ProcessStartError{
                    ProcessStartErrc::SpawnFailed,
                    static_cast<std::int64_t>(err),
                    "DuplicateHandle failed for inherited endpoint"});
            }
            duplicatedInheritable.push_back(dup);
            slotEnvEntries.push_back({b.targetSlot, {dup, b.endpointMode}});
        }

        // Build environment block when non-Inherit OR when IPC slot bindings exist.
        const bool needCustomEnv =
            (options.envPolicy() != ProcessEnvPolicy::Inherit) || !slotEnvEntries.empty();
        std::vector<wchar_t> envBlock;
        if (needCustomEnv) {
            std::map<std::wstring, std::wstring, CaseInsensitiveWideLess> envMap;
            if (options.envPolicy() == ProcessEnvPolicy::Inherit) {
                collectCurrentEnvironment(envMap);
            } else if (options.envPolicy() == ProcessEnvPolicy::Replace) {
                for (const auto& [k, v] : options.environment()) {
                    std::wstring kw;
                    std::wstring vw;
                    (void)utf8ToWideStrict(k, kw);
                    (void)utf8ToWideStrict(v, vw);
                    envMap.insert_or_assign(std::move(kw), std::move(vw));
                }
            }
            for (const auto& [slot, handleAndMode] : slotEnvEntries) {
                const std::wstring key = L"__TIANSHU_IPC_SLOT_" + std::to_wstring(slot);
                envMap.insert_or_assign(key, formatHandleSlotValue(handleAndMode.first, handleAndMode.second));
            }
            envBlock = buildUnicodeEnvBlock(envMap);
        }

        // Pre-allocate ProcessState BEFORE CreateProcessW so post-create ownership can NEVER fail!
        auto state = std::make_shared<ProcessState>();
        state->inheritOutcomes = std::move(initialOutcomes);

        STARTUPINFOEXW siEx{};
        siEx.StartupInfo.cb = sizeof(siEx);
        std::vector<std::byte> attrListBuf;
        LPPROC_THREAD_ATTRIBUTE_LIST attrList = nullptr;
        DWORD creationFlags = CREATE_UNICODE_ENVIRONMENT;
        BOOL inheritHandles = FALSE;

        if (!duplicatedInheritable.empty()) {
            SIZE_T attrSize = 0;
            (void)::InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
            attrListBuf.assign(attrSize, std::byte{0});
            attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrListBuf.data());
            if (!::InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize)) {
                const DWORD err = ::GetLastError();
                closeDuplicated();
                return std::unexpected(ProcessStartError{
                    ProcessStartErrc::SpawnFailed, static_cast<std::int64_t>(err), "InitializeProcThreadAttributeList failed"});
            }
            if (!::UpdateProcThreadAttribute(
                    attrList,
                    0,
                    PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                    static_cast<PVOID>(duplicatedInheritable.data()),
                    duplicatedInheritable.size() * sizeof(HANDLE),
                    nullptr,
                    nullptr)) {
                const DWORD err = ::GetLastError();
                ::DeleteProcThreadAttributeList(attrList);
                closeDuplicated();
                return std::unexpected(ProcessStartError{
                    ProcessStartErrc::SpawnFailed, static_cast<std::int64_t>(err), "UpdateProcThreadAttribute failed"});
            }
            siEx.lpAttributeList = attrList;
            creationFlags |= EXTENDED_STARTUPINFO_PRESENT;
            inheritHandles = TRUE;
        }

        PROCESS_INFORMATION pi{};
        const BOOL created = ::CreateProcessW(
            exeW.c_str(),
            cmdLineMut.data(),
            nullptr,
            nullptr,
            inheritHandles,
            creationFlags,
            needCustomEnv ? static_cast<LPVOID>(envBlock.data()) : nullptr,
            hasExplicitCwd ? cwdW.c_str() : nullptr,
            &siEx.StartupInfo,
            &pi);
        const DWORD createErr = created ? ERROR_SUCCESS : ::GetLastError();

        if (attrList != nullptr) {
            ::DeleteProcThreadAttributeList(attrList);
        }
        // Parent's temporary inheritable handle copies are closed immediately after CreateProcessW!
        closeDuplicated();

        if (!created) {
            return std::unexpected(ProcessStartError{
                mapCreateProcessError(createErr),
                static_cast<std::int64_t>(createErr),
                "CreateProcessW failed"});
        }

        // Always close the primary thread handle; ProcessState owns pi.hProcess.
        if (pi.hThread != nullptr) {
            (void)::CloseHandle(pi.hThread);
        }

        state->processHandle = pi.hProcess;
        state->pid = pi.dwProcessId;

        if (injectPostCreateParentFailure) {
            state->parentInitStatus = ParentInitStatus::Failed;
            state->parentInitError = ProcessStartError{
                ProcessStartErrc::SpawnFailed,
                static_cast<std::int64_t>(ERROR_IO_DEVICE),
                "injected post-create parent initialization failure"};
        } else {
            state->parentInitStatus = ParentInitStatus::Ready;
        }

        return Process(std::move(state), 1);
    } catch (...) {
        closeDuplicated();
        return std::unexpected(
            ProcessStartError{ProcessStartErrc::SpawnFailed, static_cast<std::int64_t>(ERROR_OUTOFMEMORY)});
    }
}

void ProcessInternalAccess::setInheritOutcomes(
    Process& proc, std::vector<InheritEndpointOutcome> outcomes) noexcept
{
    if (proc.m_state) {
        std::lock_guard<std::mutex> lock(proc.m_state->mutex);
        proc.m_state->inheritOutcomes = std::move(outcomes);
    }
}

std::expected<Process, ProcessStartError> ProcessTestAccess::startWithPostCreateParentFailure(
    const ProcessStartOptions& options) noexcept
{
    auto valid = ProcessInternalAccess::validateOptions(options, false);
    if (!valid) {
        return std::unexpected(std::move(valid.error()));
    }
    return ProcessInternalAccess::spawnWithBindings(options, {}, true, {});
}

void ProcessTestAccess::setNextBridgePostCreateFailure(bool enable) noexcept
{
    g_injectBridgePostCreateFailure.store(enable, std::memory_order_release);
}

bool ProcessTestAccess::consumeBridgePostCreateFailure() noexcept
{
    return g_injectBridgePostCreateFailure.exchange(false, std::memory_order_acq_rel);
}

std::uint64_t ProcessTestAccess::waitpidReapCount(const Process& proc) noexcept
{
    if (!proc.m_state) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(proc.m_state->mutex);
    return proc.m_state->reapCount;
}

std::expected<Process, ProcessStartError> invoke_process_inherit_bridge(
    const ProcessStartOptions& options,
    void* childrenData,
    std::size_t childrenCount,
    const std::type_info& elementType) noexcept
{
    std::expected<Process, ProcessStartError> out =
        std::unexpected(ProcessStartError{ProcessStartErrc::Unsupported, std::nullopt, {}});
    const bool handled = tianshu_process_ipc_bridge_try_dispatch(
        &options, childrenData, childrenCount, &elementType, &out);
    if (!handled) {
        return std::unexpected(ProcessStartError{ProcessStartErrc::Unsupported, std::nullopt, {}});
    }
    return out;
}

} // namespace detail

Process::Process(std::shared_ptr<detail::ProcessState> state, std::uint64_t ownerToken) noexcept
    : m_state(std::move(state))
    , m_ownerToken(ownerToken)
{
}

Process::Process(Process&& other) noexcept
    : m_state(std::move(other.m_state))
    , m_ownerToken(std::exchange(other.m_ownerToken, 0))
    , m_handedOff(std::exchange(other.m_handedOff, false))
{
}

Process::~Process() noexcept = default;

std::expected<Process, ProcessStartError> Process::start(
    const ProcessStartOptions& options) noexcept
{
    auto valid = detail::ProcessInternalAccess::validateOptions(options, false);
    if (!valid) {
        return std::unexpected(std::move(valid.error()));
    }
    return detail::ProcessInternalAccess::spawnWithBindings(options, {}, false, {});
}

std::optional<std::int64_t> Process::id() const noexcept
{
    if (!m_state || m_state->pid == 0) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(m_state->pid);
}

ParentInitStatus Process::parentInitStatus() const noexcept
{
    return m_state ? m_state->parentInitStatus : ParentInitStatus::Failed;
}

const std::optional<ProcessStartError>& Process::parentInitError() const noexcept
{
    static const std::optional<ProcessStartError> kEmpty = std::nullopt;
    return m_state ? m_state->parentInitError : kEmpty;
}

std::span<const InheritEndpointOutcome> Process::inheritOutcomes() const & noexcept
{
    if (!m_state) {
        return {};
    }
    return std::span<const InheritEndpointOutcome>(
        m_state->inheritOutcomes.data(), m_state->inheritOutcomes.size());
}

TakeoverStatus Process::takeoverStatus() const noexcept
{
    return m_handedOff ? TakeoverStatus::HandedOff : TakeoverStatus::Owned;
}

bool Process::ownsWaitResponsibility() const noexcept
{
    return m_state != nullptr && !m_handedOff && m_ownerToken != 0 &&
           m_state->activeOwnerToken.load(std::memory_order_acquire) == m_ownerToken;
}

std::expected<ProcessExitStatus, ProcessWaitError> Process::tryWait() noexcept
{
    if (m_handedOff) {
        return std::unexpected(ProcessWaitError{ProcessWaitErrc::HandedOff});
    }
    if (!ownsWaitResponsibility()) {
        return std::unexpected(ProcessWaitError{ProcessWaitErrc::NotOwned});
    }

    std::lock_guard<std::mutex> lock(m_state->mutex);
    if (m_state->cachedExitStatus.has_value()) {
        return *m_state->cachedExitStatus;
    }

    const DWORD wr = ::WaitForSingleObject(m_state->processHandle, 0);
    if (wr == WAIT_TIMEOUT) {
        return std::unexpected(ProcessWaitError{ProcessWaitErrc::StillRunning});
    }
    if (wr != WAIT_OBJECT_0) {
        return std::unexpected(
            ProcessWaitError{ProcessWaitErrc::NativeError, static_cast<std::int64_t>(::GetLastError())});
    }

    DWORD exitCode = 0;
    if (!::GetExitCodeProcess(m_state->processHandle, &exitCode)) {
        return std::unexpected(
            ProcessWaitError{ProcessWaitErrc::NativeError, static_cast<std::int64_t>(::GetLastError())});
    }
    ++m_state->reapCount;
    m_state->cachedExitStatus = detail::decodeWindowsExit(exitCode, m_state->terminateRequested);
    return *m_state->cachedExitStatus;
}

std::expected<ProcessExitStatus, ProcessWaitError> Process::wait(
    std::optional<std::chrono::steady_clock::time_point> deadline) noexcept
{
    if (m_handedOff) {
        return std::unexpected(ProcessWaitError{ProcessWaitErrc::HandedOff});
    }
    if (!ownsWaitResponsibility()) {
        return std::unexpected(ProcessWaitError{ProcessWaitErrc::NotOwned});
    }

    auto initial = tryWait();
    if (initial.has_value() || initial.error().code != ProcessWaitErrc::StillRunning) {
        return initial;
    }

    HANDLE procHandle = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_state->mutex);
        if (m_state->cachedExitStatus.has_value()) {
            return *m_state->cachedExitStatus;
        }
        procHandle = m_state->processHandle;
    }

    if (!deadline.has_value()) {
        const DWORD wr = ::WaitForSingleObject(procHandle, INFINITE);
        if (wr != WAIT_OBJECT_0) {
            return std::unexpected(
                ProcessWaitError{ProcessWaitErrc::NativeError, static_cast<std::int64_t>(::GetLastError())});
        }
        return tryWait();
    }

    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= *deadline) {
            auto finalCheck = tryWait();
            if (finalCheck.has_value() || finalCheck.error().code != ProcessWaitErrc::StillRunning) {
                return finalCheck;
            }
            return std::unexpected(ProcessWaitError{ProcessWaitErrc::TimedOut});
        }

        const auto remainingMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                     *deadline - now + std::chrono::microseconds(999))
                                     .count();
        const DWORD waitMs = static_cast<DWORD>(std::min<long long>(remainingMs, 1000LL));
        const DWORD wr = ::WaitForSingleObject(procHandle, waitMs);
        if (wr == WAIT_OBJECT_0) {
            return tryWait();
        }
        if (wr != WAIT_TIMEOUT) {
            return std::unexpected(
                ProcessWaitError{ProcessWaitErrc::NativeError, static_cast<std::int64_t>(::GetLastError())});
        }
    }
}

std::expected<void, ProcessWaitError> Process::terminate() noexcept
{
    if (m_handedOff) {
        return std::unexpected(ProcessWaitError{ProcessWaitErrc::HandedOff});
    }
    if (!ownsWaitResponsibility()) {
        return std::unexpected(ProcessWaitError{ProcessWaitErrc::NotOwned});
    }

    std::lock_guard<std::mutex> lock(m_state->mutex);
    if (m_state->cachedExitStatus.has_value()) {
        return {};
    }
    m_state->terminateRequested = true;
    if (!::TerminateProcess(m_state->processHandle, 0xC000013AU)) {
        const DWORD err = ::GetLastError();
        if (err == ERROR_ACCESS_DENIED &&
            ::WaitForSingleObject(m_state->processHandle, 0) == WAIT_OBJECT_0) {
            return {};
        }
        return std::unexpected(
            ProcessWaitError{ProcessWaitErrc::NativeError, static_cast<std::int64_t>(err)});
    }
    return {};
}

std::expected<Process, ProcessWaitError> Process::prepareTakeoverCandidate() noexcept
{
    if (m_handedOff) {
        return std::unexpected(ProcessWaitError{ProcessWaitErrc::HandedOff});
    }
    if (!ownsWaitResponsibility()) {
        return std::unexpected(ProcessWaitError{ProcessWaitErrc::NotOwned});
    }
    const std::uint64_t nextToken =
        m_state->nextOwnerToken.fetch_add(1, std::memory_order_acq_rel);
    return Process(m_state, nextToken);
}

std::expected<void, ProcessWaitError> Process::finalizeTakeover(
    std::uint64_t candidateToken, bool accepted) noexcept
{
    if (!accepted) {
        return std::unexpected(ProcessWaitError{ProcessWaitErrc::NotOwned});
    }
    m_state->activeOwnerToken.store(candidateToken, std::memory_order_release);
    m_ownerToken = 0;
    m_handedOff = true;
    return {};
}

} // namespace TianShu::System
