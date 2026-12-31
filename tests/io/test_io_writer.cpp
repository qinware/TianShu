#include <tianshu/io/writer.hpp>
#include "test_assert.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <vector>

namespace {

using namespace TianShu::IO;
using TianShu::TestSupport::TestCounter;

// Short-writing target (accepts maxStep bytes per call)
struct ShortWriter
{
    std::size_t maxStep = 2;
    std::vector<std::byte> output{};
    bool finished = false;
    std::optional<WriteError> latchedError{};
    int finishCalls = 0;

    explicit ShortWriter(std::size_t step) noexcept : maxStep(step) {}

    std::expected<std::size_t, WriteError> write(std::span<const std::byte> src) noexcept
    {
        if (finished || latchedError.has_value()) {
            return std::unexpected(WriteError::closed());
        }
        if (src.empty()) {
            return std::size_t{0};
        }
        const std::size_t n = std::min(src.size(), maxStep);
        output.insert(output.end(), src.begin(), src.begin() + static_cast<std::ptrdiff_t>(n));
        return n;
    }

    std::expected<void, WriteError> finish() noexcept
    {
        if (latchedError.has_value()) {
            return std::unexpected(*latchedError);
        }
        if (finished) {
            return {};
        }
        ++finishCalls;
        finished = true;
        return {};
    }
};

// Fault-injecting writer testing M03 & X19 cases
struct FaultWriter
{
    enum class Mode { KnownPrefixFail, UnknownProgressFail, ZeroNoFail, OverCount, FinishFail };
    Mode mode = Mode::KnownPrefixFail;
    int writeCalls = 0;
    int finishCalls = 0;
    std::optional<WriteError> latched{};

    explicit FaultWriter(Mode m) noexcept : mode(m) {}

    std::expected<std::size_t, WriteError> write(std::span<const std::byte> src) noexcept
    {
        if (latched.has_value()) {
            return std::unexpected(WriteError::closed());
        }
        ++writeCalls;
        switch (mode) {
        case Mode::KnownPrefixFail:
            latched = WriteError::writeFailure(WriteErrc::TargetFailure, std::size_t{1}, 5);
            return std::unexpected(*latched);
        case Mode::UnknownProgressFail:
            latched = WriteError::writeFailure(WriteErrc::TargetFailure, std::nullopt, 5);
            return std::unexpected(*latched);
        case Mode::ZeroNoFail:
            return std::size_t{0};
        case Mode::OverCount:
            return src.size() + 1;
        case Mode::FinishFail:
            return src.size();
        }
        return std::unexpected(WriteError::closed());
    }

    std::expected<void, WriteError> finish() noexcept
    {
        if (latched.has_value()) {
            return std::unexpected(*latched);
        }
        ++finishCalls;
        if (mode == Mode::FinishFail) {
            latched = WriteError::finishFailure(WriteErrc::TargetFailure, 28);
            return std::unexpected(*latched);
        }
        return {};
    }
};

// M03 negative concept checks: mutable-span-only or throwing writers must be rejected!
struct MutableSpanOnlyWriter
{
    std::expected<std::size_t, WriteError> write(std::span<std::byte>) noexcept { return 0; }
    std::expected<void, WriteError> finish() noexcept { return {}; }
};
struct ThrowingWriter
{
    std::expected<std::size_t, WriteError> write(std::span<const std::byte>) { return 0; }
    std::expected<void, WriteError> finish() noexcept { return {}; }
};

static_assert(Writer<ShortWriter>);
static_assert(Writer<FaultWriter>);
static_assert(!Writer<const ShortWriter>);
static_assert(!Writer<volatile ShortWriter>);
static_assert(!Writer<MutableSpanOnlyWriter>);
static_assert(!Writer<ThrowingWriter>);

void testM03X19(TestCounter& t)
{
    const auto input = std::as_bytes(std::span{"ABCDE", 5});

    // Short write (2 + 2 + 1) vs full write produce identical output; repeat finish has no side effect
    ShortWriter wShort{2};
    ShortWriter wFull{100};
    TS_CHECK(t, write_all(wShort, input).has_value());
    TS_CHECK(t, write_all(wFull, input).has_value());
    TS_CHECK(t, wShort.output == wFull.output && wShort.output.size() == 5);
    TS_CHECK(t, wShort.finish().has_value() && wShort.finish().has_value() && wShort.finishCalls == 1);

    // Post-finish write returns closed() with accepted == 0 without changing finish state
    auto postWrite = wShort.write(input);
    TS_CHECK(t, !postWrite && postWrite.error() == WriteError::closed() &&
        postWrite.error().accepted() == std::size_t{0});
    TS_CHECK(t, wShort.finish().has_value());

    // Known prefix failure vs unknown progress failure (X19)
    {
        FaultWriter fw{FaultWriter::Mode::KnownPrefixFail};
        auto r = write_all(fw, input);
        TS_CHECK(t, !r && r.error().phase() == WritePhase::Write &&
            r.error().accepted() == std::size_t{1} && fw.writeCalls == 1);
    }
    {
        FaultWriter fw{FaultWriter::Mode::UnknownProgressFail};
        auto r = write_all(fw, input);
        TS_CHECK(t, !r && r.error().phase() == WritePhase::Write &&
            !r.error().accepted().has_value() && fw.writeCalls == 1);
    }
    // Zero-on-nonempty & overcount -> InvalidResponse with unknown progress, stop immediately (no finish)
    {
        FaultWriter fw{FaultWriter::Mode::ZeroNoFail};
        auto r = write_all(fw, input);
        TS_CHECK(t, !r && r.error().reason() == WriteErrc::InvalidResponse &&
            !r.error().accepted().has_value() && fw.writeCalls == 1 && fw.finishCalls == 0);
    }
    {
        FaultWriter fw{FaultWriter::Mode::OverCount};
        auto r = write_all(fw, input);
        TS_CHECK(t, !r && r.error().reason() == WriteErrc::InvalidResponse &&
            !r.error().accepted().has_value() && fw.writeCalls == 1 && fw.finishCalls == 0);
    }
    // Finish failure preserves phase=Finish, accepted=nullopt, and repeats same error without second side effect
    {
        FaultWriter fw{FaultWriter::Mode::FinishFail};
        TS_CHECK(t, write_all(fw, input).has_value());
        auto f1 = fw.finish();
        auto f2 = fw.finish();
        TS_CHECK(t, !f1 && f1.error().phase() == WritePhase::Finish &&
            !f1.error().accepted().has_value() && f1.error().nativeCode() == 28);
        TS_CHECK(t, !f2 && f2.error() == f1.error() && fw.finishCalls == 1);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testM03X19(t);
    return t.finish("C13_IO_Writer");
}
