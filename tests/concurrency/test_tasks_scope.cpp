#include <tianshu/tasks/scope.hpp>
#include "test_assert.hpp"

#include <atomic>
#include <barrier>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <thread>
#include <utility>

namespace {

using namespace TianShu::Tasks;
using TianShu::TestSupport::TestCounter;

struct SimpleJob
{
    int id = 0;
    std::atomic<int>* ran = nullptr;
    void run() noexcept { if (ran) ran->fetch_add(1); }
    void cancel() noexcept {}
    void fail() noexcept {}
};

// Untracked executor (only has submit, NO submitTracked) -> Scope MUST reject with Unsupported (M05)!
struct UntrackedExec
{
    std::expected<void, SubmitError> submit(
        SimpleJob&, std::stop_token, std::optional<std::chrono::steady_clock::time_point>) noexcept
    {
        return {};
    }
};

// Tracked executor allowing pause before return, inline completion, and deferred exit confirmation (X11, X12)
struct ControlledTrackedExec
{
    enum class Mode { InlineConfirmBeforeReturn, DeferredAsync, Reject };
    Mode mode = Mode::InlineConfirmBeforeReturn;
    std::function<void()> beforeReturnHook;
    std::move_only_function<void() noexcept> heldExit;
    std::optional<SimpleJob> heldJob;

    std::expected<void, SubmitError> submit(
        SimpleJob&, std::stop_token, std::optional<std::chrono::steady_clock::time_point>) noexcept
    {
        return {};
    }

    std::expected<void, SubmitError> submitTracked(
        SimpleJob& job,
        std::stop_token,
        std::optional<std::chrono::steady_clock::time_point>,
        std::move_only_function<void() noexcept>& exitConfirm) noexcept
    {
        if (mode == Mode::Reject) {
            return std::unexpected(SubmitError{SubmitErrc::Full});
        }
        if (mode == Mode::InlineConfirmBeforeReturn) {
            SimpleJob accepted{std::move(job)};
            auto exitFn = std::move(exitConfirm);
            accepted.run();
            exitFn(); // Confirmed BEFORE submitTracked returns!
            if (beforeReturnHook) {
                beforeReturnHook();
            }
            return {};
        }
        heldJob.emplace(std::move(job));
        heldExit = std::move(exitConfirm);
        return {};
    }
};

static_assert(Executor<UntrackedExec, SimpleJob> && !TrackedExecutor<UntrackedExec, SimpleJob>);
static_assert(TrackedExecutor<ControlledTrackedExec, SimpleJob>);

void testM05X11X12(TestCounter& t)
{
    // 1. M05: Untracked executor rejected with Unsupported
    {
        Scope scope;
        UntrackedExec badExec;
        SimpleJob job{1, nullptr};
        auto r = scope.submit(badExec, job);
        TS_CHECK(t, !r && r.error().code == SubmitErrc::Unsupported);
    }

    // 2. Empty scope closes & drains immediately
    {
        Scope scope;
        scope.requestClose();
        const auto d = scope.waitDrained(std::chrono::steady_clock::now() + std::chrono::milliseconds(50));
        TS_CHECK(t, d.status == DrainStatus::Drained && scope.state() == ScopeState::Drained);
    }

    // 3. Inline completion BEFORE submitTracked returns: Scope MUST NOT report drained until submit returns!
    {
        Scope scope;
        std::atomic<int> ran{0};
        bool timedOutDuringSubmit = false;
        ControlledTrackedExec exec;
        exec.mode = ControlledTrackedExec::Mode::InlineConfirmBeforeReturn;
        exec.beforeReturnHook = [&]() {
            scope.requestClose();
            auto res = scope.waitDrained(std::chrono::steady_clock::now() + std::chrono::milliseconds(5));
            timedOutDuringSubmit = (res.status == DrainStatus::TimedOut && res.pendingSubmissions == 1);
        };
        SimpleJob job{2, &ran};
        TS_CHECK(t, scope.submit(exec, job).has_value());
        TS_CHECK(t, ran.load() == 1 && timedOutDuringSubmit);
        // After submit returned, scope is now Drained!
        TS_CHECK(t, scope.waitDrained().status == DrainStatus::Drained);
    }

    // 4. X11: Paused synchronous stop callback causes independent waiter to time out;
    //    self-wait inside callback rejected; releasing barrier allows drain!
    {
        std::optional<Scope> scope;
        scope.emplace();
        auto waitHandle = scope->waitHandle();

        std::barrier entered{2};
        std::barrier releaseCb{2};
        std::atomic<bool> selfWaitRejected{false};

        auto reg = scope->registerStopCallback([&]() noexcept {
            entered.arrive_and_wait();
            auto sw = waitHandle.waitDrained(std::chrono::steady_clock::now() + std::chrono::milliseconds(5));
            selfWaitRejected.store(sw.status == DrainStatus::SelfWaitRejected);
            releaseCb.arrive_and_wait();
        });
        TS_REQUIRE(t, reg.has_value());

        std::jthread closer([&] { scope->requestClose(); });
        entered.arrive_and_wait();

        // Independent waiter observes TimedOut with inFlightStopNotifications == 1!
        auto to = waitHandle.waitDrained(std::chrono::steady_clock::now() + std::chrono::milliseconds(10));
        TS_CHECK(t, to.status == DrainStatus::TimedOut && to.inFlightStopNotifications == 1);

        // Repeat close request does NOT block or re-dispatch
        scope->requestClose();

        releaseCb.arrive_and_wait();
        closer.join();
        TS_CHECK(t, selfWaitRejected.load());

        // Still not drained while tracked stop registration is held (X12)!
        auto toReg = waitHandle.waitDrained(std::chrono::steady_clock::now() + std::chrono::milliseconds(5));
        TS_CHECK(t, toReg.status == DrainStatus::TimedOut && toReg.trackedRegistrations == 1);

        // Unregistering releases tracked count -> Drained!
        reg->unregister();
        TS_CHECK(t, waitHandle.waitDrained().status == DrainStatus::Drained);
    }

    // 5. X12: Wait timeout + destroying last external Scope owner keeps control block alive until exitConfirm!
    {
        ControlledTrackedExec exec;
        exec.mode = ControlledTrackedExec::Mode::DeferredAsync;
        std::atomic<int> ran{0};

        std::optional<ScopeWaitHandle> waiter;
        {
            Scope scope;
            waiter.emplace(scope.waitHandle());
            SimpleJob job{3, &ran};
            TS_REQUIRE(t, scope.submit(exec, job).has_value());
            // Leaving block destroys Scope -> calls requestClose(), does NOT hang or discard in-flight job!
        }

        auto to = waiter->waitDrained(std::chrono::steady_clock::now() + std::chrono::milliseconds(5));
        TS_CHECK(t, to.status == DrainStatus::TimedOut && to.inFlightJobs == 1);

        // Execute job & invoke exit confirmation AFTER external Scope is destroyed
        exec.heldJob->run();
        exec.heldJob.reset();
        exec.heldExit();
        TS_CHECK(t, ran.load() == 1 && waiter->waitDrained().status == DrainStatus::Drained);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testM05X11X12(t);
    return t.finish("C22_Tasks_Scope");
}
