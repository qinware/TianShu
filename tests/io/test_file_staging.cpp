#include <tianshu/io/file_staging.hpp>
#include "test_assert.hpp"

#include <filesystem>
#include <fstream>
#include <string>

namespace {

using namespace TianShu::IO;
using TianShu::TestSupport::TestCounter;

std::string readText(const std::filesystem::path& p)
{
    std::ifstream ifs(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

void testA09M04X06PAL04(TestCounter& t)
{
    const auto dir = std::filesystem::temp_directory_path() /
        ("tianshu_test_c16_" + std::to_string(TianShu::TestSupport::currentProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    // A09: path-only FileStaging rejects ReplacePriorReadVersion BEFORE creating any staging file!
    {
        auto rej = FileStaging::create(dir / "prior.txt", FileStagingPolicy::ReplacePriorReadVersion);
        TS_CHECK(t, !rej && rej.error() == FileStagingCreateErrc::PriorReadRequiresFileHandle);
        TS_CHECK(t, std::filesystem::is_empty(dir));
    }

    // Happy path: CreateNew via generic Staging protocol without ever naming File or FilePublication!
    {
        const auto target = dir / "created.txt";
        auto st = FileStaging::create(target, FileStagingPolicy::CreateNew);
        TS_REQUIRE(t, st.has_value());

        auto writerFn = [](FileStagingWriter& w) -> bool {
            const auto data = std::as_bytes(std::span{"STAGED_BY_NAME", 14});
            return write_all(w, data).has_value() && w.finish().has_value();
        };
        TS_CHECK(t, (*st)->withWriter(writerFn).state() == StagingState::PendingVerify);
        TS_CHECK(t, (*st)->verify().state() == StagingState::ReadyToCommit);
        const auto cr = (*st)->commit();
        TS_CHECK(t, cr.state() == StagingState::Committed && cr.durability() == DurabilityStatus::Confirmed);
        TS_CHECK(t, readText(target) == "STAGED_BY_NAME");

        // Repeat commit rejected without altering committed receipt
        const auto rDup = (*st)->commit();
        TS_CHECK(t, rDup.state() == StagingState::Committed && rDup.rejection() == StagingFailureReason::InvalidState);
    }

    // Rebinding parent directory after staging created still commits into original directory (PAL04)
    {
        const auto dirOrig = dir / "orig";
        const auto dirOther = dir / "other";
        std::filesystem::create_directories(dirOrig);
        std::filesystem::create_directories(dirOther);

        auto st = FileStaging::create(dirOrig / "safe.txt", FileStagingPolicy::Replace);
        TS_REQUIRE(t, st.has_value());
        auto writerFn = [](FileStagingWriter& w) -> bool {
            return write_all(w, std::as_bytes(std::span{"OK", 2})).has_value() && w.finish().has_value();
        };
        TS_CHECK(t, (*st)->withWriter(writerFn).state() == StagingState::PendingVerify);
        TS_CHECK(t, (*st)->verify().state() == StagingState::ReadyToCommit);

        const auto dirMoved = dir / "orig_moved";
        std::filesystem::rename(dirOrig, dirMoved);
        std::filesystem::rename(dirOther, dirOrig);

        TS_CHECK(t, (*st)->commit().state() == StagingState::Committed);
        TS_CHECK(t, readText(dirMoved / "safe.txt") == "OK");
        TS_CHECK(t, !std::filesystem::exists(dirOrig / "safe.txt"));
    }

    // Abandon before verify leaves target untouched and cleans staging file
    {
        const auto target = dir / "abandoned.txt";
        auto st = FileStaging::create(target, FileStagingPolicy::CreateNew);
        TS_REQUIRE(t, st.has_value());
        auto writerFn = [](FileStagingWriter& w) -> bool {
            (void)write_all(w, std::as_bytes(std::span{"PARTIAL", 7}));
            return false; // abort without finishing
        };
        const auto r = (*st)->withWriter(writerFn);
        TS_CHECK(t, r.state() == StagingState::Abandoned && r.cleanup() == CleanupStatus::Completed);
        TS_CHECK(t, !std::filesystem::exists(target));
    }

    std::filesystem::remove_all(dir);
}

} // namespace

int main()
{
    TestCounter t;
    testA09M04X06PAL04(t);
    return t.finish("C16_IO_FileStaging");
}
