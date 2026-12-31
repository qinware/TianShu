#include <tianshu/io/buffered.hpp>
#include <tianshu/io/reader.hpp>
#include <tianshu/memory/budgeted.hpp>
#include <tianshu/resources/hierarchy.hpp>
#include <tianshu/tasks/scope.hpp>
#include "test_assert.hpp"

#include <array>
#include <cstring>
#include <memory_resource>
#include <optional>
#include <vector>

namespace {

using namespace TianShu::IO;
using namespace TianShu::Memory;
using namespace TianShu::Resources;
using namespace TianShu::Tasks;
using TianShu::TestSupport::TestCounter;

struct StaticSource
{
    std::array<std::byte, 16> data{};
    std::expected<ReadResult, ReadError> readAt(std::uint64_t offset, std::span<std::byte> target) const noexcept
    {
        if (offset >= data.size()) return ReadResult{0, true};
        const auto start = static_cast<std::size_t>(offset);
        const auto n = std::min(data.size() - start, target.size());
        std::memcpy(target.data(), data.data() + start, n);
        return ReadResult{n, start + n == data.size()};
    }
};

struct DeferredTrackedExec
{
    struct Job
    {
        std::move_only_function<void() noexcept> onRun;
        std::move_only_function<void() noexcept> onCancel;
        void run() noexcept { if (onRun) onRun(); }
        void cancel() noexcept { if (onCancel) onCancel(); }
        void fail() noexcept { if (onCancel) onCancel(); }
    };

    std::optional<Job> pendingJob;
    std::move_only_function<void() noexcept> pendingExit;

    std::expected<void, SubmitError> submit(
        Job&, std::stop_token, std::optional<std::chrono::steady_clock::time_point>) noexcept { return {}; }

    std::expected<void, SubmitError> submitTracked(
        Job& job, std::stop_token, std::optional<std::chrono::steady_clock::time_point>,
        std::move_only_function<void() noexcept>& exitConfirm) noexcept
    {
        pendingJob.emplace(std::move(job));
        pendingExit = std::move(exitConfirm);
        return {};
    }
};

// V12: CASE1 (C17+C22+C23 manual path reserve) & CASE2 (C08+C17+C22+C23 BudgetedResource<BudgetNode>).
void testV12HierarchyRangeRead(TestCounter& t)
{
    StaticSource src;
    for (std::size_t i = 0; i < 16; ++i) {
        src.data[i] = static_cast<std::byte>(i + 1);
    }

    // CASE1: C17 + C22 + C23 manual path reservation, cancel waits for real cleanup before refunding once (X01, X11)
    {
        auto root = BudgetNode::createRoot(256);
        auto leaf = root->createChild(128);
        TS_REQUIRE(t, root.has_value() && leaf.has_value());

        auto res = leaf->reserve(64);
        auto chg = res->commit(64);
        TS_REQUIRE(t, chg.has_value());
        TS_CHECK(t, root->snapshot().occupied == 64 && leaf->snapshot().occupied == 64);

        Scope scope;
        DeferredTrackedExec exec;
        BufferedReader<StaticSource> br{src, 0};

        auto job = DeferredTrackedExec::Job{
            [&br]() noexcept {
                std::array<std::byte, 4> tmp{};
                (void)read_exact(br, 0, tmp);
            },
            [c = std::move(*chg)]() mutable noexcept {
                c.release(); // refund happens ONLY on real cleanup, NOT on requestClose()!
            }
        };

        TS_REQUIRE(t, scope.submit(exec, job).has_value());
        scope.requestClose();
        // Cancel requested, cleanup NOT executed yet -> root & leaf STILL hold 64!
        TS_CHECK(t, root->snapshot().occupied == 64 && leaf->snapshot().occupied == 64);

        exec.pendingJob->cancel();
        exec.pendingJob.reset();
        exec.pendingExit();
        TS_CHECK(t, scope.waitDrained().status == DrainStatus::Drained);
        // After real cleanup, both root & leaf refunded ONCE (no double-counting)!
        TS_CHECK(t, root->snapshot().occupied == 0 && leaf->snapshot().occupied == 0);
    }

    // CASE2: C08 + C17 + C22 + C23 using BudgetedResource<BudgetNode> (no double manual reserve; B06)
    {
        auto root = BudgetNode::createRoot(4096);
        auto leaf = root->createChild(2048);
        BudgetedResource<BudgetNode> budgeted{*leaf, *std::pmr::new_delete_resource()};
        Scope scope;
        DeferredTrackedExec exec;
        BufferedReader<StaticSource> br{src, 0};

        void* raw = budgeted.allocate(16, 8);
        TS_CHECK(t, root->snapshot().occupied == leaf->snapshot().occupied && root->snapshot().occupied >= 16);

        auto job = DeferredTrackedExec::Job{
            [&br, &budgeted, raw]() noexcept {
                (void)read_exact(br, 0, {static_cast<std::byte*>(raw), 16});
                budgeted.deallocate(raw, 16, 8);
            },
            [&budgeted, raw]() noexcept {
                budgeted.deallocate(raw, 16, 8);
            }
        };
        TS_REQUIRE(t, scope.submit(exec, job).has_value());
        exec.pendingJob->run();
        exec.pendingJob.reset();
        exec.pendingExit();
        scope.requestClose();
        TS_CHECK(t, scope.waitDrained().status == DrainStatus::Drained);
        TS_CHECK(t, root->snapshot().occupied == 0 && leaf->snapshot().occupied == 0);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testV12HierarchyRangeRead(t);
    return t.finish("V12_HierarchyRangeRead");
}
