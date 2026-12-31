#ifndef TIANSHU_PROCESS_HPP
#define TIANSHU_PROCESS_HPP

#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

namespace TianShu::System {

class Process;
class ProcessStartOptions;

namespace detail {
struct ProcessState;
struct ProcessInternalAccess;
struct ProcessTestAccess;
} // namespace detail

enum class ProcessEnvPolicy
{
    Unspecified,
    Inherit,
    Empty,
    Replace
};

enum class ProcessCwdPolicy
{
    Unspecified,
    Inherit,
    Explicit
};

enum class InheritMode
{
    Borrow,
    Transfer
};

struct InheritSlotSpec
{
    int targetSlot = -1;
    InheritMode mode = InheritMode::Transfer;
};

enum class ProcessStartErrc
{
    MissingExecutable,
    MissingCwdPolicy,
    MissingEnvPolicy,
    InvalidPath,
    InvalidArgument,
    InvalidEnvironment,
    DuplicateInheritTarget,
    DuplicateInheritSource,
    InheritCountMismatch,
    InvalidInheritSource,
    SpawnFailed,
    ExecFailed,
    Unsupported
};

struct ProcessStartError
{
    ProcessStartErrc code;
    std::optional<std::int64_t> nativeCode = std::nullopt;
    std::string detail{};
};

enum class ParentInitStatus
{
    Ready,
    Failed
};

enum class InheritEndpointOutcome
{
    NotAttempted,
    BorrowedActive,
    Transferred,
    Rejected,
    Uncertain
};

enum class ProcessExitKind
{
    Exited,
    Terminated,
    Unavailable
};

class ProcessExitStatus
{
public:
    constexpr ProcessExitStatus(
        ProcessExitKind kind,
        std::optional<int> exitCode = std::nullopt,
        std::optional<int> signal = std::nullopt) noexcept
        : m_kind(kind)
        , m_exitCode(exitCode)
        , m_signal(signal)
    {
    }

    [[nodiscard]] constexpr ProcessExitKind kind() const noexcept { return m_kind; }
    [[nodiscard]] constexpr std::optional<int> exitCode() const noexcept { return m_exitCode; }
    [[nodiscard]] constexpr std::optional<int> signal() const noexcept { return m_signal; }

private:
    ProcessExitKind m_kind = ProcessExitKind::Unavailable;
    std::optional<int> m_exitCode = std::nullopt;
    std::optional<int> m_signal = std::nullopt;
};

enum class ProcessWaitErrc
{
    StillRunning,
    TimedOut,
    HandedOff,
    NotOwned,
    NativeError
};

struct ProcessWaitError
{
    ProcessWaitErrc code;
    std::optional<std::int64_t> nativeCode = std::nullopt;
};

enum class TakeoverStatus
{
    Owned,
    HandedOff
};

// Explicit named-builder options for starting a child process.
// Intentionally non-aggregate: executable, cwd policy, and env policy MUST be set explicitly.
class ProcessStartOptions
{
public:
    ProcessStartOptions() = default;

    ProcessStartOptions& setExecutable(std::filesystem::path executable)
    {
        m_executable = std::move(executable);
        return *this;
    }

    ProcessStartOptions& addArgument(std::string arg)
    {
        m_arguments.push_back(std::move(arg));
        return *this;
    }

    ProcessStartOptions& setArguments(std::vector<std::string> args)
    {
        m_arguments = std::move(args);
        return *this;
    }

    ProcessStartOptions& inheritWorkingDirectory() noexcept
    {
        m_cwdPolicy = ProcessCwdPolicy::Inherit;
        m_workingDirectory.clear();
        return *this;
    }

    ProcessStartOptions& setWorkingDirectory(std::filesystem::path dir)
    {
        m_cwdPolicy = ProcessCwdPolicy::Explicit;
        m_workingDirectory = std::move(dir);
        return *this;
    }

    ProcessStartOptions& inheritEnvironment() noexcept
    {
        m_envPolicy = ProcessEnvPolicy::Inherit;
        m_environment.clear();
        return *this;
    }

    ProcessStartOptions& useEmptyEnvironment() noexcept
    {
        m_envPolicy = ProcessEnvPolicy::Empty;
        m_environment.clear();
        return *this;
    }

    // Empty vector in Replace mode explicitly means empty environment, NEVER inherit.
    ProcessStartOptions& replaceEnvironment(
        std::vector<std::pair<std::string, std::string>> entries)
    {
        m_envPolicy = ProcessEnvPolicy::Replace;
        m_environment = std::move(entries);
        return *this;
    }

    ProcessStartOptions& addInheritSlot(int targetSlot, InheritMode mode = InheritMode::Transfer)
    {
        m_inheritSlots.push_back(InheritSlotSpec{targetSlot, mode});
        return *this;
    }

    [[nodiscard]] const std::filesystem::path& executable() const noexcept { return m_executable; }
    [[nodiscard]] const std::vector<std::string>& arguments() const noexcept { return m_arguments; }
    [[nodiscard]] ProcessCwdPolicy cwdPolicy() const noexcept { return m_cwdPolicy; }
    [[nodiscard]] const std::filesystem::path& workingDirectory() const noexcept
    {
        return m_workingDirectory;
    }
    [[nodiscard]] ProcessEnvPolicy envPolicy() const noexcept { return m_envPolicy; }
    [[nodiscard]] const std::vector<std::pair<std::string, std::string>>& environment() const noexcept
    {
        return m_environment;
    }
    [[nodiscard]] const std::vector<InheritSlotSpec>& inheritSlots() const noexcept
    {
        return m_inheritSlots;
    }

private:
    std::filesystem::path m_executable{};
    std::vector<std::string> m_arguments{};
    ProcessCwdPolicy m_cwdPolicy = ProcessCwdPolicy::Unspecified;
    std::filesystem::path m_workingDirectory{};
    ProcessEnvPolicy m_envPolicy = ProcessEnvPolicy::Unspecified;
    std::vector<std::pair<std::string, std::string>> m_environment{};
    std::vector<InheritSlotSpec> m_inheritSlots{};
};

namespace detail {

[[nodiscard]] std::expected<Process, ProcessStartError> invoke_process_inherit_bridge(
    const ProcessStartOptions& options,
    void* childrenData,
    std::size_t childrenCount,
    const std::type_info& elementType) noexcept;

} // namespace detail

class Process
{
public:
    Process(const Process&) = delete;
    Process& operator=(const Process&) = delete;
    Process(Process&& other) noexcept;
    Process& operator=(Process&&) = delete;
    ~Process() noexcept;

    // Standalone start without inherited IPC endpoints.
    // Error branch strictly indicates confirmed NOT created.
    // Value branch delivers a live Process owner (even if post-create parent init failed).
    [[nodiscard]] static std::expected<Process, ProcessStartError> start(
        const ProcessStartOptions& options) noexcept;

    // Optional protected combined start with explicit child endpoint inheritance.
    // Only supported for manifest-approved combinations (E = TianShu::IPC::Endpoint) when the
    // optional Process+IPC bridge is linked. Reports Unsupported otherwise without falling back.
    template <class E>
        requires (!std::is_const_v<E>)
    [[nodiscard]] static std::expected<Process, ProcessStartError> start(
        const ProcessStartOptions& options, std::span<E> children) noexcept
    {
        return detail::invoke_process_inherit_bridge(
            options,
            static_cast<void*>(children.data()),
            children.size(),
            typeid(E));
    }

    [[nodiscard]] std::optional<std::int64_t> id() const noexcept;
    [[nodiscard]] ParentInitStatus parentInitStatus() const noexcept;
    [[nodiscard]] const std::optional<ProcessStartError>& parentInitError() const noexcept;
    [[nodiscard]] std::span<const InheritEndpointOutcome> inheritOutcomes() const & noexcept;
    std::span<const InheritEndpointOutcome> inheritOutcomes() const && = delete;

    [[nodiscard]] TakeoverStatus takeoverStatus() const noexcept;
    [[nodiscard]] bool ownsWaitResponsibility() const noexcept;

    // Non-blocking poll; caches terminal exit status after single OS reap.
    [[nodiscard]] std::expected<ProcessExitStatus, ProcessWaitError> tryWait() noexcept;

    // Wait until exit or deadline. Timeout preserves wait ownership without terminating child.
    [[nodiscard]] std::expected<ProcessExitStatus, ProcessWaitError> wait(
        std::optional<std::chrono::steady_clock::time_point> deadline = std::nullopt) noexcept;

    // Explicit termination request (closing/destroying Process NEVER implicitly terminates).
    [[nodiscard]] std::expected<void, ProcessWaitError> terminate() noexcept;

    // Explicit takeover handoff of unique wait responsibility.
    // Receiver returns true to accept or false to reject; rejection preserves original ownership.
    template <class Receiver>
        requires std::invocable<Receiver&, Process&&> &&
                 std::same_as<std::invoke_result_t<Receiver&, Process&&>, bool>
    [[nodiscard]] std::expected<void, ProcessWaitError> handoff(Receiver&& receiver) noexcept
    {
        auto candidate = prepareTakeoverCandidate();
        if (!candidate) {
            return std::unexpected(candidate.error());
        }
        const std::uint64_t candidateToken = candidate->m_ownerToken;
        bool accepted = false;
        try {
            accepted = receiver(std::move(*candidate));
        } catch (...) {
            accepted = false;
        }
        return finalizeTakeover(candidateToken, accepted);
    }

private:
    friend struct detail::ProcessInternalAccess;
    friend struct detail::ProcessTestAccess;

    Process(std::shared_ptr<detail::ProcessState> state, std::uint64_t ownerToken) noexcept;

    [[nodiscard]] std::expected<Process, ProcessWaitError> prepareTakeoverCandidate() noexcept;
    [[nodiscard]] std::expected<void, ProcessWaitError> finalizeTakeover(
        std::uint64_t candidateToken, bool accepted) noexcept;

    std::shared_ptr<detail::ProcessState> m_state;
    std::uint64_t m_ownerToken = 0;
    bool m_handedOff = false;
};

} // namespace TianShu::System

#endif
