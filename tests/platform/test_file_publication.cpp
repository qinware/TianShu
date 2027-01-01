#include <tianshu/io/file_publication.hpp>
#include "../src/platform/file_publication/file_publication_internal.hpp"
#include "test_assert.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

using namespace TianShu::IO;
using TianShu::TestSupport::TestCounter;

std::filesystem::path makeTempDir(const char* name)
{
    const auto dir = std::filesystem::temp_directory_path() /
        (std::string("tianshu_test_") + name + "_" + std::to_string(TianShu::TestSupport::currentProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    return dir;
}

std::string readText(const std::filesystem::path& p)
{
    std::ifstream ifs(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

void writeText(const std::filesystem::path& p, const std::string& content)
{
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
}

void testPAL04AndM10(TestCounter& t)
{
    const auto root = makeTempDir("c15_pub");
    const auto dirA = root / "dirA";
    const auto dirB = root / "dirB";
    std::filesystem::create_directories(dirA);
    std::filesystem::create_directories(dirB);

    // 1. CreateNew succeeds on new file, rejects AlreadyExists without overwriting existing file!
    {
        const auto target = dirA / "doc.txt";
        auto pub1 = FilePublication::create(target, {PublicationPolicy::CreateNew});
        TS_REQUIRE(t, pub1.has_value());
        TS_CHECK(t, pub1->writeBytes(std::as_bytes(std::span{"FIRST", 5})).has_value());
        TS_CHECK(t, pub1->finishWrite().has_value());
        TS_CHECK(t, pub1->verify().status() == PublicationStatus::ReadyToCommit);
        const auto r1 = pub1->commit();
        TS_CHECK(t, r1.status() == PublicationStatus::Committed && r1.durability() == PublicationDurability::Confirmed);
        TS_CHECK(t, readText(target) == "FIRST");

        auto pub2 = FilePublication::create(target, {PublicationPolicy::CreateNew});
        TS_REQUIRE(t, pub2.has_value());
        TS_CHECK(t, pub2->writeBytes(std::as_bytes(std::span{"SECOND", 6})).has_value());
        TS_CHECK(t, pub2->finishWrite().has_value());
        TS_CHECK(t, pub2->verify().status() == PublicationStatus::ReadyToCommit);
        const auto r2 = pub2->commit();
        TS_CHECK(t, r2.status() == PublicationStatus::NotCommitted && r2.error() == PublicationErrc::AlreadyExists);
        TS_CHECK(t, readText(target) == "FIRST");
    }

    // 2. PAL04: Parent directory path rebound AFTER staging created -> commit targets ORIGINAL pinned dir, NOT new dir!
    {
        const auto pathInOrig = dirA / "pinned.txt";
        auto pub = FilePublication::create(pathInOrig, {PublicationPolicy::Replace});
        TS_REQUIRE(t, pub.has_value());
        TS_CHECK(t, pub->writeBytes(std::as_bytes(std::span{"PINNED_OK", 9})).has_value());
        TS_CHECK(t, pub->finishWrite().has_value());
        TS_CHECK(t, pub->verify().status() == PublicationStatus::ReadyToCommit);

        // Move dirA -> dirA_moved and move dirB -> dirA (path "dirA" now refers to a completely different directory!)
        const auto dirAMoved = root / "dirA_moved";
        std::filesystem::rename(dirA, dirAMoved);
        std::filesystem::rename(dirB, dirA);

        const auto r = pub->commit();
        TS_CHECK(t, r.status() == PublicationStatus::Committed);
        // Must have published inside dirAMoved (the original pinned dirfd), NOT the newly bound dirA!
        TS_CHECK(t, std::filesystem::exists(dirAMoved / "pinned.txt") && readText(dirAMoved / "pinned.txt") == "PINNED_OK");
        TS_CHECK(t, !std::filesystem::exists(dirA / "pinned.txt"));

        // Restore directories for remaining tests
        std::filesystem::rename(dirA, dirB);
        std::filesystem::rename(dirAMoved, dirA);
    }

    // 3. PAL04: Staging filename rebound to another object T after verify -> MUST NOT publish T or unlink T!
    {
        const auto target = dirA / "keep_orig.txt";
        writeText(target, "ORIG_TARGET");
        auto pub = FilePublication::create(target, {PublicationPolicy::Replace});
        TS_REQUIRE(t, pub.has_value());
        TS_CHECK(t, pub->writeBytes(std::as_bytes(std::span{"STAGED_S", 8})).has_value());
        TS_CHECK(t, pub->finishWrite().has_value());
        TS_CHECK(t, pub->verify().status() == PublicationStatus::ReadyToCommit);

        // Attacker / concurrent actor replaces staging name with distinct file T!
        const auto stageName = detail::FilePublicationInternalAccess::stagingNameForTest(*pub);
        const auto stagePath = dirA / stageName;
        const auto rogueTmp = dirA / "rogue_T.txt";
        writeText(rogueTmp, "ROGUE_T_DO_NOT_PUBLISH_OR_DELETE");
        TS_REQUIRE(t, TianShu::TestSupport::rebindPathForTest(rogueTmp, stagePath));

        const auto cr = pub->commit();
        TS_CHECK(t, cr.status() == PublicationStatus::NotCommitted &&
            cr.error() == PublicationErrc::StagingReplaced &&
            cr.cleanup() == PublicationCleanup::OwnershipUncertain);
        TS_CHECK(t, readText(target) == "ORIG_TARGET"); // T was NOT published!
        TS_CHECK(t, std::filesystem::exists(stagePath) && readText(stagePath) == "ROGUE_T_DO_NOT_PUBLISH_OR_DELETE"); // T was NOT deleted!
    }

    // 4. PAL04: Committed + directory fsync fails -> Committed & DurabilityUnconfirmed (NOT NotCommitted!)
    {
        const auto target = dirA / "dur_unconf.txt";
        auto pub = FilePublication::create(target, {PublicationPolicy::Replace});
        TS_REQUIRE(t, pub.has_value());
        detail::PublicationFaultHooks hooks{};
        hooks.failDirSync = true;
        detail::FilePublicationInternalAccess::setFaultHooksForTest(*pub, &hooks);
        TS_CHECK(t, pub->writeBytes(std::as_bytes(std::span{"PUBLISHED", 9})).has_value());
        TS_CHECK(t, pub->finishWrite().has_value());
        TS_CHECK(t, pub->verify().status() == PublicationStatus::ReadyToCommit);
        const auto r = pub->commit();
        TS_CHECK(t, r.status() == PublicationStatus::Committed &&
            r.durability() == PublicationDurability::Unconfirmed &&
            r.durabilityNativeCode().has_value() &&
            readText(target) == "PUBLISHED");
    }

    // 5. PAL04: Lost receipt -> Unresolved -> reconcile confirms Committed without second rename!
    {
        const auto target = dirA / "lost_receipt.txt";
        auto pub = FilePublication::create(target, {PublicationPolicy::Replace});
        TS_REQUIRE(t, pub.has_value());
        detail::PublicationFaultHooks hooks{};
        hooks.loseReceiptAfterRename = true;
        detail::FilePublicationInternalAccess::setFaultHooksForTest(*pub, &hooks);
        TS_CHECK(t, pub->writeBytes(std::as_bytes(std::span{"ONCE_ONLY", 9})).has_value());
        TS_CHECK(t, pub->finishWrite().has_value());
        TS_CHECK(t, pub->verify().status() == PublicationStatus::ReadyToCommit);
        const auto r1 = pub->commit();
        TS_CHECK(t, r1.status() == PublicationStatus::Unresolved && r1.error() == PublicationErrc::ReceiptLost);
        TS_CHECK(t, pub->abandon().rejected());
        const auto r2 = pub->reconcile();
        TS_CHECK(t, r2.status() == PublicationStatus::Committed && hooks.renameCalls == 1);
    }

    // 6. PAL04 / M10: ReplacePriorReadVersion checks prior bound File evidence!
    // (a) Target changed from A -> B before commit => VersionConflict (never overwrites B!)
    // (b) Target unchanged on standard Linux VFS (no atomic version-CAS rename) => CapabilityUnsupported!
    {
        const auto target = dirA / "cond.txt";
        writeText(target, "VERSION_A");
        auto fileA = File::open(target);
        TS_REQUIRE(t, fileA.has_value());
        auto ev = fileA->bindPublicationObservation();
        TS_REQUIRE(t, ev.has_value());

        // Creating path-only ReplacePriorReadVersion without File& MUST be rejected!
        auto noFile = FilePublication::create(target, {PublicationPolicy::ReplacePriorReadVersion});
        TS_CHECK(t, !noFile && noFile.error() == PublicationErrc::EvidenceMissing);

        // Bind to fileA, then external writer replaces target with B before commit -> VersionConflict!
        {
            auto pub = FilePublication::createForPriorRead(target, *fileA);
            TS_REQUIRE(t, pub.has_value());
            TS_CHECK(t, pub->writeBytes(std::as_bytes(std::span{"FROM_A", 6})).has_value());
            TS_CHECK(t, pub->finishWrite().has_value());
            TS_CHECK(t, pub->verify().status() == PublicationStatus::ReadyToCommit);

            const auto tmpB = dirA / "ext_b.txt";
            writeText(tmpB, "VERSION_B_NEW");
            TS_REQUIRE(t, TianShu::TestSupport::rebindPathForTest(tmpB, target));

            const auto cr = pub->commit();
            TS_CHECK(t, cr.status() == PublicationStatus::NotCommitted &&
                cr.error() == PublicationErrc::VersionConflict &&
                readText(target) == "VERSION_B_NEW");
        }

        // Unchanged target on real Linux VFS without atomic CAS rename -> honest CapabilityUnsupported!
        auto fileB = File::open(target);
        TS_REQUIRE(t, fileB.has_value());
        TS_REQUIRE(t, fileB->bindPublicationObservation().has_value());
        {
            auto pub = FilePublication::createForPriorRead(target, *fileB);
            TS_REQUIRE(t, pub.has_value());
            TS_CHECK(t, pub->writeBytes(std::as_bytes(std::span{"TRY_CAS", 7})).has_value());
            TS_CHECK(t, pub->finishWrite().has_value());
            TS_CHECK(t, pub->verify().status() == PublicationStatus::ReadyToCommit);
            const auto cr = pub->commit();
            TS_CHECK(t, cr.status() == PublicationStatus::NotCommitted &&
                cr.error() == PublicationErrc::CapabilityUnsupported &&
                readText(target) == "VERSION_B_NEW");
        }
        TS_CHECK(t, fileA->releasePublicationObservation().has_value());
        TS_CHECK(t, fileB->releasePublicationObservation().has_value());
    }

    // 7. Pending record capacity limit enforced before side effects
    {
        detail::FilePublicationInternalAccess::setActivePendingRecordsForTest(2);
        auto lim = FilePublication::create(dirA / "over_limit.txt", {PublicationPolicy::CreateNew, 2});
        TS_CHECK(t, !lim && lim.error() == PublicationErrc::PendingLimitReached);
        detail::FilePublicationInternalAccess::setActivePendingRecordsForTest(0);
    }

    std::filesystem::remove_all(root);
}

} // namespace

int main()
{
    TestCounter t;
    testPAL04AndM10(t);
    return t.finish("C15_IO_FilePublication");
}
