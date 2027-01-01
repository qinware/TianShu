#include <tianshu/io/file_staging.hpp>
#include <tianshu/io/staging.hpp>
#include "test_assert.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using namespace TianShu::IO;
using TianShu::TestSupport::TestCounter;

// Same generic publish operation runs identically on BOTH in-memory Staging (CASE1) and FileStaging (CASE2)!
template<Staging S>
CommitReceipt runGenericPublish(S& staging, std::span<const std::byte> payload, bool failBeforeFinish) noexcept
{
    auto cb = [&](auto& w) -> bool {
        if (!write_all(w, payload).has_value()) {
            return false;
        }
        if (failBeforeFinish) {
            return false;
        }
        return w.finish().has_value();
    };
    const auto r1 = staging.withWriter(cb);
    if (r1.state() != StagingState::PendingVerify) {
        return r1;
    }
    const auto r2 = staging.verify();
    if (r2.state() != StagingState::ReadyToCommit) {
        return r2;
    }
    return staging.commit();
}

// CASE1: non-file memory staging
class SimpleMemStaging
{
public:
    struct W
    {
        SimpleMemStaging* self = nullptr;
        bool open = false;
        bool fin = false;
        std::expected<std::size_t, WriteError> write(std::span<const std::byte> s) noexcept
        {
            if (!open || fin) return std::unexpected(WriteError::closed());
            self->buf.insert(self->buf.end(), s.begin(), s.end());
            return s.size();
        }
        std::expected<void, WriteError> finish() noexcept
        {
            if (fin) return {};
            if (!open) return std::unexpected(WriteError::closed());
            fin = true;
            return {};
        }
    };

    SimpleMemStaging() noexcept : m_w{this, false, false}, m_r(CommitReceipt::pending(StagingState::PendingWrite)) {}
    SimpleMemStaging(const SimpleMemStaging&) = delete;
    SimpleMemStaging(SimpleMemStaging&&) = delete;

    std::vector<std::byte> buf;
    std::vector<std::byte> target;

    template<class Fn>
    CommitReceipt withWriter(Fn& fn) noexcept
    {
        if (m_r.state() != StagingState::PendingWrite) {
            return CommitReceipt::rejected(m_r, StagingFailureReason::InvalidState);
        }
        m_w.open = true;
        bool ok = false;
        try { ok = fn(m_w); } catch (...) { ok = false; }
        m_w.open = false;
        if (!ok || !m_w.fin) {
            buf.clear();
            m_r = CommitReceipt::abandoned(StagingFailure{StagingFailureReason::CallerAbandoned}, CleanupStatus::Completed);
            return m_r;
        }
        m_r = CommitReceipt::pending(StagingState::PendingVerify);
        return m_r;
    }
    CommitReceipt verify() noexcept
    {
        if (m_r.state() != StagingState::PendingVerify) return CommitReceipt::rejected(m_r, StagingFailureReason::InvalidState);
        m_r = CommitReceipt::pending(StagingState::ReadyToCommit);
        return m_r;
    }
    CommitReceipt commit() noexcept
    {
        if (m_r.state() != StagingState::ReadyToCommit) return CommitReceipt::rejected(m_r, StagingFailureReason::InvalidState);
        target = buf;
        buf.clear();
        m_r = CommitReceipt::committed(DurabilityStatus::Confirmed, CleanupStatus::Completed);
        return m_r;
    }
    CommitReceipt abandon() noexcept
    {
        if (m_r.state() == StagingState::Committed) return CommitReceipt::rejected(m_r, StagingFailureReason::InvalidState);
        buf.clear();
        m_r = CommitReceipt::abandoned(StagingFailure{StagingFailureReason::CallerAbandoned}, CleanupStatus::Completed);
        return m_r;
    }
    CommitReceipt reconcile() noexcept { return m_r; }
    CommitReceipt receipt() const noexcept { return m_r; }

private:
    W m_w;
    CommitReceipt m_r;
};
static_assert(Staging<SimpleMemStaging>);

void testV05CommitRecovery(TestCounter& t)
{
    const auto payload = std::as_bytes(std::span{"V05_PAYLOAD", 11});

    // CASE1: C14 non-file memory staging
    {
        SimpleMemStaging sOk;
        const auto rOk = runGenericPublish(sOk, payload, false);
        TS_CHECK(t, rOk.state() == StagingState::Committed && sOk.target.size() == 11);

        SimpleMemStaging sFail;
        const auto rFail = runGenericPublish(sFail, payload, true);
        TS_CHECK(t, rFail.state() == StagingState::Abandoned && sFail.target.empty());
    }

    // CASE2: C16 FileStaging with identical generic publish logic
    {
        const auto dir = std::filesystem::temp_directory_path() /
            ("tianshu_test_v05_" + std::to_string(TianShu::TestSupport::currentProcessId()));
        std::filesystem::remove_all(dir);
        std::filesystem::create_directories(dir);

        const auto okPath = dir / "ok.bin";
        auto fOk = FileStaging::create(okPath, FileStagingPolicy::CreateNew);
        TS_REQUIRE(t, fOk.has_value());
        const auto rOk = runGenericPublish(**fOk, payload, false);
        TS_CHECK(t, rOk.state() == StagingState::Committed && std::filesystem::file_size(okPath) == 11);

        const auto failPath = dir / "fail.bin";
        auto fFail = FileStaging::create(failPath, FileStagingPolicy::CreateNew);
        TS_REQUIRE(t, fFail.has_value());
        const auto rFail = runGenericPublish(**fFail, payload, true);
        TS_CHECK(t, rFail.state() == StagingState::Abandoned && !std::filesystem::exists(failPath));

        std::filesystem::remove_all(dir);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testV05CommitRecovery(t);
    return t.finish("V05_CommitRecovery");
}
