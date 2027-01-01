#include <tianshu/concurrency/threads.hpp>
#include "threads_internal.hpp"
#include "test_assert.hpp"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace {

using namespace TianShu::Concurrency;

// Verify rvalue std::thread / std::jthread targets are rejected at compile time.
template <class T>
concept CanSetName = requires(T&& th) { set_thread_name(std::forward<T>(th), "worker"); };
template <class T>
concept CanSetAff = requires(T&& th, std::span<const CpuTarget> c) {
    set_thread_affinity(std::forward<T>(th), c);
};

static_assert(CanSetName<std::thread&>);
static_assert(!CanSetName<std::thread&&>);
static_assert(CanSetName<std::jthread&>);
static_assert(!CanSetName<std::jthread&&>);
static_assert(CanSetAff<std::thread&>);
static_assert(!CanSetAff<std::thread&&>);
static_assert(CanSetAff<std::jthread&>);
static_assert(!CanSetAff<std::jthread&&>);

void testThreadNamingBoundaries(TianShu::TestSupport::TestCounter& t)
{
    const auto origName = get_current_thread_name();
    TS_REQUIRE(t, origName.ok());
#if defined(_WIN32)
    TS_REQUIRE(t, origName.lengthUnit() == NameLengthUnit::Utf16CodeUnits);
    TS_REQUIRE(t, origName.maxLengthUnits() == 32766);
#else
    TS_REQUIRE(t, origName.lengthUnit() == NameLengthUnit::Utf8Bytes);
    TS_REQUIRE(t, origName.maxLengthUnits() == 15);
#endif

    // Valid short name
    const auto okSet = set_current_thread_name("ts_main_test");
    TS_REQUIRE(t, okSet.ok());
    TS_REQUIRE(t, !okSet.truncated());
    TS_REQUIRE(t, okSet.name().has_value() && *okSet.name() == "ts_main_test");
    const auto rb = get_current_thread_name();
    TS_REQUIRE(t, rb.ok() && rb.name().has_value() && *rb.name() == "ts_main_test");

    // Overlong name (> maxLengthUnits) rejected when truncation is NOT authorized!
    const std::size_t maxUnits = origName.maxLengthUnits();
    const std::string overlong = "tianshu_worker_" + std::string(maxUnits, 'x');
    const auto tooLong = set_current_thread_name(overlong);
    TS_REQUIRE(t, !tooLong.ok());
    TS_REQUIRE(t, tooLong.error() == ThreadOpErrc::NameTooLong);
    TS_REQUIRE(t, !tooLong.truncated());
    // Previous name remains intact
    TS_REQUIRE(t, *get_current_thread_name().name() == "ts_main_test");

    // Explicit truncation authorization truncates cleanly and reports truncated == true.
    const auto trunc = set_current_thread_name(overlong, {.allowTruncation = true});
    TS_REQUIRE(t, trunc.ok());
    TS_REQUIRE(t, trunc.truncated());
    TS_REQUIRE(t, trunc.name().has_value() && trunc.name()->size() == maxUnits);
    TS_REQUIRE(t, *trunc.name() == overlong.substr(0, maxUnits));

    // Embedded NUL rejected before syscall.
    std::string nulName("abc\0def", 7);
    const auto nulRes = set_current_thread_name(nulName);
    TS_REQUIRE(t, !nulRes.ok() && nulRes.error() == ThreadOpErrc::InvalidArgument);

#if defined(_WIN32)
    // Invalid UTF-8 rejected cleanly before UTF-16 conversion.
    const std::string badUtf8("\xFF\xFE", 2);
    const auto badEnc = set_current_thread_name(badUtf8);
    TS_REQUIRE(t, !badEnc.ok() && badEnc.error() == ThreadOpErrc::InvalidEncoding);
#endif

    if (origName.name().has_value()) {
        (void)set_current_thread_name(*origName.name(), {.allowTruncation = true});
    }
}

void testAffinityDomainsAndReadbackSplit(TianShu::TestSupport::TestCounter& t)
{
    const auto orig = get_current_thread_affinity();
    TS_REQUIRE(t, orig.setSucceeded());
    TS_REQUIRE(t, orig.readbackStatus() == AffinityReadbackStatus::Known);
    TS_REQUIRE(t, !orig.effectiveCpus().empty());
    std::vector<CpuTarget> saved(orig.effectiveCpus().begin(), orig.effectiveCpus().end());

    // Unknown CPU domain must be rejected WITHOUT positional remapping!
    const CpuTarget badDomain[] = {CpuTarget{99, 0, saved[0].id}};
    const auto badDomainRes = set_current_thread_affinity(badDomain);
    TS_REQUIRE(t, !badDomainRes.setSucceeded());
    TS_REQUIRE(t, badDomainRes.setError() == ThreadOpErrc::UnknownCpuDomain);

    // Unavailable CPU id rejected cleanly.
    const CpuTarget badCpu[] = {CpuTarget{0, 0, 9999}};
    const auto badCpuRes = set_current_thread_affinity(badCpu);
    TS_REQUIRE(t, !badCpuRes.setSucceeded());
    TS_REQUIRE(t, badCpuRes.setError() == ThreadOpErrc::CpuUnavailable);

    // Valid pin to first available CPU.
    const CpuTarget pinOne[] = {saved[0]};
    const auto pinRes = set_current_thread_affinity(pinOne);
    TS_REQUIRE(t, pinRes.setSucceeded());
    TS_REQUIRE(t, pinRes.readbackStatus() == AffinityReadbackStatus::Known);
    TS_REQUIRE(t, pinRes.effectiveCpus().size() == 1);
    TS_REQUIRE(t, pinRes.effectiveCpus()[0] == saved[0]);

    // PAL09: Set succeeded while readback fails -> setSucceeded() == true AND readbackStatus == Unknown!
    const auto rbFail = detail::ThreadsTestAccess::setCurrentAffinityWithReadbackFailure(pinOne);
    TS_REQUIRE(t, rbFail.setSucceeded());
    TS_REQUIRE(t, rbFail.readbackStatus() == AffinityReadbackStatus::Unknown);
    TS_REQUIRE(t, rbFail.effectiveCpus().empty());
    TS_REQUIRE(t, rbFail.requestedCpus().size() == 1 && rbFail.requestedCpus()[0] == saved[0]);

    // Restore original affinity mask.
    TS_REQUIRE(t, set_current_thread_affinity(saved).setSucceeded());
}

void testExplicitBorrowedTargetAndExitedThreadRejection(TianShu::TestSupport::TestCounter& t)
{
    std::mutex m;
    std::condition_variable cv;
    bool ready = false;
    bool done = false;

    std::jthread worker([&](std::stop_token) {
        {
            std::lock_guard<std::mutex> lock(m);
            ready = true;
        }
        cv.notify_one();
        std::unique_lock<std::mutex> lock(m);
        cv.wait(lock, [&] { return done; });
    });

    {
        std::unique_lock<std::mutex> lock(m);
        cv.wait(lock, [&] { return ready; });
    }

    // Operate on borrowed live std::jthread& target.
    const auto setRes = set_thread_name(worker, "ts_jworker");
    TS_REQUIRE(t, setRes.ok());
    const auto getRes = get_thread_name(worker);
    TS_REQUIRE(t, getRes.ok() && getRes.name().has_value() && *getRes.name() == "ts_jworker");

    const auto aff = get_thread_affinity(worker);
    TS_REQUIRE(t, aff.setSucceeded() && !aff.effectiveCpus().empty());
    const CpuTarget one[] = {aff.effectiveCpus()[0]};
    TS_REQUIRE(t, set_thread_affinity(worker, one).setSucceeded());

    {
        std::lock_guard<std::mutex> lock(m);
        done = true;
    }
    cv.notify_one();
    worker.join();

    // PAL07 & X10: After thread exits and is joined (even if another thread later reuses its pthread_t!),
    // operating on the non-joinable std::jthread / std::thread MUST fail with TargetNotJoinable
    // and NEVER touch another thread!
    std::jthread bystander([](std::stop_token) {
        (void)set_current_thread_name("bystander");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    });

    const auto staleName = set_thread_name(worker, "should_fail");
    TS_REQUIRE(t, !staleName.ok() && staleName.error() == ThreadOpErrc::TargetNotJoinable);
    const auto staleAff = set_thread_affinity(worker, one);
    TS_REQUIRE(t, !staleAff.setSucceeded() && staleAff.setError() == ThreadOpErrc::TargetNotJoinable);

    bystander.join();
}

} // namespace

int main()
{
    TianShu::TestSupport::TestCounter t;
    testThreadNamingBoundaries(t);
    testAffinityDomainsAndReadbackSplit(t);
    testExplicitBorrowedTargetAndExitedThreadRejection(t);
    return t.finish("C26.Concurrency.Threads");
}
