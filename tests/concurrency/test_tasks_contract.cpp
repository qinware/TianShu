#include <tianshu/tasks/contract.hpp>
#include "test_assert.hpp"

#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <vector>

namespace {

using namespace TianShu::Tasks;
using TianShu::TestSupport::TestCounter;

// Move-only job (NO default ctor, NO copy, NO move-assign) capturing a unique_ptr and throwing notify callback!
struct UniqueJob
{
    std::unique_ptr<int> payload;
    std::optional<ResultChannel<std::unique_ptr<int>>::Publisher> publisher;
    std::move_only_function<void(TaskStatus)> onNotify;
    bool throwInBody = false;
    std::atomic<int>* publishCount = nullptr;

    UniqueJob(
        std::unique_ptr<int> p,
        ResultChannel<std::unique_ptr<int>>::Publisher pub,
        std::move_only_function<void(TaskStatus)> notify,
        bool throwBody,
        std::atomic<int>* pubCounter) noexcept
        : payload(std::move(p))
        , publisher(std::move(pub))
        , onNotify(std::move(notify))
        , throwInBody(throwBody)
        , publishCount(pubCounter)
    {
    }

    UniqueJob() = delete;
    UniqueJob(const UniqueJob&) = delete;
    UniqueJob& operator=(const UniqueJob&) = delete;
    UniqueJob(UniqueJob&&) noexcept = default;
    UniqueJob& operator=(UniqueJob&&) = delete;
    ~UniqueJob() noexcept = default;

    void run() noexcept
    {
        TaskStatus terminal = TaskStatus::Succeeded;
        try {
            if (throwInBody) {
                throw std::runtime_error("job body threw");
            }
            if (payload) {
                *payload += 10;
            }
            if (publisher.has_value()) {
                publisher->publishValue(std::move(payload));
            }
        } catch (...) {
            terminal = TaskStatus::Failed;
            payload.reset();
            if (publisher.has_value()) {
                publisher->publishTerminal(TaskStatus::Failed);
            }
        }
        finishNotify(terminal);
    }

    void cancel() noexcept
    {
        payload.reset();
        if (publisher.has_value()) {
            publisher->publishTerminal(TaskStatus::Cancelled);
        }
        finishNotify(TaskStatus::Cancelled);
    }

    void fail() noexcept
    {
        payload.reset();
        if (publisher.has_value()) {
            publisher->publishTerminal(TaskStatus::Failed);
        }
        finishNotify(TaskStatus::Failed);
    }

private:
    void finishNotify(TaskStatus st) noexcept
    {
        if (publishCount) {
            publishCount->fetch_add(1, std::memory_order_relaxed);
        }
        // Isolate exceptions thrown by completion notification so terminal state & cleanup survive (E03)!
        if (onNotify) {
            try {
                onNotify(st);
            } catch (...) {
            }
            onNotify = nullptr;
        }
    }
};

// Manual test executor supporting reject, inline completion before return, and queued cancel/fail (M05, X07, P06)
struct ManualExecutor
{
    enum class Mode { RejectFull, RejectClosed, InlineRun, Queue };
    Mode mode = Mode::InlineRun;
    std::size_t capacity = 1;
    bool closed = false;
    std::vector<UniqueJob> queue;

    std::expected<void, SubmitError> submit(
        UniqueJob& job,
        std::stop_token,
        std::optional<std::chrono::steady_clock::time_point>) noexcept
    {
        // X07 / Concurrency.Mailbox rule: check closed FIRST, then full; retain input on rejection!
        if (closed || mode == Mode::RejectClosed) {
            return std::unexpected(SubmitError{SubmitErrc::Closed});
        }
        if (mode == Mode::RejectFull || (mode == Mode::Queue && queue.size() >= capacity)) {
            return std::unexpected(SubmitError{SubmitErrc::Full});
        }
        if (mode == Mode::InlineRun) {
            // Inline completion BEFORE submit returns!
            UniqueJob accepted{std::move(job)};
            accepted.run();
            return {};
        }
        // Pre-reserved queue slot (P06: zero extra allocation during enqueue)
        queue.emplace_back(std::move(job));
        return {};
    }
};

static_assert(Executor<ManualExecutor, UniqueJob>);

void testM05X07P06E03(TestCounter& t)
{
    // 1. Rejection retains job & captured unique_ptr untouched; zero notifications!
    {
        ManualExecutor exec;
        exec.mode = ManualExecutor::Mode::RejectFull;
        std::atomic<int> pubCount{0};
        auto [pub, claim] = ResultChannel<std::unique_ptr<int>>::create();
        UniqueJob job{std::make_unique<int>(5), std::move(pub), [](TaskStatus) {}, false, &pubCount};

        auto res = exec.submit(job, {}, std::nullopt);
        TS_CHECK(t, !res && res.error().code == SubmitErrc::Full);
        TS_CHECK(t, job.payload != nullptr && *job.payload == 5 && pubCount.load() == 0);
        TS_CHECK(t, !claim.status().has_value());
    }

    // 2. Inline completion before submit returns + notification throws -> terminal Succeeded preserved, value claimable once!
    {
        ManualExecutor exec;
        exec.mode = ManualExecutor::Mode::InlineRun;
        std::atomic<int> pubCount{0};
        TaskStatus seenStatus = TaskStatus::Failed;
        auto [pub, claim] = ResultChannel<std::unique_ptr<int>>::create();
        UniqueJob job{
            std::make_unique<int>(32),
            std::move(pub),
            [&](TaskStatus st) {
                seenStatus = st;
                throw std::runtime_error("notify boom");
            },
            false,
            &pubCount};

        auto res = exec.submit(job, {}, std::nullopt);
        TS_CHECK(t, res.has_value() && pubCount.load() == 1 && seenStatus == TaskStatus::Succeeded);
        auto val = claim.take();
        TS_REQUIRE(t, val.has_value() && *val != nullptr && **val == 42);
        // Second claim rejected
        auto second = claim.take();
        TS_CHECK(t, !second && second.error() == ClaimError::AlreadyClaimed);
    }

    // 3. Task body throws -> Failed terminal status, no value published (E03)
    {
        ManualExecutor exec;
        exec.mode = ManualExecutor::Mode::InlineRun;
        std::atomic<int> pubCount{0};
        auto [pub, claim] = ResultChannel<std::unique_ptr<int>>::create();
        UniqueJob job{std::make_unique<int>(7), std::move(pub), [](TaskStatus) {}, true, &pubCount};
        TS_CHECK(t, exec.submit(job, {}, std::nullopt).has_value());
        TS_CHECK(t, claim.status() == TaskStatus::Failed && pubCount.load() == 1);
        auto took = claim.take();
        TS_CHECK(t, !took && took.error() == ClaimError::NoValueTerminal);
    }

    // 4. Abandon claim BEFORE publish -> publisher destroys value cleanly outside lock
    {
        auto [pub, claim] = ResultChannel<std::unique_ptr<int>>::create();
        claim.abandon();
        pub.publishValue(std::make_unique<int>(123));
        auto late = claim.take();
        TS_CHECK(t, !late && late.error() == ClaimError::Abandoned);
    }

    // 5. Checked monotonic remaining_until: 7, 9, 10 against deadline 10 -> 3, 1, 0
    {
        using ms = std::chrono::milliseconds;
        const std::chrono::steady_clock::time_point base{ms{0}};
        const auto dl = base + ms{10};
        TS_CHECK(t, remaining_until(base + ms{7}, dl) == ms{3});
        TS_CHECK(t, remaining_until(base + ms{9}, dl) == ms{1});
        TS_CHECK(t, remaining_until(base + ms{10}, dl) == ms{0});
        TS_CHECK(t, remaining_until(base + ms{15}, dl) == ms{0});
    }

    // 6. X07 / P06: Bounded host queue capacity=1, full then closed prioritizes Closed and retains input
    {
        ManualExecutor exec;
        exec.mode = ManualExecutor::Mode::Queue;
        exec.capacity = 1;
        exec.queue.reserve(1);
        std::atomic<int> pubCount{0};
        auto [p1, c1] = ResultChannel<std::unique_ptr<int>>::create();
        auto [p2, c2] = ResultChannel<std::unique_ptr<int>>::create();
        UniqueJob j1{std::make_unique<int>(1), std::move(p1), [](TaskStatus) {}, false, &pubCount};
        UniqueJob j2{std::make_unique<int>(2), std::move(p2), [](TaskStatus) {}, false, &pubCount};

        TS_CHECK(t, exec.submit(j1, {}, std::nullopt).has_value());
        auto fullErr = exec.submit(j2, {}, std::nullopt);
        TS_CHECK(t, !fullErr && fullErr.error().code == SubmitErrc::Full && j2.payload != nullptr);

        exec.closed = true;
        auto closedErr = exec.submit(j2, {}, std::nullopt);
        TS_CHECK(t, !closedErr && closedErr.error().code == SubmitErrc::Closed && j2.payload != nullptr);

        // Drain queued job via cancel()
        exec.queue[0].cancel();
        exec.queue.clear();
        TS_CHECK(t, c1.status() == TaskStatus::Cancelled && pubCount.load() == 1);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testM05X07P06E03(t);
    return t.finish("C20_Tasks_Contract");
}
