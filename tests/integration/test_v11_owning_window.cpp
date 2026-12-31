#include <tianshu/buffers.hpp>
#include <tianshu/io/buffered.hpp>
#include <tianshu/io/reader.hpp>
#include "io/memory_reader.hpp"
#include "test_assert.hpp"

#include <array>
#include <cstddef>
#include <optional>

namespace {

using namespace TianShu::Buffers;
using namespace TianShu::IO;
using TianShu::TestSupport::TestCounter;

// Counting wrapper around MemoryReader to observe exact underlying read counts & bytes (P05).
struct CountingMemoryReader
{
    MemoryReader inner;
    int calls = 0;
    std::size_t bytesRead = 0;

    std::expected<ReadResult, ReadError> readAt(
        std::uint64_t offset, std::span<std::byte> target) noexcept
    {
        ++calls;
        auto r = inner.readAt(offset, target);
        if (r.has_value()) {
            bytesRead += r->count;
        }
        return r;
    }
};
static_assert(Reader<CountingMemoryReader>);

struct WindowGuard
{
    struct Ret { std::uint64_t ver = 0; };
    struct Proof
    {
        std::size_t pref = 0;
        std::size_t lim = 0;
        std::optional<Ret> r;
        bool direct() const noexcept { return false; }
        std::size_t prefix() const noexcept { return pref; }
        std::size_t limit() const noexcept { return lim; }
        std::optional<Ret> retention() const noexcept { return r; }
    };

    std::uint64_t version = 1;
    bool revoked = false;

    std::expected<Proof, ReadError> acquire(std::uint64_t, std::size_t n, std::size_t c) noexcept
    {
        if (revoked) return std::unexpected(ReadError{ReadErrc::PermissionDenied});
        return Proof{n, c, Ret{version}};
    }
    std::expected<bool, ReadError> matches(const Proof&, const Ret& saved) noexcept
    {
        return saved.ver == version;
    }
    std::expected<void, ReadError> check(const Proof&) noexcept { return {}; }
};

// V11: C04 + C23 (closure 4): P05 window=4 offsets 0,2,4 x 1 byte -> 2 reads/8 bytes vs passthrough 3 reads/3 bytes!
void testV11OwningWindow(TestCounter& t)
{
    std::array<std::byte, 8> raw{};
    for (std::size_t i = 0; i < 8; ++i) {
        raw[i] = static_cast<std::byte>(0xA0 + i);
    }

    auto buf = Buffer::copyFrom(raw);
    TS_REQUIRE(t, buf.has_value());
    auto mr1 = MemoryReader::fromBuffer(*buf);
    auto mr2 = MemoryReader::fromBuffer(std::move(*buf));
    TS_REQUIRE(t, mr1.has_value() && mr2.has_value());

    // Buffered window capacity = 4
    CountingMemoryReader src1{std::move(*mr1)};
    WindowGuard g1;
    BufferedReader<CountingMemoryReader, WindowGuard> win{src1, g1, 4};

    std::byte b0{}, b2{}, b4{};
    TS_CHECK(t, win.readAt(0, {&b0, 1}).has_value() && b0 == std::byte{0xA0});
    TS_CHECK(t, win.readAt(2, {&b2, 1}).has_value() && b2 == std::byte{0xA2});
    TS_CHECK(t, win.readAt(4, {&b4, 1}).has_value() && b4 == std::byte{0xA4});
    TS_CHECK(t, src1.calls == 2 && src1.bytesRead == 8);

    // Revoke permission -> PermissionDenied, no stale bytes
    g1.revoked = true;
    std::byte bx{};
    auto rev = win.readAt(5, {&bx, 1});
    TS_CHECK(t, !rev && rev.error().code == ReadErrc::PermissionDenied);
    g1.revoked = false;

    // Version change -> drops old window & re-reads
    ++g1.version;
    TS_CHECK(t, win.readAt(5, {&bx, 1}).has_value() && bx == std::byte{0xA5} && src1.calls == 3);

    // Passthrough (capacity = 0)
    CountingMemoryReader src2{std::move(*mr2)};
    BufferedReader<CountingMemoryReader> pass{src2, 0};
    TS_CHECK(t, pass.readAt(0, {&b0, 1}).has_value());
    TS_CHECK(t, pass.readAt(2, {&b2, 1}).has_value());
    TS_CHECK(t, pass.readAt(4, {&b4, 1}).has_value());
    TS_CHECK(t, src2.calls == 3 && src2.bytesRead == 3);
}

} // namespace

int main()
{
    TestCounter t;
    testV11OwningWindow(t);
    return t.finish("V11_OwningWindow");
}
