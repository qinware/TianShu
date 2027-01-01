#include <tianshu/io/files.hpp>
#include "../src/platform/files/files_internal.hpp"
#include "test_assert.hpp"

#include <array>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

using namespace TianShu::IO;
using TianShu::TestSupport::TestCounter;

std::atomic<int> g_closeHookCalls{0};

int failingConsumingCloseHook(detail::NativeFileHandle fd) noexcept
{
    g_closeHookCalls.fetch_add(1, std::memory_order_relaxed);
#if defined(_WIN32)
    (void)::CloseHandle(reinterpret_cast<HANDLE>(fd));
#else
    (void)::close(fd);
#endif
    errno = EIO;
    return -1;
}

std::filesystem::path makeTempDir(const char* name)
{
    const auto dir = std::filesystem::temp_directory_path() /
        (std::string("tianshu_test_") + name + "_" + std::to_string(TianShu::TestSupport::currentProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

void writeFileText(const std::filesystem::path& p, const std::string& content)
{
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
}

void testPathValidationAndIdentityRebind(TestCounter& t)
{
    const auto dir = makeTempDir("c05_files");
    const auto pathA = dir / "file_a.bin";
    const auto pathB = dir / "file_b.bin";
    writeFileText(pathA, "AAAA_ORIGINAL");
    writeFileText(pathB, "BBBB_REPLACED");

    // Embedded NUL in path rejected BEFORE syscall
    std::string badStr = (dir / "bad").string();
    badStr.push_back('\0');
    badStr += "tail";
    auto badRes = File::open(std::filesystem::path{badStr});
    TS_CHECK(t, !badRes && badRes.error().code == FileErrc::InvalidPath);

    // Open A, capture identity, then rebind pathA -> pathB
    auto fileA = File::open(pathA, {FileAccessMode::ReadOnly, FileCreationMode::OpenExisting});
    TS_REQUIRE(t, fileA.has_value());
    const auto idA = fileA->identity();
    TS_REQUIRE(t, idA.has_value() && idA->isValid());

    TS_REQUIRE(t, TianShu::TestSupport::rebindPathForTest(pathB, pathA));

    // Original opened File STILL reads A (not B!)
    std::array<std::byte, 13> buf{};
    auto rA = fileA->readAt(0, buf);
    TS_REQUIRE(t, rA.has_value() && rA->count == 13);
    TS_CHECK(t, std::memcmp(buf.data(), "AAAA_ORIGINAL", 13) == 0);

    // openVerified with TruncateExisting against rebound pathA (now B) MUST reject & NOT truncate B!
    auto verFail = File::openVerified(
        pathA, *fileA, {FileAccessMode::ReadWrite, FileCreationMode::TruncateExisting});
    TS_CHECK(t, !verFail && verFail.error().code == FileErrc::IdentityMismatch);
    TS_CHECK(t, std::filesystem::file_size(pathA) == 13); // B was NOT truncated!

    // Opening pathA by name opens B with a different identity
    auto fileB = File::open(pathA);
    TS_REQUIRE(t, fileB.has_value());
    const auto idB = fileB->identity();
    TS_REQUIRE(t, idB.has_value() && idA->compatibleDomain(*idB) && !(*idA == *idB));

    // Concurrent positional pread does not mix offsets
    std::atomic<bool> concurrentOk{true};
    std::jthread t1([&] {
        std::array<std::byte, 4> b{};
        for (int i = 0; i < 200; ++i) {
            auto r = fileA->readAt(0, b);
            if (!r || r->count != 4 || std::memcmp(b.data(), "AAAA", 4) != 0) {
                concurrentOk.store(false);
            }
        }
    });
    std::jthread t2([&] {
        std::array<std::byte, 8> b{};
        for (int i = 0; i < 200; ++i) {
            auto r = fileA->readAt(5, b);
            if (!r || r->count != 8 || std::memcmp(b.data(), "ORIGINAL", 8) != 0) {
                concurrentOk.store(false);
            }
        }
    });
    t1.join();
    t2.join();
    TS_CHECK(t, concurrentOk.load());

    TS_CHECK(t, fileA->close().ok());
    TS_CHECK(t, fileB->close().ok());
    std::filesystem::remove_all(dir);
}

void testObservationBindingAndConsumedClose(TestCounter& t)
{
    const auto dir = makeTempDir("c05_m10");
    const auto path = dir / "obs.bin";
    writeFileText(path, "VERSION_1");

    // M10: single bound observation on File control state, second bind rejected without overwrite
    {
        auto f = File::open(path, {FileAccessMode::ReadWrite, FileCreationMode::OpenExisting});
        TS_REQUIRE(t, f.has_value());
        auto ev1 = f->bindPublicationObservation();
        TS_REQUIRE(t, ev1.has_value() && ev1->isValid());

        auto ev2 = f->bindPublicationObservation();
        TS_CHECK(t, !ev2 && ev2.error().code == FileErrc::ObservationAlreadyBound);

        // Close while observation bound returns inUse / StillOwned without consuming fd
        auto busyClose = f->close();
        TS_CHECK(t, busyClose.inUse() && busyClose.disposition() == HandleDisposition::StillOwned && f->isOpen());

        // Read-only recheck passes without consuming observation
        auto rec1 = f->recheckPublicationObservation();
        TS_CHECK(t, rec1.has_value() && *rec1 && f->hasBoundPublicationObservation());

        // Mutate file content -> recheck detects change while still preserving original bound evidence
        const char* patch = "VERSION_2_LONGER";
        auto w = f->writeAt(0, std::as_bytes(std::span{patch, std::strlen(patch)}));
        TS_CHECK(t, w.has_value() && w->accepted == std::strlen(patch));
        auto rec2 = f->recheckPublicationObservation();
        TS_CHECK(t, rec2.has_value() && !(*rec2));

        TS_CHECK(t, f->releasePublicationObservation().has_value());
        auto okClose = f->close();
        TS_CHECK(t, okClose.ok() && okClose.disposition() == HandleDisposition::Consumed && !f->isOpen());
    }

    // M10: close() reports error while native handle is consumed -> reused handle must NOT be closed on dtor!
    {
        g_closeHookCalls.store(0);
        auto fOld = File::open(path);
        TS_REQUIRE(t, fOld.has_value());
        const detail::NativeFileHandle oldFd = detail::FileInternalAccess::nativeFdForTest(*fOld);
        detail::FileInternalAccess::setCloseHookForTest(*fOld, &failingConsumingCloseHook);

        const auto closeRes = fOld->close();
        TS_CHECK(t, closeRes.disposition() == HandleDisposition::Consumed &&
            closeRes.error().has_value() && closeRes.error()->nativeCode == EIO);
        TS_CHECK(t, g_closeHookCalls.load() == 1);

        // Open new file which likely reuses old handle/fd
        auto fNew = File::open(path);
        TS_REQUIRE(t, fNew.has_value());
        const detail::NativeFileHandle newFd = detail::FileInternalAccess::nativeFdForTest(*fNew);
        TS_CHECK(t, oldFd != detail::kInvalidNativeFileHandle && newFd != detail::kInvalidNativeFileHandle);

        // Destroy fOld: must NOT invoke close again or corrupt fNew!
        {
            File dropOld = std::move(*fOld);
        }
        TS_CHECK(t, g_closeHookCalls.load() == 1);
        std::array<std::byte, 4> check{};
        TS_CHECK(t, fNew->readAt(0, check).has_value() && check.size() == 4);
    }

    // PAL02: permission denied on unreadable/locked file
#if defined(_WIN32)
    {
        const auto noPerm = dir / "noperm.bin";
        writeFileText(noPerm, "SECRET");
        // Exclusive non-shared handle denies concurrent read access (ERROR_SHARING_VIOLATION -> PermissionDenied)
        HANDLE lockH = ::CreateFileW(
            noPerm.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        TS_REQUIRE(t, lockH != INVALID_HANDLE_VALUE);
        auto denied = File::open(noPerm);
        TS_CHECK(t, !denied && denied.error().code == FileErrc::PermissionDenied);
        ::CloseHandle(lockH);
    }
#else
    if (::geteuid() != 0) {
        const auto noPerm = dir / "noperm.bin";
        writeFileText(noPerm, "SECRET");
        ::chmod(noPerm.c_str(), 0000);
        auto denied = File::open(noPerm);
        TS_CHECK(t, !denied && denied.error().code == FileErrc::PermissionDenied);
        ::chmod(noPerm.c_str(), 0644);
    }
#endif

    std::filesystem::remove_all(dir);
}

} // namespace

int main()
{
    TestCounter t;
    testPathValidationAndIdentityRebind(t);
    testObservationBindingAndConsumedClose(t);
    return t.finish("C05_IO_Files");
}
