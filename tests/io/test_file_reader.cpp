#include <tianshu/io/file_reader.hpp>
#include "test_assert.hpp"

#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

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

// A08: FileIdentity is intentionally absent when including only <tianshu/io/file_reader.hpp>
// (verified as a compile-fail check in consumer isolation tests).

std::filesystem::path makeTempDir(const char* name)
{
    const auto dir = std::filesystem::temp_directory_path() /
        (std::string("tianshu_test_") + name + "_" + std::to_string(TianShu::TestSupport::currentProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

void writeText(const std::filesystem::path& p, const std::string& content)
{
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
}

void testFileReaderOpenRebindAndClose(TestCounter& t)
{
    const auto dir = makeTempDir("c06_filereader");
    const auto pathA = dir / "target.txt";
    const auto pathB = dir / "other.txt";
    writeText(pathA, "HELLO_A");
    writeText(pathB, "WORLD_B");

    // Open by name succeeds and reads A
    auto reader = FileReader::open(pathA);
    TS_REQUIRE(t, reader.has_value() && reader->isOpen());

    // Rebind pathA to pathB after opening: reader STILL reads original object A!
    TS_REQUIRE(t, TianShu::TestSupport::rebindPathForTest(pathB, pathA));

    std::array<std::byte, 7> buf{};
    TS_CHECK(t, read_exact(*reader, 0, buf).has_value());
    TS_CHECK(t, std::memcmp(buf.data(), "HELLO_A", 7) == 0);

    // Incomplete read at offset 5 for 4 bytes reports Incomplete
    std::array<std::byte, 4> shortBuf{};
    auto inc = read_exact(*reader, 5, shortBuf);
    TS_CHECK(t, !inc && inc.error().code == ReadErrc::Incomplete);

    // Close prevents subsequent reads
    reader->close();
    TS_CHECK(t, !reader->isOpen());
    auto afterClose = read_exact(*reader, 0, buf);
    TS_CHECK(t, !afterClose && afterClose.error().code == ReadErrc::SourceFailure);

    // Opening missing file reports NotFound
    auto missing = FileReader::open(dir / "does_not_exist.txt");
    TS_CHECK(t, !missing && missing.error().code == FileReaderOpenErrc::NotFound);

    // Opening unreadable/locked file reports PermissionDenied
#if defined(_WIN32)
    {
        const auto secret = dir / "denied.txt";
        writeText(secret, "NOPE");
        HANDLE lockH = ::CreateFileW(
            secret.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        TS_REQUIRE(t, lockH != INVALID_HANDLE_VALUE);
        auto denied = FileReader::open(secret);
        TS_CHECK(t, !denied && denied.error().code == FileReaderOpenErrc::PermissionDenied);
        ::CloseHandle(lockH);
    }
#else
    if (::geteuid() != 0) {
        const auto secret = dir / "denied.txt";
        writeText(secret, "NOPE");
        ::chmod(secret.c_str(), 0000);
        auto denied = FileReader::open(secret);
        TS_CHECK(t, !denied && denied.error().code == FileReaderOpenErrc::PermissionDenied);
        ::chmod(secret.c_str(), 0644);
    }
#endif

    std::filesystem::remove_all(dir);
}

} // namespace

int main()
{
    TestCounter t;
    testFileReaderOpenRebindAndClose(t);
    return t.finish("C06_IO_FileReader");
}
