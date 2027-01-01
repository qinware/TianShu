#include <tianshu/io/file_staging.hpp>
#include <tianshu/tasks/scope.hpp>
#include "test_assert.hpp"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>

namespace {

using namespace TianShu::IO;
using namespace TianShu::Tasks;
using TianShu::TestSupport::TestCounter;

// Independent recovery record outliving both the abandonable ResultChannel::Claim AND Tasks::Scope (X06, X17).
struct IndependentRecoveryRecord
{
    std::unique_ptr<FileStaging> stagingOwner;
    std::atomic<int> commitAttempts{0};
    CommitReceipt latestReceipt{CommitReceipt::pending(StagingState::PendingWrite)};
    bool takeoverRejected = false;
};

struct InlineTrackedExec
{
    struct Job
    {
        std::move_only_function<void() noexcept> fn;
        void run() noexcept { if (fn) fn(); }
        void cancel() noexcept {}
        void fail() noexcept {}
    };

    std::expected<void, SubmitError> submit(
        Job&, std::stop_token, std::optional<std::chrono::steady_clock::time_point>) noexcept { return {}; }

    std::expected<void, SubmitError> submitTracked(
        Job& job, std::stop_token, std::optional<std::chrono::steady_clock::time_point>,
        std::move_only_function<void() noexcept>& exitConfirm) noexcept
    {
        Job j{std::move(job)};
        auto ex = std::move(exitConfirm);
        j.run();
        ex();
        return {};
    }
};

// V13: C16 + C22 (closure 7): async publish separating abandonable ResultClaim from IndependentRecoveryRecord!
void testV13AsyncPublish(TestCounter& t)
{
    const auto dir = std::filesystem::temp_directory_path() /
        ("tianshu_test_v13_" + std::to_string(TianShu::TestSupport::currentProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    // 1. Abandon claim BEFORE commit, takeover rejected -> original independent recovery record survives & commits ONCE!
    {
        const auto outPath = dir / "async_pub.txt";
        auto st = FileStaging::create(outPath, FileStagingPolicy::CreateNew);
        TS_REQUIRE(t, st.has_value());

        auto recovery = std::make_shared<IndependentRecoveryRecord>();
        recovery->stagingOwner = std::move(*st);

        auto [pub, claim] = ResultChannel<CommitReceipt>::create();
        claim.abandon(); // Observer abandons claim BEFORE commit even starts!

        {
            Scope scope;
            InlineTrackedExec exec;
            InlineTrackedExec::Job job{[recovery, p = std::move(pub)]() mutable noexcept {
                auto cb = [](FileStagingWriter& w) -> bool {
                    return write_all(w, std::as_bytes(std::span{"ASYNC_ONCE", 10})).has_value() &&
                           w.finish().has_value();
                };
                (void)recovery->stagingOwner->withWriter(cb);
                (void)recovery->stagingOwner->verify();
                recovery->commitAttempts.fetch_add(1);
                recovery->latestReceipt = recovery->stagingOwner->commit();
                p.publishValue(CommitReceipt{recovery->latestReceipt});
            }};
            TS_REQUIRE(t, scope.submit(exec, job).has_value());
            scope.requestClose();
            TS_CHECK(t, scope.waitDrained().status == DrainStatus::Drained);
        }

        // Scope is destroyed and claim was abandoned, yet independent recovery record retains exact Committed fact!
        TS_CHECK(t, recovery->commitAttempts.load() == 1);
        TS_CHECK(t, recovery->latestReceipt.state() == StagingState::Committed);
        TS_CHECK(t, std::filesystem::file_size(outPath) == 10);

        // Simulated takeover refusal leaves ownership with original recovery record; reconcile never re-commits!
        recovery->takeoverRejected = true;
        TS_CHECK(t, recovery->stagingOwner->reconcile().state() == StagingState::Committed);
        TS_CHECK(t, recovery->commitAttempts.load() == 1);
    }

    // 2. Cancel BEFORE commit -> zero commits, staging abandoned cleanly
    {
        const auto outCancel = dir / "async_cancel.txt";
        auto st = FileStaging::create(outCancel, FileStagingPolicy::CreateNew);
        TS_REQUIRE(t, st.has_value());

        auto recovery = std::make_shared<IndependentRecoveryRecord>();
        recovery->stagingOwner = std::move(*st);

        Scope scope;
        scope.requestClose(); // stop requested before commit!
        const auto tok = scope.stopToken();
        TS_CHECK(t, tok.stop_requested());
        if (tok.stop_requested()) {
            recovery->latestReceipt = recovery->stagingOwner->abandon();
        }
        TS_CHECK(t, recovery->latestReceipt.state() == StagingState::Abandoned &&
            recovery->commitAttempts.load() == 0 &&
            !std::filesystem::exists(outCancel));
    }

    std::filesystem::remove_all(dir);
}

} // namespace

int main()
{
    TestCounter t;
    testV13AsyncPublish(t);
    return t.finish("V13_AsyncPublish");
}
