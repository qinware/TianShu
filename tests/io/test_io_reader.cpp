#include <tianshu/io/reader.hpp>
#include "test_assert.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <initializer_list>
#include <limits>
#include <memory>
#include <span>
#include <vector>

namespace {

using namespace TianShu::IO;
using TianShu::TestSupport::TestCounter;

// Minimal external segmented source (max 2 bytes per call)
struct SegmentedSource
{
    std::span<const std::byte> data;
    mutable int calls = 0;

    std::expected<ReadResult, ReadError> readAt(
        std::uint64_t offset, std::span<std::byte> target) const noexcept
    {
        ++calls;
        if (target.size() > std::numeric_limits<std::uint64_t>::max() - offset) {
            return std::unexpected(ReadError{ReadErrc::InvalidRange});
        }
        if (target.empty()) {
            return ReadResult{0, false};
        }
        if (offset >= data.size()) {
            return ReadResult{0, true};
        }
        const auto rest = data.subspan(static_cast<std::size_t>(offset));
        const auto n = std::min({rest.size(), target.size(), std::size_t{2}});
        std::copy_n(rest.begin(), n, target.begin());
        return ReadResult{n, n == rest.size()};
    }
};

// A07: dual scalar + initializer_list overloads must select scalar overload!
struct DualScalarAndListSource
{
    mutable int scalarCalls = 0;
    mutable int listCalls = 0;

    std::expected<ReadResult, ReadError> readAt(
        std::uint64_t, std::span<std::byte> target) const noexcept
    {
        ++scalarCalls;
        if (!target.empty()) {
            target[0] = std::byte{1};
            return ReadResult{1, true};
        }
        return ReadResult{0, false};
    }

    std::expected<ReadResult, ReadError> readAt(
        std::initializer_list<std::uint64_t>, std::span<std::byte> target) const noexcept
    {
        ++listCalls;
        if (!target.empty()) {
            target[0] = std::byte{99};
            return ReadResult{1, true};
        }
        return ReadResult{0, false};
    }
};

// A07: negative concept test types
struct NarrowOnlySource
{
    std::expected<ReadResult, ReadError> readAt(std::uint32_t, std::span<std::byte>) const noexcept
    {
        return ReadResult{0, true};
    }
};

struct NarrowPlusListSource
{
    std::expected<ReadResult, ReadError> readAt(std::uint32_t, std::span<std::byte>) const noexcept
    {
        return ReadResult{0, true};
    }
    std::expected<ReadResult, ReadError> readAt(
        std::initializer_list<std::uint64_t>, std::span<std::byte>) const noexcept
    {
        return ReadResult{0, true};
    }
};

struct ListOnlySource
{
    std::expected<ReadResult, ReadError> readAt(
        std::initializer_list<std::uint64_t>, std::span<std::byte>) const noexcept
    {
        return ReadResult{0, true};
    }
};

struct MutableSpanRefSource
{
    std::expected<ReadResult, ReadError> readAt(std::uint64_t, std::span<std::byte>&) const noexcept
    {
        return ReadResult{0, true};
    }
};

struct ThrowingSource
{
    std::expected<ReadResult, ReadError> readAt(std::uint64_t, std::span<std::byte>) const
    {
        return ReadResult{0, true};
    }
};

struct WrongReturnSource
{
    bool readAt(std::uint64_t, std::span<std::byte>) const noexcept { return true; }
};

struct MutableOnlySource
{
    std::expected<ReadResult, ReadError> readAt(std::uint64_t, std::span<std::byte>) noexcept
    {
        return ReadResult{0, true};
    }
};

// M01: normal inheritance vs virtual inheritance
struct BaseReaderImpl
{
    std::expected<ReadResult, ReadError> readAt(std::uint64_t, std::span<std::byte>) const noexcept
    {
        return ReadResult{0, true};
    }
};
struct NormalDerivedSource : BaseReaderImpl {};
struct VirtualDerivedSource : virtual BaseReaderImpl {};

// A07: qualified sources with wide + volatile narrow overloads
struct QualifiedSource
{
    mutable std::uint64_t lastOffset = 0;

    std::expected<ReadResult, ReadError> readAt(
        std::uint64_t offset, std::span<std::byte>) const noexcept
    {
        lastOffset = offset;
        return ReadResult{0, true};
    }

    std::expected<ReadResult, ReadError> readAt(
        std::uint32_t, std::span<std::byte>) const volatile noexcept
    {
        return ReadResult{0, true};
    }
};

// M01: mutable overload with default arg vs const overload
struct DefaultArgOverloadSource
{
    std::expected<ReadResult, ReadError> readAt(
        std::uint64_t, std::span<std::byte> target) const noexcept
    {
        if (!target.empty()) {
            target[0] = std::byte{1};
            return ReadResult{1, true};
        }
        return ReadResult{0, false};
    }
    std::expected<ReadResult, ReadError> readAt(
        std::uint64_t, std::span<std::byte> target, int = 0) noexcept
    {
        if (!target.empty()) {
            target[0] = std::byte{2};
            return ReadResult{1, true};
        }
        return ReadResult{0, false};
    }
};

// Static concept assertions (A07 + M01)
static_assert(Reader<SegmentedSource>);
static_assert(Reader<const SegmentedSource>);
static_assert(Reader<DualScalarAndListSource>);
static_assert(Reader<MutableOnlySource>);
static_assert(!Reader<const MutableOnlySource>);
static_assert(!Reader<NarrowOnlySource>);
static_assert(!Reader<NarrowPlusListSource>);
static_assert(!Reader<ListOnlySource>);
static_assert(!Reader<MutableSpanRefSource>);
static_assert(!Reader<ThrowingSource>);
static_assert(!Reader<WrongReturnSource>);
static_assert(!Reader<volatile QualifiedSource>);
static_assert(!Reader<const volatile QualifiedSource>);
static_assert(Reader<QualifiedSource>);
static_assert(Reader<const QualifiedSource>);
static_assert(Reader<NormalDerivedSource>);
static_assert(!Reader<VirtualDerivedSource>);

// M01: Faulty/protocol-violating sources
struct MisbehavingSource
{
    enum class Mode { ZeroNoEnd, OverCount, ReturnIncomplete, ReturnSourceFailure, ReturnNative };
    Mode mode = Mode::ZeroNoEnd;
    int calls = 0;

    std::expected<ReadResult, ReadError> readAt(
        std::uint64_t, std::span<std::byte> target) noexcept
    {
        ++calls;
        switch (mode) {
        case Mode::ZeroNoEnd:
            return ReadResult{0, false};
        case Mode::OverCount:
            return ReadResult{target.size() + 1, false};
        case Mode::ReturnIncomplete:
            return std::unexpected(ReadError{ReadErrc::Incomplete, 42});
        case Mode::ReturnSourceFailure:
            return std::unexpected(ReadError{ReadErrc::SourceFailure, 77});
        case Mode::ReturnNative:
            return std::unexpected(ReadError{ReadErrc::PermissionDenied, 13});
        }
        return std::unexpected(ReadError{ReadErrc::SourceFailure});
    }
};

// X19: boolean-only legacy adapter distinguishes full-guarantee vs unknown partial delivery
struct BoolAdapterSource
{
    bool guaranteesFullOnTrue = true;
    bool nextSuccess = true;
    std::byte fillByte{0x5A};

    std::expected<ReadResult, ReadError> readAt(
        std::uint64_t, std::span<std::byte> target) const noexcept
    {
        if (target.empty()) {
            return ReadResult{0, false};
        }
        if (!guaranteesFullOnTrue) {
            // Cannot prove exact delivered byte count -> must NOT claim full or EOF!
            return std::unexpected(ReadError{ReadErrc::SourceFailure});
        }
        if (!nextSuccess) {
            return std::unexpected(ReadError{ReadErrc::SourceFailure});
        }
        std::ranges::fill(target, fillByte);
        return ReadResult{target.size(), false};
    }
};

// M01: Consistent-snapshot wrapper verifying error precedence with version verifier
template<Reader R, class VerifyFn>
std::expected<void, ReadError> readExactWithVersionCheck(
    R& source, std::uint64_t offset, std::span<std::byte> target, VerifyFn&& verify) noexcept
{
    if (target.empty()) {
        return {};
    }
    if (target.size() > std::numeric_limits<std::uint64_t>::max() - offset) {
        return std::unexpected(ReadError{ReadErrc::InvalidRange});
    }
    auto res = read_exact(source, offset, target);
    // Recheck ONLY on success or valid Incomplete; NEVER on SourceFailure or InvalidResponse!
    if (res.has_value() || res.error().code == ReadErrc::Incomplete) {
        auto v = verify();
        if (!v) {
            if (v.error().code == ReadErrc::Incomplete) {
                return std::unexpected(ReadError{ReadErrc::InvalidResponse});
            }
            return std::unexpected(v.error());
        }
    }
    return res;
}

void testExhaustiveShortReads(TestCounter& t)
{
    // Exhaustive matrix: len 0..16, offset 0..17, req 0..16 (5202 combinations)
    std::array<std::byte, 16> backing{};
    for (std::size_t i = 0; i < backing.size(); ++i) {
        backing[i] = static_cast<std::byte>(i + 1);
    }

    int checked = 0;
    for (std::size_t len = 0; len <= 16; ++len) {
        SegmentedSource src{std::span<const std::byte>{backing.data(), len}};
        for (std::uint64_t off = 0; off <= 17; ++off) {
            for (std::size_t req = 0; req <= 16; ++req) {
                std::array<std::byte, 18> buf{};
                buf.fill(std::byte{0xEE});
                auto target = std::span<std::byte>{buf.data() + 1, req};
                auto r = read_exact(src, off, target);
                ++checked;
                // Guard sentinels never overwritten
                TS_CHECK(t, buf[0] == std::byte{0xEE} && buf[1 + req] == std::byte{0xEE});
                if (req == 0 || (off <= len && req <= len - off)) {
                    TS_CHECK(t, r.has_value());
                    if (req > 0) {
                        TS_CHECK(t, std::ranges::equal(
                            target, std::span<const std::byte>{backing.data() + off, req}));
                    }
                } else {
                    TS_CHECK(t, !r.has_value() && r.error().code == ReadErrc::Incomplete);
                }
            }
        }
    }
    TS_CHECK(t, checked == 5202);
}

void testRangeAndProtocolViolations(TestCounter& t)
{
    const std::array<std::byte, 5> data{
        std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}, std::byte{5}};
    SegmentedSource src{data};

    // 5 bytes read in 3 calls: (0,5) -> 2, (2,3) -> 2, (4,1) -> 1
    std::array<std::byte, 5> out{};
    auto ok = read_exact(src, 0, out);
    TS_CHECK(t, ok.has_value() && src.calls == 3 && std::ranges::equal(data, out));

    // Max offset empty succeeds with 0 underlying calls; 1 byte fails InvalidRange with 0 calls
    src.calls = 0;
    const auto umax = std::numeric_limits<std::uint64_t>::max();
    std::byte single{};
    TS_CHECK(t, read_exact(src, umax, {}).has_value() && src.calls == 0);
    auto ov = read_exact(src, umax, std::span<std::byte>{&single, 1});
    TS_CHECK(t, !ov && ov.error().code == ReadErrc::InvalidRange && src.calls == 0);

    // Offset 2^32 (A07)
    QualifiedSource q;
    const std::uint64_t bigOff = 4294967296ULL;
    auto qr = read_exact(q, bigOff, std::span<std::byte>{&single, 1});
    TS_CHECK(t, !qr && qr.error().code == ReadErrc::Incomplete && q.lastOffset == bigOff);

    // Scalar vs initializer_list overload (A07)
    DualScalarAndListSource dual;
    std::byte mark{};
    auto dr = read_exact(dual, 1, std::span<std::byte>{&mark, 1});
    TS_CHECK(t, dr.has_value() && mark == std::byte{1} && dual.scalarCalls == 1 && dual.listCalls == 0);

    // Default-arg mutable vs const overload (M01)
    DefaultArgOverloadSource defMut;
    const DefaultArgOverloadSource& defConst = defMut;
    std::byte m1{}, m2{};
    TS_CHECK(t, read_exact(defMut, 0, std::span<std::byte>{&m1, 1}).has_value() && m1 == std::byte{2});
    TS_CHECK(t, read_exact(defConst, 0, std::span<std::byte>{&m2, 1}).has_value() && m2 == std::byte{1});

    // Protocol violations (M01)
    {
        MisbehavingSource s{MisbehavingSource::Mode::ZeroNoEnd};
        auto r = read_exact(s, 0, std::span<std::byte>{&single, 1});
        TS_CHECK(t, !r && r.error().code == ReadErrc::InvalidResponse && s.calls == 1);
    }
    {
        MisbehavingSource s{MisbehavingSource::Mode::OverCount};
        auto r = read_exact(s, 0, std::span<std::byte>{&single, 1});
        TS_CHECK(t, !r && r.error().code == ReadErrc::InvalidResponse && s.calls == 1);
    }
    {
        MisbehavingSource s{MisbehavingSource::Mode::ReturnIncomplete};
        auto r = read_exact(s, 0, std::span<std::byte>{&single, 1});
        TS_CHECK(t, !r && r.error().code == ReadErrc::InvalidResponse &&
            !r.error().nativeCode.has_value() && s.calls == 1);
    }
    {
        MisbehavingSource s{MisbehavingSource::Mode::ReturnNative};
        auto r = read_exact(s, 0, std::span<std::byte>{&single, 1});
        TS_CHECK(t, !r && r.error().code == ReadErrc::PermissionDenied &&
            r.error().nativeCode == 13 && s.calls == 1);
    }

    // M01 version recheck matrix
    {
        int verifyCalls = 0;
        SegmentedSource shortSrc{std::span<const std::byte>{data.data(), 2}};
        std::array<std::byte, 5> dst{};
        // Incomplete + unchanged -> Incomplete (verify called once)
        auto r1 = readExactWithVersionCheck(shortSrc, 0, dst, [&]() -> std::expected<void, ReadError> {
            ++verifyCalls;
            return {};
        });
        TS_CHECK(t, !r1 && r1.error().code == ReadErrc::Incomplete && verifyCalls == 1);

        // Incomplete + changed -> SourceChanged
        verifyCalls = 0;
        auto r2 = readExactWithVersionCheck(shortSrc, 0, dst, [&]() -> std::expected<void, ReadError> {
            ++verifyCalls;
            return std::unexpected(ReadError{ReadErrc::SourceChanged});
        });
        TS_CHECK(t, !r2 && r2.error().code == ReadErrc::SourceChanged && verifyCalls == 1);

        // SourceFailure -> original error kept, verify NOT called
        verifyCalls = 0;
        MisbehavingSource failSrc{MisbehavingSource::Mode::ReturnSourceFailure};
        auto r3 = readExactWithVersionCheck(failSrc, 0, dst, [&]() -> std::expected<void, ReadError> {
            ++verifyCalls;
            return std::unexpected(ReadError{ReadErrc::SourceChanged});
        });
        TS_CHECK(t, !r3 && r3.error().code == ReadErrc::SourceFailure &&
            r3.error().nativeCode == 77 && verifyCalls == 0);

        // ZeroNoEnd -> InvalidResponse, verify NOT called
        verifyCalls = 0;
        MisbehavingSource zeroSrc{MisbehavingSource::Mode::ZeroNoEnd};
        auto r4 = readExactWithVersionCheck(zeroSrc, 0, dst, [&]() -> std::expected<void, ReadError> {
            ++verifyCalls;
            return {};
        });
        TS_CHECK(t, !r4 && r4.error().code == ReadErrc::InvalidResponse && verifyCalls == 0);
    }

    // X19: bool-only adapter
    {
        BoolAdapterSource fullOk{true, true};
        std::array<std::byte, 4> dst{};
        TS_CHECK(t, read_exact(fullOk, 0, dst).has_value() && dst[3] == std::byte{0x5A});

        BoolAdapterSource partialUnknown{false, true};
        auto r = read_exact(partialUnknown, 0, dst);
        TS_CHECK(t, !r && r.error().code == ReadErrc::SourceFailure);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testExhaustiveShortReads(t);
    testRangeAndProtocolViolations(t);
    return t.finish("C01_IO_Reader");
}
