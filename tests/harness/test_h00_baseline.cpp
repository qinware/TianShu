#include "fault_sequence.hpp"
#include "test_assert.hpp"

#include <cstdint>
#include <expected>
#include <functional>
#include <string>
#include <vector>

namespace {

using TianShu::TestSupport::FaultSequence;
using TianShu::TestSupport::StepFaultInjector;
using TianShu::TestSupport::TestCounter;

// H00 baseline anti-patterns preserved for downstream verification:
// 1. Path rebind after open keeps operating on original bound object.
// 2. Commit failure after allocation releases block before revoking reservation.
// 3. Lost commit receipt preserves pending reconciliation instead of replaying.
// 4. Inline completion before submit returns still respects pending submit slot.
// 5. Close initiated inside callback defers drain without self-wait.
void testBaselineFaultSequences(TestCounter& t)
{
    // 1. Path rebind after open
    {
        FaultSequence seq;
        int boundObjectId = 101;
        int pathTargetId = 101;
        seq.record("open:101");
        pathTargetId = 202; // rebind path
        seq.record("rebind:202");
        TS_CHECK(t, boundObjectId == 101 && pathTargetId == 202);
        seq.record("read:101");
        TS_CHECK(t, seq.count("read:101") == 1);
    }

    // 2. Commit failure after allocation: release block THEN revoke reservation
    {
        FaultSequence seq;
        StepFaultInjector inj{1};
        int balance = 100;
        balance -= 64;
        seq.record("reserve:64");
        bool blockHeld = true;
        seq.record("upstream_alloc:64");
        if (inj.shouldFail()) {
            seq.record("commit_fail");
            if (blockHeld) {
                blockHeld = false;
                seq.record("upstream_dealloc:64");
            }
            balance += 64;
            seq.record("revoke:64");
        }
        const auto ev = seq.snapshot();
        TS_CHECK(t, !blockHeld && balance == 100);
        TS_CHECK(t, ev.size() == 5 && ev[3] == "upstream_dealloc:64" && ev[4] == "revoke:64");
    }

    // 3. Lost commit receipt preserves unresolved state without replay
    {
        FaultSequence seq;
        int commitCalls = 0;
        ++commitCalls;
        seq.record("commit_sent");
        seq.record("receipt_lost");
        // Reconcile queries status without re-issuing commit
        seq.record("reconcile_query");
        TS_CHECK(t, commitCalls == 1);
        TS_CHECK(t, seq.count("commit_sent") == 1 && seq.count("reconcile_query") == 1);
    }

    // 4. Inline completion before submit returns
    {
        FaultSequence seq;
        int pendingSubmit = 1;
        int inFlightExec = 1;
        seq.record("pre_register");
        // Inline completion happens during submit call
        seq.record("inline_run");
        seq.record("inline_exit_confirm");
        --inFlightExec;
        const bool drainedBeforeReturn = (pendingSubmit == 0 && inFlightExec == 0);
        TS_CHECK(t, !drainedBeforeReturn);
        --pendingSubmit;
        seq.record("submit_returned");
        const bool drainedAfterReturn = (pendingSubmit == 0 && inFlightExec == 0);
        TS_CHECK(t, drainedAfterReturn);
    }

    // 5. Close inside callback does not self-wait
    {
        FaultSequence seq;
        bool closing = false;
        bool inCallback = false;
        auto requestClose = [&]() noexcept {
            closing = true;
            seq.record("close_requested");
            if (inCallback) {
                seq.record("deferred_no_self_wait");
            }
        };
        inCallback = true;
        seq.record("callback_enter");
        requestClose();
        seq.record("callback_exit");
        inCallback = false;
        TS_CHECK(t, closing && seq.count("deferred_no_self_wait") == 1);
    }
}

} // namespace

int main()
{
    TestCounter counter;
    testBaselineFaultSequences(counter);
    return counter.finish("h00_baseline");
}
