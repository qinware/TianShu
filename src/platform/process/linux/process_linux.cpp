#include "process_internal.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <signal.h>
#include <string>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <unordered_set>

extern char** environ;

// Weak bridge hook defined strongly ONLY when optional TianShu::Internal.ProcessIPCBridge is linked.
extern "C" bool tianshu_process_ipc_bridge_try_dispatch(
    const void* options,
    void* childrenData,
    std::size_t childrenCount,
    const std::type_info* elementType,
    void* outResult) noexcept __attribute__((weak));

namespace TianShu::System {

namespace detail {

struct ProcessState
{
    std::mutex mutex;
    pid_t pid = -1;
    int pidfd = -1;
    std::atomic<std::uint64_t> activeOwnerToken{1};
    std::atomic<std::uint64_t> nextOwnerToken{2};
    ParentInitStatus parentInitStatus = ParentInitStatus::Ready;
    std::optional<ProcessStartError> parentInitError = std::nullopt;
    std::vector<InheritEndpointOutcome> inheritOutcomes{};
    std::optional<ProcessExitStatus> cachedExitStatus = std::nullopt;
    std::uint64_t reapCount = 0;

    ~ProcessState() noexcept
    {
        if (pidfd >= 0) {
            (void)::close(pidfd);
            pidfd = -1;
        }
    }
};

namespace {

std::atomic<bool> g_injectBridgePostCreateFailure{false};

bool containsEmbeddedNul(const std::string& s) noexcept
{
    return s.find('\0') != std::string::npos;
}

int tryOpenPidfd(pid_t pid) noexcept
{
#ifdef SYS_pidfd_open
    const long fd = ::syscall(SYS_pidfd_open, pid, 0U);
    if (fd >= 0) {
        (void)::fcntl(static_cast<int>(fd), F_SETFD, FD_CLOEXEC);
        return static_cast<int>(fd);
    }
#else
    (void)pid;
#endif
    return -1;
}

ProcessExitStatus decodeWaitStatus(int status) noexcept
{
    if (WIFEXITED(status)) {
        return ProcessExitStatus(ProcessExitKind::Exited, WEXITSTATUS(status), std::nullopt);
    }
    if (WIFSIGNALED(status)) {
        return ProcessExitStatus(ProcessExitKind::Terminated, std::nullopt, WTERMSIG(status));
    }
    return ProcessExitStatus(ProcessExitKind::Unavailable);
}

void writeExecErrAndExit(int errFd, int errCode) noexcept
{
    const std::int32_t code = static_cast<std::int32_t>(errCode);
    (void)::write(errFd, &code, sizeof(code));
    (void)::close(errFd);
    ::_exit(127);
}

// Safely remaps source fds onto target slots inside child process before execve,
// handling overlapping fd numbers and clearing FD_CLOEXEC on inherited slots.
int applyChildFdBindings(
    const PreparedInheritBinding* bindings, std::size_t count, int errFd) noexcept
{
    if (count == 0) {
        return 0;
    }

    int maxFd = errFd;
    for (std::size_t i = 0; i < count; ++i) {
        if (bindings[i].sourceFd > maxFd) {
            maxFd = bindings[i].sourceFd;
        }
        if (bindings[i].targetSlot > maxFd) {
            maxFd = bindings[i].targetSlot;
        }
    }

    // Move errFd above all target slots if needed so dup2 never clobbers errFd.
    int safeErrFd = errFd;
    for (std::size_t i = 0; i < count; ++i) {
        if (bindings[i].targetSlot == safeErrFd) {
            const int moved = ::fcntl(safeErrFd, F_DUPFD_CLOEXEC, maxFd + 1);
            if (moved < 0) {
                return errno;
            }
            (void)::close(safeErrFd);
            safeErrFd = moved;
            if (safeErrFd > maxFd) {
                maxFd = safeErrFd;
            }
            break;
        }
    }

    // Stage all source fds into non-overlapping temporary slots above maxFd.
    // Max realistic bindings in child is bounded; avoid heap allocation after fork!
    constexpr std::size_t kMaxInlineSlots = 64;
    int stagedFds[kMaxInlineSlots]{};
    if (count > kMaxInlineSlots) {
        return EINVAL;
    }

    int nextTempBase = maxFd + 1;
    for (std::size_t i = 0; i < count; ++i) {
        const int duped = ::fcntl(bindings[i].sourceFd, F_DUPFD_CLOEXEC, nextTempBase);
        if (duped < 0) {
            return errno;
        }
        stagedFds[i] = duped;
        nextTempBase = duped + 1;
    }

    // Now dup2 each staged fd to its final target slot (dup2 clears FD_CLOEXEC by POSIX spec).
    for (std::size_t i = 0; i < count; ++i) {
        if (::dup2(stagedFds[i], bindings[i].targetSlot) < 0) {
            return errno;
        }
        const int flags = ::fcntl(bindings[i].targetSlot, F_GETFD);
        if (flags >= 0) {
            const unsigned cleared = static_cast<unsigned>(flags) & ~static_cast<unsigned>(FD_CLOEXEC);
            (void)::fcntl(bindings[i].targetSlot, F_SETFD, static_cast<int>(cleared));
        }
        (void)::close(stagedFds[i]);
    }
    return 0;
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
        if (containsEmbeddedNul(exeNative)) {
            return std::unexpected(
                ProcessStartError{ProcessStartErrc::InvalidPath, std::nullopt, "embedded NUL in executable"});
        }

        if (options.cwdPolicy() == ProcessCwdPolicy::Unspecified) {
            return std::unexpected(
                ProcessStartError{ProcessStartErrc::MissingCwdPolicy, std::nullopt, "cwd policy unspecified"});
        }
        if (options.cwdPolicy() == ProcessCwdPolicy::Explicit) {
            const auto& cwdNative = options.workingDirectory().native();
            if (cwdNative.empty() || containsEmbeddedNul(cwdNative)) {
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
        }

        if (options.envPolicy() == ProcessEnvPolicy::Replace) {
            std::unordered_set<std::string> seenKeys;
            for (const auto& [k, v] : options.environment()) {
                if (k.empty() || k.find('=') != std::string::npos ||
                    containsEmbeddedNul(k) || containsEmbeddedNul(v)) {
                    return std::unexpected(ProcessStartError{
                        ProcessStartErrc::InvalidEnvironment, std::nullopt, "invalid env entry"});
                }
                if (!seenKeys.insert(k).second) {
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
        return std::unexpected(ProcessStartError{ProcessStartErrc::SpawnFailed, ENOMEM});
    }
}

std::expected<Process, ProcessStartError> ProcessInternalAccess::spawnWithBindings(
    const ProcessStartOptions& options,
    std::span<const PreparedInheritBinding> bindings,
    bool injectPostCreateParentFailure,
    std::vector<InheritEndpointOutcome> initialOutcomes) noexcept
{
    try {
        // Prepare argv and envp strictly BEFORE fork() so child is async-signal-safe!
        std::string exeStr = options.executable().native();
        std::vector<std::string> argvStorage;
        argvStorage.reserve(1 + options.arguments().size());
        argvStorage.push_back(exeStr);
        for (const auto& a : options.arguments()) {
            argvStorage.push_back(a);
        }
        std::vector<char*> argvPtrs;
        argvPtrs.reserve(argvStorage.size() + 1);
        for (auto& s : argvStorage) {
            argvPtrs.push_back(s.data());
        }
        argvPtrs.push_back(nullptr);

        std::vector<std::string> envStorage;
        std::vector<char*> envPtrs;
        char* const* envp = nullptr;
        if (options.envPolicy() == ProcessEnvPolicy::Inherit) {
            envp = ::environ;
        } else if (options.envPolicy() == ProcessEnvPolicy::Empty) {
            envPtrs.push_back(nullptr);
            envp = envPtrs.data();
        } else {
            envStorage.reserve(options.environment().size());
            for (const auto& [k, v] : options.environment()) {
                std::string entry;
                entry.reserve(k.size() + 1 + v.size());
                entry.append(k);
                entry.push_back('=');
                entry.append(v);
                envStorage.push_back(std::move(entry));
            }
            envPtrs.reserve(envStorage.size() + 1);
            for (auto& e : envStorage) {
                envPtrs.push_back(e.data());
            }
            envPtrs.push_back(nullptr);
            envp = envPtrs.data();
        }

        const bool hasExplicitCwd = options.cwdPolicy() == ProcessCwdPolicy::Explicit;
        std::string cwdStr = hasExplicitCwd ? options.workingDirectory().native() : std::string();

        // Pre-allocate ProcessState BEFORE fork so post-create ownership can never fail to record.
        auto state = std::make_shared<ProcessState>();
        state->inheritOutcomes = std::move(initialOutcomes);

        int errPipe[2] = {-1, -1};
        if (::pipe2(errPipe, O_CLOEXEC) != 0) {
            return std::unexpected(
                ProcessStartError{ProcessStartErrc::SpawnFailed, errno, "pipe2 failed"});
        }

        const pid_t pid = ::fork();
        if (pid < 0) {
            const int err = errno;
            (void)::close(errPipe[0]);
            (void)::close(errPipe[1]);
            return std::unexpected(
                ProcessStartError{ProcessStartErrc::SpawnFailed, err, "fork failed"});
        }

        if (pid == 0) {
            // Child process: async-signal-safe operations only!
            (void)::close(errPipe[0]);

            if (hasExplicitCwd) {
                if (::chdir(cwdStr.c_str()) != 0) {
                    writeExecErrAndExit(errPipe[1], errno);
                }
            }

            if (!bindings.empty()) {
                const int bindErr =
                    applyChildFdBindings(bindings.data(), bindings.size(), errPipe[1]);
                if (bindErr != 0) {
                    writeExecErrAndExit(errPipe[1], bindErr);
                }
            }

            ::execve(exeStr.c_str(), argvPtrs.data(), envp);
            writeExecErrAndExit(errPipe[1], errno);
        }

        // Parent process: close write end and read exec status pipe.
        (void)::close(errPipe[1]);

        std::int32_t childErr = 0;
        ssize_t nread = 0;
        do {
            nread = ::read(errPipe[0], &childErr, sizeof(childErr));
        } while (nread < 0 && errno == EINTR);
        (void)::close(errPipe[0]);

        if (nread == static_cast<ssize_t>(sizeof(childErr))) {
            // Confirmed pre-exec failure! Reap failed child immediately so no zombie remains.
            int status = 0;
            while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
            }
            return std::unexpected(
                ProcessStartError{ProcessStartErrc::ExecFailed, childErr, "execve failed"});
        }

        // Child process is CONFIRMED created (execve closed errPipe[1] via O_CLOEXEC)!
        state->pid = pid;
        state->pidfd = tryOpenPidfd(pid);

        if (injectPostCreateParentFailure) {
            state->parentInitStatus = ParentInitStatus::Failed;
            state->parentInitError = ProcessStartError{
                ProcessStartErrc::SpawnFailed,
                EIO,
                "injected post-create parent initialization failure"};
        } else {
            state->parentInitStatus = ParentInitStatus::Ready;
        }

        return Process(std::move(state), 1);
    } catch (...) {
        return std::unexpected(ProcessStartError{ProcessStartErrc::SpawnFailed, ENOMEM});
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
    if (tianshu_process_ipc_bridge_try_dispatch == nullptr) {
        return std::unexpected(ProcessStartError{
            ProcessStartErrc::Unsupported,
            std::nullopt,
            "Process+IPC protected bridge is not linked"});
    }

    std::expected<Process, ProcessStartError> out = std::unexpected(
        ProcessStartError{ProcessStartErrc::Unsupported, std::nullopt, "unsupported inherit element type"});
    const bool handled = tianshu_process_ipc_bridge_try_dispatch(
        &options, childrenData, childrenCount, &elementType, &out);
    if (!handled) {
        return std::unexpected(ProcessStartError{
            ProcessStartErrc::Unsupported,
            std::nullopt,
            "unsupported endpoint type for Process::start(options, children)"});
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
    if (!m_state || m_state->pid <= 0) {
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

    int status = 0;
    pid_t res = 0;
    do {
        res = ::waitpid(m_state->pid, &status, WNOHANG);
    } while (res < 0 && errno == EINTR);

    if (res == 0) {
        return std::unexpected(ProcessWaitError{ProcessWaitErrc::StillRunning});
    }
    if (res < 0) {
        return std::unexpected(ProcessWaitError{ProcessWaitErrc::NativeError, errno});
    }

    ++m_state->reapCount;
    m_state->cachedExitStatus = detail::decodeWaitStatus(status);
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

    // Fast path: already reaped or already exited.
    auto initial = tryWait();
    if (initial.has_value() || initial.error().code != ProcessWaitErrc::StillRunning) {
        return initial;
    }

    if (!deadline.has_value()) {
        std::lock_guard<std::mutex> lock(m_state->mutex);
        if (m_state->cachedExitStatus.has_value()) {
            return *m_state->cachedExitStatus;
        }
        int status = 0;
        pid_t res = 0;
        do {
            res = ::waitpid(m_state->pid, &status, 0);
        } while (res < 0 && errno == EINTR);
        if (res < 0) {
            return std::unexpected(ProcessWaitError{ProcessWaitErrc::NativeError, errno});
        }
        ++m_state->reapCount;
        m_state->cachedExitStatus = detail::decodeWaitStatus(status);
        return *m_state->cachedExitStatus;
    }

    // Bounded wait respecting monotonic deadline without ever dropping wait ownership.
    for (;;) {
        const auto now = std::chrono::steady_clock::now();
        if (now >= *deadline) {
            auto finalCheck = tryWait();
            if (finalCheck.has_value() || finalCheck.error().code != ProcessWaitErrc::StillRunning) {
                return finalCheck;
            }
            return std::unexpected(ProcessWaitError{ProcessWaitErrc::TimedOut});
        }

        const auto remainingMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(*deadline - now + std::chrono::microseconds(999))
                .count();
        const int pollMs = static_cast<int>(std::min<long long>(remainingMs, 1000LL));

        if (m_state->pidfd >= 0) {
            struct pollfd pfd{};
            pfd.fd = m_state->pidfd;
            pfd.events = POLLIN;
            const int prc = ::poll(&pfd, 1, pollMs);
            if (prc < 0 && errno != EINTR) {
                return std::unexpected(ProcessWaitError{ProcessWaitErrc::NativeError, errno});
            }
        } else {
            const auto sleepDur = std::min<std::chrono::milliseconds>(
                std::chrono::milliseconds(5),
                std::chrono::milliseconds(std::max<long long>(1LL, remainingMs)));
            std::this_thread::sleep_for(sleepDur);
        }

        auto check = tryWait();
        if (check.has_value() || check.error().code != ProcessWaitErrc::StillRunning) {
            return check;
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
    if (::kill(m_state->pid, SIGTERM) != 0) {
        const int err = errno;
        if (err == ESRCH) {
            return {};
        }
        return std::unexpected(ProcessWaitError{ProcessWaitErrc::NativeError, err});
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
        // Rejection leaves original activeOwnerToken intact!
        return std::unexpected(ProcessWaitError{ProcessWaitErrc::NotOwned});
    }
    m_state->activeOwnerToken.store(candidateToken, std::memory_order_release);
    m_ownerToken = 0;
    m_handedOff = true;
    return {};
}

} // namespace TianShu::System
