#include <tianshu/io/buffered.hpp>
#include "test_assert.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace {

using namespace TianShu::IO;
using TianShu::TestSupport::TestCounter;

struct MockSource
{
    std::vector<std::byte> data;
    std::size_t failIfEndExceeds = std::numeric_limits<std::size_t>::max();
    int readCalls = 0;
    std::size_t totalBytesReturned = 0;
    std::vector<std::pair<std::uint64_t, std::size_t>> requests{};

    explicit MockSource(std::vector<std::byte> d) : data(std::move(d)) {}

    std::expected<ReadResult, ReadError> readAt(
        std::uint64_t offset, std::span<std::byte> target) noexcept
    {
        ++readCalls;
        requests.emplace_back(offset, target.size());
        if (target.size() > std::numeric_limits<std::uint64_t>::max() - offset) {
            return std::unexpected(ReadError{ReadErrc::InvalidRange});
        }
        if (target.empty()) {
            return ReadResult{0, false};
        }
        if (offset + target.size() > failIfEndExceeds) {
            // Whole-request failure when read-ahead crosses forbidden boundary (X04)!
            return std::unexpected(ReadError{ReadErrc::PermissionDenied});
        }
        if (offset >= data.size()) {
            return ReadResult{0, true};
        }
        const auto start = static_cast<std::size_t>(offset);
        const auto avail = data.size() - start;
        const auto n = std::min(avail, target.size());
        std::memcpy(target.data(), data.data() + start, n);
        totalBytesReturned += n;
        return ReadResult{n, n == avail};
    }
};
static_assert(Reader<MockSource>);

struct TestGuard
{
    struct Retention { std::uint64_t version = 0; };
    struct Proof
    {
        bool isDirect = false;
        std::size_t allowedPrefix = 0;
        std::size_t allowedLimit = 0;
        std::optional<Retention> ret;

        bool direct() const noexcept { return isDirect; }
        std::size_t prefix() const noexcept { return allowedPrefix; }
        std::size_t limit() const noexcept { return allowedLimit; }
        std::optional<Retention> retention() const noexcept { return ret; }
    };

    std::uint64_t currentVersion = 1;
    std::uint64_t boundVersion = 0; // 0 = unbound, >0 = bound to fixed version
    bool revoked = false;
    bool forceDirect = false;
    bool failWholeBeyond2 = false;
    std::size_t maxSafeReadAhead = 8;
    bool changeVersionOnCheck = false;
    bool throwOnCheck = false;

    std::expected<Proof, ReadError> acquire(std::uint64_t p, std::size_t n, std::size_t c) noexcept
    {
        if (revoked) {
            return std::unexpected(ReadError{ReadErrc::PermissionDenied});
        }
        if (boundVersion != 0 && currentVersion != boundVersion) {
            return std::unexpected(ReadError{ReadErrc::SourceChanged});
        }
        if (forceDirect) {
            return Proof{true, 0, 0, std::nullopt};
        }
        // X15: whole-request denial if request crosses authorized prefix (e.g. offset+n > 2)
        if (failWholeBeyond2 && (p + n > 2)) {
            return std::unexpected(ReadError{ReadErrc::PermissionDenied});
        }
        const std::size_t safeLim = std::max(n, std::min(c, maxSafeReadAhead));
        return Proof{false, n, safeLim, Retention{currentVersion}};
    }

    std::expected<bool, ReadError> matches(const Proof&, const Retention& saved) noexcept
    {
        if (saved.version != currentVersion) {
            if (boundVersion != 0) {
                return std::unexpected(ReadError{ReadErrc::SourceChanged});
            }
            return false; // unbound: invalidate & re-read
        }
        return true;
    }

    std::expected<void, ReadError> check(const Proof& proof)
    {
        if (throwOnCheck) {
            throw std::runtime_error("verifier threw");
        }
        if (changeVersionOnCheck) {
            ++currentVersion;
        }
        if (proof.ret.has_value() && proof.ret->version != currentVersion) {
            return std::unexpected(ReadError{ReadErrc::SourceChanged});
        }
        return {};
    }
};
static_assert(BufferGuard<TestGuard>);

// M02: reject temporary source or temporary guard!
static_assert(!std::is_constructible_v<BufferedReader<MockSource>, MockSource&&, std::size_t>);
static_assert(!std::is_constructible_v<BufferedReader<MockSource, TestGuard>, MockSource&&, TestGuard&, std::size_t>);
static_assert(!std::is_constructible_v<BufferedReader<MockSource, TestGuard>, MockSource&, TestGuard&&, std::size_t>);

void testP05M02X04X15(TestCounter& t)
{
    std::vector<std::byte> bytes8(8);
    for (std::size_t i = 0; i < 8; ++i) {
        bytes8[i] = static_cast<std::byte>(0x10 + i);
    }

    // 1. P05: capacity 4, offsets 0, 2, 4 x 1 byte -> 2 underlying reads returning 8 bytes;
    //    vs capacity 0 passthrough -> 3 underlying reads returning 3 bytes!
    {
        MockSource src{bytes8};
        TestGuard guard;
        BufferedReader<MockSource, TestGuard> br{src, guard, 4};

        std::byte b0{}, b2{}, b4{};
        auto r0 = br.readAt(0, {&b0, 1});
        auto r2 = br.readAt(2, {&b2, 1});
        auto r4 = br.readAt(4, {&b4, 1});
        TS_CHECK(t, r0.has_value() && r0->count == 1 && !r0->end && b0 == std::byte{0x10});
        TS_CHECK(t, r2.has_value() && r2->count == 1 && !r2->end && b2 == std::byte{0x12});
        TS_CHECK(t, r4.has_value() && r4->count == 1 && !r4->end && b4 == std::byte{0x14});
        TS_CHECK(t, src.readCalls == 2 && src.totalBytesReturned == 8);

        // Passthrough (capacity 0)
        MockSource srcPass{bytes8};
        BufferedReader<MockSource, TestGuard> pass{srcPass, guard, 0};
        TS_CHECK(t, pass.readAt(0, {&b0, 1}).has_value());
        TS_CHECK(t, pass.readAt(2, {&b2, 1}).has_value());
        TS_CHECK(t, pass.readAt(4, {&b4, 1}).has_value());
        TS_CHECK(t, srcPass.readCalls == 3 && srcPass.totalBytesReturned == 3);
    }

    // 2. X04: 1 byte readable, 4 bytes would fail as a whole -> guard caps maxSafeReadAhead=1 ->
    //    underlying receives ONLY a single 1-byte request (NOT 4-byte followed by retry)!
    {
        MockSource src{bytes8};
        src.failIfEndExceeds = 3;
        TestGuard guard;
        guard.maxSafeReadAhead = 1;
        BufferedReader<MockSource, TestGuard> br{src, guard, 4};
        std::byte b{};
        auto r = br.readAt(0, {&b, 1});
        TS_CHECK(t, r.has_value() && b == std::byte{0x10} &&
            src.readCalls == 1 && src.requests[0].second == 1);
    }

    // 3. M02 / X04 / X15: Permission revoke & version change invalidate window; whole-request denial does not return cached prefix!
    {
        MockSource src{bytes8};
        TestGuard guard;
        BufferedReader<MockSource, TestGuard> br{src, guard, 4};
        std::byte b{};
        TS_REQUIRE(t, br.readAt(0, {&b, 1}).has_value() && br.hasValidWindow());

        // X15: 2 bytes cached, 4-byte request requires whole authorization -> denied, NO cached prefix returned!
        guard.failWholeBeyond2 = true;
        std::array<std::byte, 4> four{};
        auto denied4 = br.readAt(0, four);
        TS_CHECK(t, !denied4 && denied4.error().code == ReadErrc::PermissionDenied && !br.hasValidWindow());
        guard.failWholeBeyond2 = false;

        // Refill then revoke permission -> PermissionDenied, ZERO underlying calls!
        TS_REQUIRE(t, br.readAt(0, {&b, 1}).has_value() && br.hasValidWindow());
        const int callsBeforeRevoke = src.readCalls;
        guard.revoked = true;
        auto rev = br.readAt(1, {&b, 1});
        TS_CHECK(t, !rev && rev.error().code == ReadErrc::PermissionDenied &&
            src.readCalls == callsBeforeRevoke && !br.hasValidWindow());
        guard.revoked = false;

        // Version change during copy check -> SourceChanged and window invalidated!
        TS_REQUIRE(t, br.readAt(0, {&b, 1}).has_value() && br.hasValidWindow());
        guard.changeVersionOnCheck = true;
        auto chg = br.readAt(1, {&b, 1});
        TS_CHECK(t, !chg && chg.error().code == ReadErrc::SourceChanged && !br.hasValidWindow());
        guard.changeVersionOnCheck = false;

        // Verifier throws -> SourceFailure and window invalidated!
        TS_REQUIRE(t, br.readAt(0, {&b, 1}).has_value() && br.hasValidWindow());
        guard.throwOnCheck = true;
        auto th = br.readAt(1, {&b, 1});
        TS_CHECK(t, !th && th.error().code == ReadErrc::SourceFailure && !br.hasValidWindow());
    }

    // 4. Prefetch reaches EOF on 4-byte source: delivering byte 0 does NOT set end; byte 3 DOES set end!
    {
        std::vector<std::byte> four{std::byte{1}, std::byte{2}, std::byte{3}, std::byte{4}};
        MockSource src{four};
        TestGuard guard;
        BufferedReader<MockSource, TestGuard> br{src, guard, 4};
        std::byte b{};
        auto r0 = br.readAt(0, {&b, 1});
        auto r3 = br.readAt(3, {&b, 1});
        TS_CHECK(t, r0.has_value() && !r0->end && b == std::byte{4});
        TS_CHECK(t, r3.has_value() && r3->end && src.readCalls == 1);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testP05M02X04X15(t);
    return t.finish("C23_IO_Buffered");
}
