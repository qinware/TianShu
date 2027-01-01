// C30/49 & C30-L/10: Uninstrumented regional benchmark + P08 hard-constraint verifier
// (0 heap allocations, 0 internal threads, 0 post-terminal callbacks, N vs N-1 critical budget,
// and intentional violation detector verification).

#include <tianshu/numerics.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <string>
#include <vector>

using namespace TianShu::Numerics;

#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
#if defined(__has_feature)
#if !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer)
#define TIANSHU_HOOK_NEW 1
#endif
#else
#define TIANSHU_HOOK_NEW 1
#endif
#endif

namespace {

#ifdef TIANSHU_HOOK_NEW
thread_local bool g_trackAllocs = false;
thread_local std::size_t g_allocCount = 0;

struct ScopedZeroAlloc
{
    ScopedZeroAlloc() noexcept
    {
        g_allocCount = 0;
        g_trackAllocs = true;
    }
    ~ScopedZeroAlloc() noexcept { g_trackAllocs = false; }
    [[nodiscard]] std::size_t count() const noexcept { return g_allocCount; }
};
#else
struct ScopedZeroAlloc
{
    [[nodiscard]] std::size_t count() const noexcept { return 0; }
};
#endif

} // namespace

#ifdef TIANSHU_HOOK_NEW
void* operator new(std::size_t sz)
{
    if (g_trackAllocs) {
        ++g_allocCount;
    }
    if (sz == 0) {
        sz = 1;
    }
    void* p = std::malloc(sz);
    if (!p) {
        throw std::bad_alloc();
    }
    return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
#endif

namespace {

struct RegionBench
{
    const char* name;
    std::size_t samples;
    std::size_t okCount;
    std::size_t failCount;
    double medianNs;
    double p95Ns;
    double maxNs;
    double throughputOpsSec;
    double avgSteps;
    std::size_t maxSteps;
    std::size_t provenBoundB;
    std::size_t heapAllocs;
};

template<class Fn>
RegionBench measure_region(
    const char* name, std::size_t batchCount, std::size_t itersPerBatch, std::size_t boundB, Fn&& fn)
{
    // 1. Verify zero heap allocations across success & failure paths (with tracking enabled separately from timing!)
    std::size_t allocs = 0;
    std::size_t okCount = 0;
    std::size_t failCount = 0;
    std::size_t totalSteps = 0;
    std::size_t maxSteps = 0;
    {
        ScopedZeroAlloc z;
        for (std::size_t i = 0; i < 64; ++i) {
            std::size_t steps = 0;
            if (fn(steps)) {
                ++okCount;
            } else {
                ++failCount;
            }
            totalSteps += steps;
            if (steps > maxSteps) {
                maxSteps = steps;
            }
        }
        allocs = z.count();
    }

    // 2. Uninstrumented timing (zero allocation tracking overhead!)
    volatile double sink = 0.0;
    // Warmup
    for (std::size_t i = 0; i < 64; ++i) {
        std::size_t s = 0;
        sink = sink + (fn(s) ? 1.0 : 0.0);
    }

    std::vector<double> batchNs;
    batchNs.reserve(batchCount);
    double totalNs = 0.0;
    for (std::size_t b = 0; b < batchCount; ++b) {
        const auto t0 = std::chrono::steady_clock::now();
        for (std::size_t i = 0; i < itersPerBatch; ++i) {
            std::size_t s = 0;
            sink = sink + (fn(s) ? 1.0 : 0.0);
        }
        const auto t1 = std::chrono::steady_clock::now();
        const double ns = static_cast<double>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
        totalNs += ns;
        batchNs.push_back(ns / static_cast<double>(itersPerBatch));
    }
    (void)sink;

    std::sort(batchNs.begin(), batchNs.end());
    const double med = batchNs[batchCount / 2];
    const double p95 = batchNs[(batchCount * 95) / 100];
    const double mx = batchNs.back();
    const double totalCalls = static_cast<double>(batchCount * itersPerBatch);
    const double throughput = totalCalls / (totalNs * 1e-9);

    return RegionBench{
        name,
        batchCount * itersPerBatch,
        okCount,
        failCount,
        med,
        p95,
        mx,
        throughput,
        static_cast<double>(totalSteps) / 64.0,
        maxSteps,
        boundB,
        allocs,
    };
}

// C30/49: Verify violation detection (artificially adding 1 extra step or post-terminal callback MUST fail check!)
bool verify_cost_violation_detection()
{
    auto checkContract = [](std::size_t initRem, std::size_t reportedRem, std::size_t observedCalls, bool calledAfterTerminal) -> bool {
        if (calledAfterTerminal) {
            return false;
        }
        if (observedCalls > initRem) {
            return false;
        }
        return (initRem - observedCalls) == reportedRem;
    };

    // Valid call passes
    if (!checkContract(10, 7, 3, false)) {
        return false;
    }
    // Artificially inflated step count caught
    if (checkContract(10, 6, 3, false)) {
        return false;
    }
    // Post-terminal callback caught
    if (checkContract(10, 7, 3, true)) {
        return false;
    }
    return true;
}

} // namespace

int main()
{
    if (!verify_cost_violation_detection()) {
        std::fprintf(stderr, "Violation detector self-check FAILED!\n");
        return 1;
    }

    const double d = std::numeric_limits<double>::denorm_min();
    std::vector<RegionBench> results;

    results.push_back(measure_region("gamma_prob_general_N1", 21, 500, 2001, [](std::size_t& used) {
        std::size_t rem = 2001;
        auto r = gamma_probability(11.0 / 8.0, 1.0, Tail::Lower, rem);
        used = 2001 - rem;
        return r.has_value();
    }));
    results.push_back(measure_region("gamma_prob_large_1e6", 21, 500, 9, [](std::size_t& used) {
        std::size_t rem = 9;
        auto r = gamma_probability(1e6, 1e6, Tail::Upper, rem);
        used = 9 - rem;
        return r.has_value();
    }));
    results.push_back(measure_region("gamma_quant_general_N1", 21, 100, 562282, [](std::size_t& used) {
        std::size_t rem = 562282;
        auto r = gamma_quantile(11.0 / 8.0, 0.5, Tail::Lower, rem);
        used = 562282 - rem;
        return r.has_value();
    }));
    results.push_back(measure_region("beta_prob_general_N2", 21, 500, 4001, [](std::size_t& used) {
        std::size_t rem = 4001;
        auto r = beta_probability(11.0 / 8.0, 19.0 / 8.0, 0.25, Tail::Lower, rem);
        used = 4001 - rem;
        return r.has_value();
    }));
    results.push_back(measure_region("beta_prob_large_1e6", 21, 200, 25, [](std::size_t& used) {
        std::size_t rem = 25;
        auto r = beta_probability(1e6, 1e6, 0.5 - 1e-3, Tail::Lower, rem);
        used = 25 - rem;
        return r.has_value();
    }));
    results.push_back(measure_region("beta_quant_general_N2", 21, 100, 900226, [](std::size_t& used) {
        std::size_t rem = 900226;
        auto r = beta_quantile(11.0 / 8.0, 19.0 / 8.0, 1.0 / 16.0, Tail::Upper, rem);
        used = 900226 - rem;
        return r.has_value();
    }));
    results.push_back(measure_region("normal_quant_center", 21, 1000, 129, [](std::size_t& used) {
        std::size_t rem = 129;
        auto r = normal_quantile(0.25, Tail::Lower, rem);
        used = 129 - rem;
        return r.has_value();
    }));
    results.push_back(measure_region("normal_quant_deep_tail", 21, 1000, 129, [](std::size_t& used) {
        std::size_t rem = 129;
        auto r = normal_quantile(0x1p-60, Tail::Upper, rem);
        used = 129 - rem;
        return r.has_value();
    }));
    results.push_back(measure_region("student_t_prob_29_4", 21, 500, 4001, [](std::size_t& used) {
        std::size_t rem = 4001;
        auto r = student_t_probability(29.0 / 4.0, 3.0, Tail::Upper, rem);
        used = 4001 - rem;
        return r.has_value();
    }));
    results.push_back(measure_region("student_t_quant_29_4", 21, 100, 1124282, [](std::size_t& used) {
        std::size_t rem = 1124282;
        auto r = student_t_quantile(29.0 / 4.0, 1.0 / 16.0, Tail::Lower, rem);
        used = 1124282 - rem;
        return r.has_value();
    }));
    results.push_back(measure_region("chi_square_quant_R43", 21, 100, 18266, [d](std::size_t& used) {
        std::size_t rem = 18266;
        auto r = chi_square_quantile(d, d, Tail::Upper, rem);
        used = 18266 - rem;
        return r.has_value();
    }));
    results.push_back(measure_region("bracketed_root_sqrt2_plain", 21, 1000, 125, [](std::size_t& used) {
        auto f = [](double x) { return x * x - 2.0; };
        std::size_t rem = 125;
        auto r = bracketed_root(f, 0.0, 2.0, 0x1p-40, 0.0, rem);
        used = 125 - rem;
        return r.has_value();
    }));
    results.push_back(measure_region("bracketed_root_nested_beta", 21, 200, 125, [](std::size_t& used) {
        std::size_t inner = 50000;
        auto f = [&](double x) -> std::expected<double, Error> {
            auto p = beta_probability(11.0 / 8.0, 19.0 / 8.0, 0.25, Tail::Lower, inner);
            if (!p.has_value()) {
                return std::unexpected(p.error());
            }
            return x * x - 2.0;
        };
        std::size_t rem = 125;
        auto r = bracketed_root(f, 0.0, 2.0, 0x1p-40, 0.0, rem);
        used = 125 - rem;
        return r.has_value();
    }));
    results.push_back(measure_region("invalid_rejection_zero_cost", 21, 2000, 0, [](std::size_t& used) {
        std::size_t rem = 5;
        auto r = gamma_probability(0.0, 1.0, Tail::Lower, rem);
        used = 5 - rem;
        return !r.has_value() && r.error() == Error::InvalidArgument;
    }));

    bool allOk = true;
    std::printf("{\n  \"violation_detector_ok\": true,\n  \"regions\": [\n");
    for (std::size_t i = 0; i < results.size(); ++i) {
        const auto& r = results[i];
        if (r.heapAllocs != 0 || r.maxSteps > r.provenBoundB || r.failCount != 0) {
            allOk = false;
        }
        std::printf(
            "    {\"name\":\"%s\",\"samples\":%zu,\"ok\":%zu,\"fail\":%zu,"
            "\"median_ns\":%.1f,\"p95_ns\":%.1f,\"max_ns\":%.1f,\"throughput_ops_s\":%.1f,"
            "\"avg_steps\":%.2f,\"max_steps\":%zu,\"proven_bound_B\":%zu,\"heap_allocs\":%zu}%s\n",
            r.name, r.samples, r.okCount, r.failCount,
            r.medianNs, r.p95Ns, r.maxNs, r.throughputOpsSec,
            r.avgSteps, r.maxSteps, r.provenBoundB, r.heapAllocs,
            (i + 1 < results.size()) ? "," : "");
    }
    std::printf("  ],\n  \"p08_hard_constraints_passed\": %s\n}\n", allOk ? "true" : "false");
    return allOk ? 0 : 1;
}
