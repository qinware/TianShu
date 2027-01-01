// Release (-O3) paired statistical performance benchmark suite following
// docs/engineering/performance.md §2-§3 (warmup + alternating paired batches + P50/P95/max).

#include <tianshu/buffers.hpp>
#include <tianshu/handles.hpp>
#include <tianshu/io/buffered.hpp>
#include <tianshu/io/file_mapping.hpp>
#include <tianshu/io/file_reader.hpp>
#include <tianshu/io/files.hpp>
#include <tianshu/io/reader.hpp>
#include <tianshu/memory/arena.hpp>
#include <tianshu/memory/budgeted.hpp>
#include <tianshu/resources/budget.hpp>
#include <tianshu/resources/hierarchy.hpp>
#include <tianshu/resources/lease.hpp>
#include <tianshu/tasks/scope.hpp>
#include <tianshu/text/utf.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory_resource>
#include <numeric>
#include <span>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {

using Clock = std::chrono::steady_clock;

struct DistStats
{
    std::size_t samples = 0;
    double minNs = 0;
    double p50Ns = 0;
    double p95Ns = 0;
    double maxNs = 0;
    double meanNs = 0;
};

DistStats computeStats(std::vector<double> nsPerOp)
{
    std::sort(nsPerOp.begin(), nsPerOp.end());
    const std::size_t n = nsPerOp.size();
    auto pct = [&](double q) {
        const std::size_t idx = std::min(n - 1, static_cast<std::size_t>(std::ceil(q * static_cast<double>(n)) - 1.0));
        return nsPerOp[idx];
    };
    const double sum = std::accumulate(nsPerOp.begin(), nsPerOp.end(), 0.0);
    return DistStats{n, nsPerOp.front(), pct(0.50), pct(0.95), nsPerOp.back(), sum / static_cast<double>(n)};
}

template <class Fn>
double measureBatchNsPerOp(std::size_t opsPerBatch, Fn&& fn)
{
    const auto t0 = Clock::now();
    fn();
    const auto t1 = Clock::now();
    const double elapsedNs = static_cast<double>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
    return elapsedNs / static_cast<double>(opsPerBatch);
}

void printJsonEntry(const char* name, const char* unit, const DistStats& s, double throughput, const char* tpUnit, bool comma)
{
    std::printf(
        "    \"%s\": {\n"
        "      \"unit\": \"%s\",\n"
        "      \"samples\": %zu,\n"
        "      \"min\": %.2f,\n"
        "      \"p50\": %.2f,\n"
        "      \"p95\": %.2f,\n"
        "      \"max\": %.2f,\n"
        "      \"mean\": %.2f,\n"
        "      \"throughput\": %.2f,\n"
        "      \"throughput_unit\": \"%s\"\n"
        "    }%s\n",
        name, unit, s.samples, s.minNs, s.p50Ns, s.p95Ns, s.maxNs, s.meanNs, throughput, tpUnit,
        comma ? "," : "");
}

} // namespace

int main()
{
    constexpr std::size_t kBatches = 21;
    volatile std::uint64_t sink = 0;

    // 1. Text.Utf UTF-8 -> UTF-16 transcode (64 KiB mixed ASCII + CJK + Emoji)
    std::vector<char8_t> utf8Input;
    const char8_t sample[] = u8"TianShu-天枢-C++23-\U0001F600-benchmark-payload-";
    while (utf8Input.size() < 65536) {
        utf8Input.insert(utf8Input.end(), sample, sample + sizeof(sample) - 1);
    }
    std::vector<char16_t> utf16Out(utf8Input.size() * 2);
    std::vector<TianShu::Text::Utf::OffsetMapping> maps(utf8Input.size());

    // Warmup
    for (int w = 0; w < 3; ++w) {
        auto r = TianShu::Text::Utf::transcode(utf8Input, utf16Out, true);
        sink += r.written();
    }

    std::vector<double> utfNoMap, utfWithMap;
    for (std::size_t b = 0; b < kBatches; ++b) {
        auto runA = [&]() {
            utfNoMap.push_back(measureBatchNsPerOp(utf8Input.size(), [&]() {
                auto r = TianShu::Text::Utf::transcode(utf8Input, utf16Out, true);
                sink += r.written();
            }));
        };
        auto runB = [&]() {
            utfWithMap.push_back(measureBatchNsPerOp(utf8Input.size(), [&]() {
                auto r = TianShu::Text::Utf::transcode(utf8Input, utf16Out, maps, true);
                sink += r.mappingsWritten();
            }));
        };
        if ((b & 1u) == 0u) { runA(); runB(); } else { runB(); runA(); }
    }
    const auto sUtfNoMap = computeStats(utfNoMap);
    const auto sUtfWithMap = computeStats(utfWithMap);

    // 2. Paired temporary allocation: std::pmr::monotonic vs Arena vs Arena+Budget vs Arena+Hierarchy(d=3)
    constexpr std::size_t kAllocOps = 2000;
    std::vector<double> pmrMono, arenaBare, arenaBudget, arenaHier;
    for (std::size_t b = 0; b < kBatches; ++b) {
        pmrMono.push_back(measureBatchNsPerOp(kAllocOps, [&]() {
            std::pmr::monotonic_buffer_resource mono(65536);
            for (std::size_t i = 0; i < kAllocOps; ++i) {
                sink += reinterpret_cast<std::uintptr_t>(mono.allocate(32, 8)) & 1u;
            }
        }));
        arenaBare.push_back(measureBatchNsPerOp(kAllocOps, [&]() {
            TianShu::Memory::Arena arena({.upstream = std::pmr::new_delete_resource(), .blockSize = 65536});
            auto m = arena.mark();
            for (std::size_t i = 0; i < kAllocOps; ++i) {
                auto p = arena.allocate(32, 8);
                sink += p ? p->size() : 0;
            }
            (void)arena.rewind(*m);
        }));
        arenaBudget.push_back(measureBatchNsPerOp(kAllocOps, [&]() {
            TianShu::Resources::Budget budget(1ULL << 20);
            TianShu::Memory::BudgetedResource<TianShu::Resources::Budget> br(budget, *std::pmr::new_delete_resource());
            TianShu::Memory::Arena arena({.upstream = &br, .blockSize = 65536});
            auto m = arena.mark();
            for (std::size_t i = 0; i < kAllocOps; ++i) {
                auto p = arena.allocate(32, 8);
                sink += p ? p->size() : 0;
            }
            (void)arena.rewind(*m);
        }));
        arenaHier.push_back(measureBatchNsPerOp(kAllocOps, [&]() {
            auto root = TianShu::Resources::BudgetNode::createRoot(1ULL << 20);
            auto mid = root->createChild(1ULL << 20);
            auto leaf = mid->createChild(1ULL << 20);
            TianShu::Memory::BudgetedResource<TianShu::Resources::BudgetNode> br(*leaf, *std::pmr::new_delete_resource());
            TianShu::Memory::Arena arena({.upstream = &br, .blockSize = 65536});
            auto m = arena.mark();
            for (std::size_t i = 0; i < kAllocOps; ++i) {
                auto p = arena.allocate(32, 8);
                sink += p ? p->size() : 0;
            }
            (void)arena.rewind(*m);
        }));
    }
    const auto sPmrMono = computeStats(pmrMono);
    const auto sArenaBare = computeStats(arenaBare);
    const auto sArenaBudget = computeStats(arenaBudget);
    const auto sArenaHier = computeStats(arenaHier);

    // 3. Buffer O(1) slice & IO.FileReader vs IO.FileMapping (64 KiB file, 4 KiB reads)
#if defined(_WIN32)
    const auto pidVal = static_cast<unsigned long long>(::_getpid());
#else
    const auto pidVal = static_cast<unsigned long long>(::getpid());
#endif
    const auto tmpFile = std::filesystem::temp_directory_path() / ("tianshu_bench_" + std::to_string(pidVal) + ".bin");
    std::vector<std::byte> fileData(65536, std::byte{0x42});
    {
        std::ofstream ofs(tmpFile, std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char*>(fileData.data()), static_cast<std::streamsize>(fileData.size()));
    }
    auto origBuf = TianShu::Buffers::Buffer::copyFrom(fileData);
    constexpr std::size_t kSliceOps = 10000;
    std::vector<double> bufSlice;
    for (std::size_t b = 0; b < kBatches; ++b) {
        bufSlice.push_back(measureBatchNsPerOp(kSliceOps, [&]() {
            for (std::size_t i = 0; i < kSliceOps; ++i) {
                auto sl = origBuf->slice(i & 1023u, 64);
                sink += sl->size();
            }
        }));
    }
    const auto sBufSlice = computeStats(bufSlice);

    auto fr = TianShu::IO::FileReader::open(tmpFile);
    auto f = TianShu::IO::File::open(tmpFile);
    auto fm = TianShu::IO::FileMapping::mapReadOnly(*f, 0, fileData.size(), {.stability = TianShu::IO::MappingStability::ExternalRangeGuaranteed});
    std::vector<std::byte> chunk(4096);
    std::vector<double> fileReadNs, mmapSliceNs;
    for (std::size_t b = 0; b < kBatches; ++b) {
        fileReadNs.push_back(measureBatchNsPerOp(fileData.size(), [&]() {
            for (std::uint64_t off = 0; off < fileData.size(); off += 4096) {
                (void)TianShu::IO::read_exact(*fr, off, chunk);
                sink += static_cast<std::uint8_t>(chunk[0]);
            }
        }));
        mmapSliceNs.push_back(measureBatchNsPerOp(fileData.size(), [&]() {
            auto sl = fm->slice(0, fileData.size());
            const auto v = sl->view();
            for (std::size_t off = 0; off < v.size(); off += 4096) {
                sink += static_cast<std::uint8_t>(v[off]);
            }
        }));
    }
    fm->close();
    (void)f->close();
    fr->close();
    std::filesystem::remove(tmpFile);
    const auto sFileRead = computeStats(fileReadNs);
    const auto sMmapRead = computeStats(mmapSliceNs);

    // 4. HandleTable acquire + Lease release & Tasks.Scope inline submit/drain
    TianShu::HandleTable ht;
    auto h = ht.emplace<std::uint64_t>(12345ULL);
    constexpr std::size_t kHandleOps = 5000;
    std::vector<double> handleAcqNs;
    for (std::size_t b = 0; b < kBatches; ++b) {
        handleAcqNs.push_back(measureBatchNsPerOp(kHandleOps, [&]() {
            for (std::size_t i = 0; i < kHandleOps; ++i) {
                auto a = ht.acquire<std::uint64_t>(*h);
                sink += a->get();
            }
        }));
    }
    const auto sHandleAcq = computeStats(handleAcqNs);

    struct BenchJob
    {
        volatile std::uint64_t* s;
        void run() noexcept { *s = *s + 1; }
        void cancel() noexcept {}
        void fail() noexcept {}
    };
    struct InlineBenchExec
    {
        std::expected<void, TianShu::Tasks::SubmitError> submit(
            BenchJob& j, std::stop_token, std::optional<std::chrono::steady_clock::time_point>) noexcept
        { j.run(); return {}; }
        std::expected<void, TianShu::Tasks::SubmitError> submitTracked(
            BenchJob& j, std::stop_token, std::optional<std::chrono::steady_clock::time_point>,
            std::move_only_function<void() noexcept>& ex) noexcept
        { j.run(); ex(); return {}; }
    };
    constexpr std::size_t kTaskOps = 2000;
    std::vector<double> scopeSubmitNs;
    for (std::size_t b = 0; b < kBatches; ++b) {
        scopeSubmitNs.push_back(measureBatchNsPerOp(kTaskOps, [&]() {
            TianShu::Tasks::Scope sc;
            InlineBenchExec ex;
            for (std::size_t i = 0; i < kTaskOps; ++i) {
                BenchJob j{&sink};
                (void)sc.submit(ex, j);
            }
            sc.requestClose();
            (void)sc.waitDrained();
        }));
    }
    const auto sScopeSubmit = computeStats(scopeSubmitNs);

    // Emit clean JSON
    std::printf("{\n");
#if defined(_WIN32)
    std::printf("  \"platform\": \"Windows-x86_64\",\n");
    std::printf("  \"build_type\": \"Release (/O2)\",\n");
    std::printf("  \"compiler\": \"Clang-CL 23.1.5 + MSVC STL 14.51 + LLD-Link 23.1.5\",\n");
#else
    std::printf("  \"platform\": \"Linux-x86_64\",\n");
    std::printf("  \"build_type\": \"Release (-O3)\",\n");
    std::printf("  \"compiler\": \"Clang 23.1.5 + libstdc++ 15 + LLD 23.1.5\",\n");
#endif
    std::printf("  \"batches\": %zu,\n", kBatches);
    std::printf("  \"sink_checksum\": %llu,\n", static_cast<unsigned long long>(sink));
    std::printf("  \"benchmarks\": {\n");
    printJsonEntry("text_utf8_to_utf16_no_map", "ns/input_byte", sUtfNoMap, 1000.0 / sUtfNoMap.p50Ns, "MB/s", true);
    printJsonEntry("text_utf8_to_utf16_with_map", "ns/input_byte", sUtfWithMap, 1000.0 / sUtfWithMap.p50Ns, "MB/s", true);
    printJsonEntry("alloc_std_pmr_monotonic", "ns/alloc", sPmrMono, 1e9 / sPmrMono.p50Ns, "ops/s", true);
    printJsonEntry("alloc_tianshu_arena_bare", "ns/alloc", sArenaBare, 1e9 / sArenaBare.p50Ns, "ops/s", true);
    printJsonEntry("alloc_tianshu_arena_budget", "ns/alloc", sArenaBudget, 1e9 / sArenaBudget.p50Ns, "ops/s", true);
    printJsonEntry("alloc_tianshu_arena_hierarchy_d3", "ns/alloc", sArenaHier, 1e9 / sArenaHier.p50Ns, "ops/s", true);
    printJsonEntry("buffer_o1_slice", "ns/slice", sBufSlice, 1e9 / sBufSlice.p50Ns, "ops/s", true);
    printJsonEntry("io_file_reader_4k", "ns/byte", sFileRead, 1000.0 / sFileRead.p50Ns, "MB/s", true);
    printJsonEntry("io_file_mapping_4k", "ns/byte", sMmapRead, 1000.0 / sMmapRead.p50Ns, "MB/s", true);
    printJsonEntry("handles_acquire_release", "ns/op", sHandleAcq, 1e9 / sHandleAcq.p50Ns, "ops/s", true);
    printJsonEntry("tasks_scope_submit_tracked_inline", "ns/task", sScopeSubmit, 1e9 / sScopeSubmit.p50Ns, "ops/s", false);
    std::printf("  }\n}\n");
    return 0;
}
