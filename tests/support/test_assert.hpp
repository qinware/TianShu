#ifndef TIANSHU_TESTS_SUPPORT_TEST_ASSERT_HPP
#define TIANSHU_TESTS_SUPPORT_TEST_ASSERT_HPP

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string_view>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace TianShu::TestSupport {

[[nodiscard]] inline std::uint64_t currentProcessId() noexcept
{
#if defined(_WIN32)
    return static_cast<std::uint64_t>(::_getpid());
#else
    return static_cast<std::uint64_t>(::getpid());
#endif
}

// Rebinds `to` to the file currently at `from` using POSIX replace semantics so
// tests can verify open-handle identity stability on Windows NTFS even when `to` is open.
inline bool rebindPathForTest(
    const std::filesystem::path& from, const std::filesystem::path& to) noexcept
{
#if defined(_WIN32)
    HANDLE h = ::CreateFileW(
        from.c_str(),
        DELETE | SYNCHRONIZE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS,
        nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    try {
        const std::wstring targetW = std::filesystem::absolute(to).native();
        const std::size_t nameBytes = targetW.size() * sizeof(wchar_t);
        const std::size_t allocBytes = sizeof(FILE_RENAME_INFO) + nameBytes + sizeof(wchar_t);
        std::vector<std::byte> storage(allocBytes, std::byte{0});
        auto* info = reinterpret_cast<FILE_RENAME_INFO*>(storage.data());
        info->Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
        info->RootDirectory = nullptr;
        info->FileNameLength = static_cast<DWORD>(nameBytes);
        std::memcpy(info->FileName, targetW.data(), nameBytes);
        const BOOL ok = ::SetFileInformationByHandle(
            h, FileRenameInfoEx, info, static_cast<DWORD>(allocBytes));
        ::CloseHandle(h);
        return ok != FALSE;
    } catch (...) {
        ::CloseHandle(h);
        return false;
    }
#else
    std::error_code ec;
    std::filesystem::rename(from, to, ec);
    return !ec;
#endif
}

struct TestCounter
{
    std::atomic<int> passed{0};
    std::atomic<int> failed{0};

    TestCounter() noexcept
    {
#if defined(_WIN32)
        ::_set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
        ::SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
    }

    void check(bool condition, std::string_view expr, const char* file, int line) noexcept
    {
        if (condition) {
            passed.fetch_add(1, std::memory_order_relaxed);
        } else {
            failed.fetch_add(1, std::memory_order_relaxed);
            std::fprintf(stderr, "[FAIL] %s:%d: %.*s\n",
                file, line, static_cast<int>(expr.size()), expr.data());
        }
    }

    [[nodiscard]] int finish(std::string_view suiteName) const noexcept
    {
        const int p = passed.load(std::memory_order_relaxed);
        const int f = failed.load(std::memory_order_relaxed);
        std::printf("[%s] %.*s: passed=%d failed=%d\n",
            f == 0 ? "PASS" : "FAIL",
            static_cast<int>(suiteName.size()), suiteName.data(),
            p, f);
        return f == 0 ? 0 : 1;
    }
};

} // namespace TianShu::TestSupport

#define TS_CHECK(counter, expr) (counter).check(static_cast<bool>(expr), #expr, __FILE__, __LINE__)
#define TS_REQUIRE(counter, expr)                                                                  \
    do {                                                                                           \
        const bool ts_req_ok_ = static_cast<bool>(expr);                                           \
        (counter).check(ts_req_ok_, #expr, __FILE__, __LINE__);                                    \
        if (!ts_req_ok_) {                                                                         \
            return;                                                                                \
        }                                                                                          \
    } while (false)

#endif
