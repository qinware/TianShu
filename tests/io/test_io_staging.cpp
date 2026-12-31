#include <tianshu/io/staging.hpp>
#include "test_assert.hpp"

#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace TianShu::IO;
using TianShu::TestSupport::TestCounter;

// Non-file in-memory staging implementation proving IO.Staging works with ZERO file dependencies (M04, X06, X17).
struct MemoryStore
{
    std::vector<std::byte> published;
    int commitExecutions = 0;
    bool supportsDurableDedup = true;
    std::vector<std::uint64_t> committedRequestIds;
};

class InMemoryStaging
{
public:
    struct MemWriter
    {
        InMemoryStaging* owner = nullptr;
        bool active = false;
        bool finished = false;
        std::optional<WriteError> err;

        std::expected<std::size_t, WriteError> write(std::span<const std::byte> src) noexcept
        {
            if (!active || finished || err.has_value()) {
                return std::unexpected(WriteError::closed());
            }
            if (owner->injectWriteFail) {
                err = WriteError::writeFailure(WriteErrc::TargetFailure, std::size_t{0});
                return std::unexpected(*err);
            }
            owner->staged.insert(owner->staged.end(), src.begin(), src.end());
            return src.size();
        }

        std::expected<void, WriteError> finish() noexcept
        {
            if (err.has_value()) {
                return std::unexpected(*err);
            }
            if (finished) {
                return {};
            }
            if (!active) {
                return std::unexpected(WriteError::closed());
            }
            if (owner->injectFinishFail) {
                err = WriteError::finishFailure(WriteErrc::TargetFailure);
                return std::unexpected(*err);
            }
            finished = true;
            return {};
        }
    };

    InMemoryStaging(MemoryStore& store, std::uint64_t requestId) noexcept
        : m_store(&store)
        , m_requestId(requestId)
        , m_writer{this, false, false, std::nullopt}
        , m_receipt(CommitReceipt::pending(StagingState::PendingWrite))
    {
    }

    InMemoryStaging(const InMemoryStaging&) = delete;
    InMemoryStaging& operator=(const InMemoryStaging&) = delete;
    InMemoryStaging(InMemoryStaging&&) = delete;
    InMemoryStaging& operator=(InMemoryStaging&&) = delete;

    bool injectWriteFail = false;
    bool injectFinishFail = false;
    bool injectVerifyFail = false;
    bool injectLoseReceipt = false;
    bool injectDurabilityFail = false;
    bool injectCleanupFail = false;
    std::vector<std::byte> staged;

    template<class Fn>
        requires requires(Fn& f, MemWriter& w) { { f(w) } -> std::same_as<bool>; }
    CommitReceipt withWriter(Fn& fn) noexcept
    {
        if (m_writerUsed || m_receipt.state() != StagingState::PendingWrite) {
            return CommitReceipt::rejected(m_receipt, StagingFailureReason::InvalidState);
        }
        m_writerUsed = true;
        m_writer.active = true;
        m_receipt = CommitReceipt::pending(StagingState::Writing);

        bool ok = false;
        bool threw = false;
        try {
            ok = fn(m_writer);
        } catch (...) {
            threw = true;
            ok = false;
        }
        m_writer.active = false;

        if (m_writer.err.has_value()) {
            const auto cleanup = runCleanup();
            m_receipt = CommitReceipt::abandoned(
                StagingFailure{StagingFailureReason::WriteFailed, m_writer.err}, cleanup);
            return m_receipt;
        }
        if (threw || !ok || !m_writer.finished) {
            const auto cleanup = runCleanup();
            m_receipt = CommitReceipt::abandoned(
                StagingFailure{threw ? StagingFailureReason::CallbackFailed : StagingFailureReason::CallerAbandoned},
                cleanup);
            return m_receipt;
        }
        m_receipt = CommitReceipt::pending(StagingState::PendingVerify);
        return m_receipt;
    }

    CommitReceipt verify() noexcept
    {
        if (m_writer.active || m_receipt.state() != StagingState::PendingVerify) {
            return CommitReceipt::rejected(m_receipt, StagingFailureReason::InvalidState);
        }
        if (injectVerifyFail) {
            const auto cleanup = runCleanup();
            m_receipt = CommitReceipt::abandoned(
                StagingFailure{StagingFailureReason::VerifyFailed}, cleanup);
            return m_receipt;
        }
        m_receipt = CommitReceipt::pending(StagingState::ReadyToCommit);
        return m_receipt;
    }

    CommitReceipt commit() noexcept
    {
        if (m_writer.active || m_commitCalled || m_receipt.state() != StagingState::ReadyToCommit) {
            return CommitReceipt::rejected(m_receipt, StagingFailureReason::InvalidState);
        }
        if (!m_store->supportsDurableDedup && injectLoseReceipt) {
            m_commitCalled = true;
            const auto cleanup = runCleanup();
            m_receipt = CommitReceipt::notCommitted(
                StagingFailure{StagingFailureReason::CapabilityUnsupported}, cleanup);
            return m_receipt;
        }
        m_commitCalled = true;
        ++m_store->commitExecutions;
        m_store->published = staged;
        m_store->committedRequestIds.push_back(m_requestId);

        if (injectLoseReceipt) {
            // Unresolved: preserve recovery material; do NOT destroy staged verification data!
            m_receipt = CommitReceipt::unresolved(
                StagingFailure{StagingFailureReason::ReceiptLost}, CleanupStatus::Pending);
            return m_receipt;
        }

        const auto dur = injectDurabilityFail ? DurabilityStatus::Unconfirmed : DurabilityStatus::Confirmed;
        const auto cleanup = runCleanup();
        m_receipt = CommitReceipt::committed(dur, cleanup);
        return m_receipt;
    }

    CommitReceipt abandon() noexcept
    {
        if (m_writer.active || m_commitCalled || m_receipt.state() == StagingState::Committed ||
            m_receipt.state() == StagingState::Unresolved || m_receipt.state() == StagingState::NotCommitted) {
            return CommitReceipt::rejected(m_receipt, StagingFailureReason::InvalidState);
        }
        if (m_receipt.state() == StagingState::Abandoned) {
            return m_receipt;
        }
        const auto cleanup = runCleanup();
        m_receipt = CommitReceipt::abandoned(
            StagingFailure{StagingFailureReason::CallerAbandoned}, cleanup);
        return m_receipt;
    }

    CommitReceipt reconcile() noexcept
    {
        if (m_writer.active) {
            return CommitReceipt::rejected(m_receipt, StagingFailureReason::InvalidState);
        }
        if (m_receipt.state() == StagingState::Unresolved) {
            // Verify ONLY against original requestId, NEVER re-issuing commit!
            for (const auto id : m_store->committedRequestIds) {
                if (id == m_requestId) {
                    const auto cleanup = runCleanup();
                    m_receipt = CommitReceipt::committed(DurabilityStatus::Unconfirmed, cleanup);
                    return m_receipt;
                }
            }
            return m_receipt;
        }
        return m_receipt;
    }

    CommitReceipt receipt() const noexcept { return m_receipt; }

private:
    CleanupStatus runCleanup() noexcept
    {
        if (injectCleanupFail) {
            return CleanupStatus::Failed;
        }
        staged.clear();
        return CleanupStatus::Completed;
    }

    MemoryStore* m_store = nullptr;
    std::uint64_t m_requestId = 0;
    MemWriter m_writer;
    bool m_writerUsed = false;
    bool m_commitCalled = false;
    CommitReceipt m_receipt;
};

static_assert(Writer<InMemoryStaging::MemWriter>);
static_assert(Staging<InMemoryStaging>);

void testM04X06X17(TestCounter& t)
{
    const auto payload = std::as_bytes(std::span{"DATA_123", 8});

    // 1. Exit before finish -> abandoned, commit rejected, 0 commits
    {
        MemoryStore store;
        InMemoryStaging st{store, 1};
        auto cb = [&](auto& w) -> bool {
            (void)write_all(w, payload);
            return true; // forgot finish()!
        };
        const auto r1 = st.withWriter(cb);
        TS_CHECK(t, r1.state() == StagingState::Abandoned && store.commitExecutions == 0);
        const auto r2 = st.commit();
        TS_CHECK(t, r2.rejection() == StagingFailureReason::InvalidState && store.commitExecutions == 0);
    }

    // 2. Callback throws AFTER finish -> abandoned, no publication
    {
        MemoryStore store;
        InMemoryStaging st{store, 2};
        auto cb = [&](auto& w) -> bool {
            (void)write_all(w, payload);
            (void)w.finish();
            throw std::runtime_error("boom after finish");
        };
        const auto r1 = st.withWriter(cb);
        TS_CHECK(t, r1.state() == StagingState::Abandoned &&
            r1.failure().reason == StagingFailureReason::CallbackFailed && store.commitExecutions == 0);
    }

    // 3. Finish fail + cleanup fail: primary error preserved AND cleanup status independently reported (X06)
    {
        MemoryStore store;
        InMemoryStaging st{store, 3};
        st.injectFinishFail = true;
        st.injectCleanupFail = true;
        auto cb = [&](auto& w) -> bool {
            (void)write_all(w, payload);
            return w.finish().has_value();
        };
        const auto r = st.withWriter(cb);
        TS_CHECK(t, r.state() == StagingState::Abandoned &&
            r.failure().reason == StagingFailureReason::WriteFailed &&
            r.failure().writeError.has_value() &&
            r.failure().writeError->phase() == WritePhase::Finish &&
            r.cleanup() == CleanupStatus::Failed &&
            store.commitExecutions == 0);
    }

    // 4. Verify failure -> abandoned, no commit
    {
        MemoryStore store;
        InMemoryStaging st{store, 4};
        st.injectVerifyFail = true;
        auto cb = [&](auto& w) -> bool { return write_all(w, payload).has_value() && w.finish().has_value(); };
        TS_CHECK(t, st.withWriter(cb).state() == StagingState::PendingVerify);
        const auto vr = st.verify();
        TS_CHECK(t, vr.state() == StagingState::Abandoned && vr.failure().reason == StagingFailureReason::VerifyFailed);
        TS_CHECK(t, st.commit().rejection() == StagingFailureReason::InvalidState && store.commitExecutions == 0);
    }

    // 5. Lost receipt -> Unresolved -> reconcile resolves WITHOUT second commit (X06, X17)
    {
        MemoryStore store;
        InMemoryStaging st{store, 5};
        st.injectLoseReceipt = true;
        auto cb = [&](auto& w) -> bool { return write_all(w, payload).has_value() && w.finish().has_value(); };
        TS_CHECK(t, st.withWriter(cb).state() == StagingState::PendingVerify);
        TS_CHECK(t, st.verify().state() == StagingState::ReadyToCommit);
        const auto cr = st.commit();
        TS_CHECK(t, cr.state() == StagingState::Unresolved && cr.failure().reason == StagingFailureReason::ReceiptLost);

        // Copying receipt does NOT duplicate recovery ownership; late abandon MUST be rejected!
        CommitReceipt copyReceipt = cr;
        TS_CHECK(t, copyReceipt == cr);
        TS_CHECK(t, st.abandon().rejection() == StagingFailureReason::InvalidState);

        // Reconcile queries original request 5 -> confirms Committed, commitExecutions STILL == 1!
        const auto rec = st.reconcile();
        TS_CHECK(t, rec.state() == StagingState::Committed && store.commitExecutions == 1);
    }

    // 6. Committed + durability unconfirmed + cleanup failed: ALL THREE facts preserved simultaneously (M04)!
    {
        MemoryStore store;
        InMemoryStaging st{store, 6};
        st.injectDurabilityFail = true;
        st.injectCleanupFail = true;
        auto cb = [&](auto& w) -> bool { return write_all(w, payload).has_value() && w.finish().has_value(); };
        TS_CHECK(t, st.withWriter(cb).state() == StagingState::PendingVerify);
        TS_CHECK(t, st.verify().state() == StagingState::ReadyToCommit);
        const auto cr = st.commit();
        TS_CHECK(t, cr.state() == StagingState::Committed &&
            cr.durability() == DurabilityStatus::Unconfirmed &&
            cr.cleanup() == CleanupStatus::Failed &&
            store.commitExecutions == 1);
    }

    // 7. X17: Without durable dedup support, reject strong guarantee before committing
    {
        MemoryStore store;
        store.supportsDurableDedup = false;
        InMemoryStaging st{store, 7};
        st.injectLoseReceipt = true;
        auto cb = [&](auto& w) -> bool { return write_all(w, payload).has_value() && w.finish().has_value(); };
        TS_CHECK(t, st.withWriter(cb).state() == StagingState::PendingVerify);
        TS_CHECK(t, st.verify().state() == StagingState::ReadyToCommit);
        const auto cr = st.commit();
        TS_CHECK(t, cr.state() == StagingState::NotCommitted &&
            cr.failure().reason == StagingFailureReason::CapabilityUnsupported &&
            store.commitExecutions == 0);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testM04X06X17(t);
    return t.finish("C14_IO_Staging");
}
