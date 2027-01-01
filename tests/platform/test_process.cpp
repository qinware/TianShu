#include <tianshu/process.hpp>
#include "process_internal.hpp"
#include "test_assert.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace TianShu::System;

std::optional<std::string> readEnvVar(const char* name)
{
#if defined(_WIN32)
    char* raw = nullptr;
    std::size_t len = 0;
    if (_dupenv_s(&raw, &len, name) != 0 || raw == nullptr) {
        return std::nullopt;
    }
    std::string val(raw);
    std::free(raw);
    return val;
#else
    const char* raw = std::getenv(name);
    if (raw == nullptr) {
        return std::nullopt;
    }
    return std::string(raw);
#endif
}

// Child helper mode when this test binary re-executes itself for argv/env/sleep checks!
int runChildHelper(int argc, char** argv)
{
    const std::string mode = argv[2];
    if (mode == "dump_args_env") {
        // argv[3] = output file path, argv[4..] = test arguments to echo verbatim!
        std::ofstream out(argv[3], std::ios::binary);
        if (!out) {
            return 90;
        }
        const int userArgCount = argc - 4;
        out << "ARGC=" << userArgCount << "\n";
        for (int i = 4; i < argc; ++i) {
            out << "ARG[" << (i - 4) << "]=" << argv[i] << "\n";
        }
        const auto valA = readEnvVar("TS_ENV_A");
        const auto valPath = readEnvVar("PATH");
        out << "TS_ENV_A=" << (valA ? *valA : "<UNSET>") << "\n";
        out << "HAS_PATH=" << (valPath ? "1" : "0") << "\n";
        return 7;
    }
    if (mode == "sleep_ms") {
        const int ms = std::atoi(argv[3]);
        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
        return 11;
    }
    return 99;
}

void testPreCreateValidationAndRejection(TianShu::TestSupport::TestCounter& t, const std::filesystem::path& self)
{
    // Missing executable
    ProcessStartOptions empty;
    auto r1 = Process::start(empty);
    TS_REQUIRE(t, !r1.has_value() && r1.error().code == ProcessStartErrc::MissingExecutable);

    // Missing cwd policy
    ProcessStartOptions noCwd;
    noCwd.setExecutable(self).inheritEnvironment();
    auto r2 = Process::start(noCwd);
    TS_REQUIRE(t, !r2.has_value() && r2.error().code == ProcessStartErrc::MissingCwdPolicy);

    // Missing env policy
    ProcessStartOptions noEnv;
    noEnv.setExecutable(self).inheritWorkingDirectory();
    auto r3 = Process::start(noEnv);
    TS_REQUIRE(t, !r3.has_value() && r3.error().code == ProcessStartErrc::MissingEnvPolicy);

    // Embedded NUL in executable, argument, and env key/value rejected BEFORE fork!
    ProcessStartOptions nulExe;
    nulExe.setExecutable(std::filesystem::path(std::string("/bin/true\0extra", 15)))
        .inheritWorkingDirectory()
        .inheritEnvironment();
    TS_REQUIRE(t, Process::start(nulExe).error().code == ProcessStartErrc::InvalidPath);

    ProcessStartOptions nulArg;
    nulArg.setExecutable(self)
        .addArgument(std::string("a\0b", 3))
        .inheritWorkingDirectory()
        .inheritEnvironment();
    TS_REQUIRE(t, Process::start(nulArg).error().code == ProcessStartErrc::InvalidArgument);

    ProcessStartOptions dupEnv;
    dupEnv.setExecutable(self)
        .inheritWorkingDirectory()
        .replaceEnvironment({{"K", "1"}, {"K", "2"}});
    TS_REQUIRE(t, Process::start(dupEnv).error().code == ProcessStartErrc::InvalidEnvironment);

    ProcessStartOptions eqEnv;
    eqEnv.setExecutable(self)
        .inheritWorkingDirectory()
        .replaceEnvironment({{"BAD=KEY", "1"}});
    TS_REQUIRE(t, Process::start(eqEnv).error().code == ProcessStartErrc::InvalidEnvironment);

    // Non-existent executable -> confirmed NOT created (ExecFailed via O_CLOEXEC error pipe)!
    ProcessStartOptions badExe;
    badExe.setExecutable("/nonexistent_tianshu_binary_xyz")
        .inheritWorkingDirectory()
        .inheritEnvironment();
    auto rBad = Process::start(badExe);
    TS_REQUIRE(t, !rBad.has_value() && rBad.error().code == ProcessStartErrc::ExecFailed);

    // Standalone Process without Process+IPC bridge reports Unsupported on two-arg start(options, span).
    int dummyInts[1] = {3};
    ProcessStartOptions withSlot;
    withSlot.setExecutable(self)
        .inheritWorkingDirectory()
        .inheritEnvironment()
        .addInheritSlot(3);
    auto rBridge = Process::start(withSlot, std::span<int>(dummyInts));
    TS_REQUIRE(t, !rBridge.has_value() && rBridge.error().code == ProcessStartErrc::Unsupported);
}

void testArgvVerbatimAndEnvPolicies(TianShu::TestSupport::TestCounter& t, const std::filesystem::path& self)
{
    const auto tmpDir = std::filesystem::temp_directory_path();
    const auto outFile = tmpDir / "tianshu_c28_args_env.txt";
    std::filesystem::remove(outFile);

    // PAL10: Verbatim empty string, spaces, quotes + Replace environment!
    ProcessStartOptions opts;
    opts.setExecutable(self)
        .addArgument("--child")
        .addArgument("dump_args_env")
        .addArgument(outFile.string())
        .addArgument("")
        .addArgument("hello world")
        .addArgument("\"quoted 'arg'\"")
        .inheritWorkingDirectory()
        .replaceEnvironment({{"TS_ENV_A", "val_replace"}});

    auto proc = Process::start(opts);
    TS_REQUIRE(t, proc.has_value());
    TS_REQUIRE(t, proc->parentInitStatus() == ParentInitStatus::Ready);
    TS_REQUIRE(t, proc->id().has_value() && *proc->id() > 0);

    const auto status = proc->wait(std::chrono::steady_clock::now() + std::chrono::seconds(5));
    TS_REQUIRE(t, status.has_value());
    TS_REQUIRE(t, status->kind() == ProcessExitKind::Exited);
    TS_REQUIRE(t, status->exitCode() == 7);

    // Repeat wait/tryWait MUST reuse cached exit status and NEVER call waitpid twice!
    TS_REQUIRE(t, detail::ProcessTestAccess::waitpidReapCount(*proc) == 1);
    const auto status2 = proc->tryWait();
    TS_REQUIRE(t, status2.has_value() && status2->exitCode() == 7);
    TS_REQUIRE(t, detail::ProcessTestAccess::waitpidReapCount(*proc) == 1);

    std::string content;
    {
        std::ifstream in(outFile);
        content.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    TS_REQUIRE(t, content.find("ARGC=3\n") != std::string::npos);
    TS_REQUIRE(t, content.find("ARG[0]=\n") != std::string::npos);
    TS_REQUIRE(t, content.find("ARG[1]=hello world\n") != std::string::npos);
    TS_REQUIRE(t, content.find("ARG[2]=\"quoted 'arg'\"\n") != std::string::npos);
    TS_REQUIRE(t, content.find("TS_ENV_A=val_replace\n") != std::string::npos);
    TS_REQUIRE(t, content.find("HAS_PATH=0\n") != std::string::npos);

    // Empty environment via Replace({}) must ALSO produce empty env, NEVER inherit!
    std::filesystem::remove(outFile);
    ProcessStartOptions emptyRep;
    emptyRep.setExecutable(self)
        .addArgument("--child")
        .addArgument("dump_args_env")
        .addArgument(outFile.string())
        .inheritWorkingDirectory()
        .replaceEnvironment({});
    auto procEmpty = Process::start(emptyRep);
    TS_REQUIRE(t, procEmpty.has_value());
    TS_REQUIRE(t, procEmpty->wait(std::chrono::steady_clock::now() + std::chrono::seconds(5)).has_value());
    std::string content2;
    {
        std::ifstream in2(outFile);
        content2.assign((std::istreambuf_iterator<char>(in2)), std::istreambuf_iterator<char>());
    }
    TS_REQUIRE(t, content2.find("HAS_PATH=0\n") != std::string::npos);
    std::filesystem::remove(outFile);
}

void testPostCreateFailureTimeoutAndTakeover(TianShu::TestSupport::TestCounter& t, const std::filesystem::path& self)
{
    ProcessStartOptions opts;
    opts.setExecutable(self)
        .addArgument("--child")
        .addArgument("sleep_ms")
        .addArgument("120")
        .inheritWorkingDirectory()
        .inheritEnvironment();

    // PAL06: Post-create parent initialization failure STILL returns live Process owner with wait rights!
    auto proc = detail::ProcessTestAccess::startWithPostCreateParentFailure(opts);
    TS_REQUIRE(t, proc.has_value());
    TS_REQUIRE(t, proc->parentInitStatus() == ParentInitStatus::Failed);
    TS_REQUIRE(t, proc->parentInitError().has_value());
    TS_REQUIRE(t, proc->ownsWaitResponsibility());

    // Wait timeout preserves wait ownership without killing child!
    const auto timed = proc->wait(std::chrono::steady_clock::now() + std::chrono::milliseconds(15));
    TS_REQUIRE(t, !timed.has_value() && timed.error().code == ProcessWaitErrc::TimedOut);
    TS_REQUIRE(t, proc->ownsWaitResponsibility());

    // Rejected handoff preserves original owner's wait responsibility!
    const auto rej = proc->handoff([](Process&&) { return false; });
    TS_REQUIRE(t, !rej.has_value());
    TS_REQUIRE(t, proc->takeoverStatus() == TakeoverStatus::Owned);
    TS_REQUIRE(t, proc->ownsWaitResponsibility());

    // Accepted handoff transfers unique wait responsibility to receiver!
    std::optional<Process> adopted;
    const auto acc = proc->handoff([&](Process&& p) {
        adopted.emplace(std::move(p));
        return true;
    });
    TS_REQUIRE(t, acc.has_value());
    TS_REQUIRE(t, proc->takeoverStatus() == TakeoverStatus::HandedOff);
    TS_REQUIRE(t, !proc->ownsWaitResponsibility());
    TS_REQUIRE(t, proc->tryWait().error().code == ProcessWaitErrc::HandedOff);

    TS_REQUIRE(t, adopted.has_value() && adopted->ownsWaitResponsibility());
    const auto done = adopted->wait(std::chrono::steady_clock::now() + std::chrono::seconds(5));
    TS_REQUIRE(t, done.has_value() && done->kind() == ProcessExitKind::Exited && done->exitCode() == 11);
    TS_REQUIRE(t, detail::ProcessTestAccess::waitpidReapCount(*adopted) == 1);
}

} // namespace

int main(int argc, char** argv)
{
    if (argc >= 3 && std::string(argv[1]) == "--child") {
        return runChildHelper(argc, argv);
    }
    const auto self = std::filesystem::canonical(argv[0]);
    TianShu::TestSupport::TestCounter t;
    testPreCreateValidationAndRejection(t, self);
    testArgvVerbatimAndEnvPolicies(t, self);
    testPostCreateFailureTimeoutAndTakeover(t, self);
    return t.finish("C28.Process");
}
