#include <tianshu/buffers.hpp>
#include <tianshu/io/file_staging.hpp>
#include <tianshu/resources/budget.hpp>
#include <tianshu/text/utf.hpp>
#include "test_assert.hpp"

#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

namespace {

using namespace TianShu::Buffers;
using namespace TianShu::IO;
using namespace TianShu::Resources;
using namespace TianShu::Text::Utf;
using TianShu::TestSupport::TestCounter;

// V07: C02 + C03 + C09 + C16 (closure 8): reserve budget, transcode to immutable Buffer slice, stage & publish.
void testV07ImmutableOutput(TestCounter& t)
{
    const auto dir = std::filesystem::temp_directory_path() /
        ("tianshu_test_v07_" + std::to_string(TianShu::TestSupport::currentProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    Budget budget{256};
    const std::array<char8_t, 6> utf8{
        u8'O', u8'K', char8_t{0xF0}, char8_t{0x9F}, char8_t{0x98}, char8_t{0x80}};
    std::array<char16_t, 8> utf16{};
    const auto tr = transcode(utf8, utf16, true);
    TS_REQUIRE(t, tr.status() == TranscodeStatus::Completed && tr.written() == 4);

    const std::size_t outBytes = tr.written() * sizeof(char16_t);
    auto r = budget.reserve(outBytes);
    TS_REQUIRE(t, r.has_value());
    auto c = r->commit(outBytes);
    TS_REQUIRE(t, c.has_value());

    // Freeze immutable Buffer and slice off first UTF-16 unit ('O' -> remaining 3 units = 6 bytes)
    auto fullBuf = Buffer::copyFrom(std::as_bytes(std::span<const char16_t>{utf16.data(), tr.written()}));
    TS_REQUIRE(t, fullBuf.has_value());
    auto slice = fullBuf->slice(sizeof(char16_t), 3 * sizeof(char16_t));
    TS_REQUIRE(t, slice.has_value());
    fullBuf = Buffer{}; // original owner dropped; slice keeps storage alive

    const auto outPath = dir / "immutable_out.u16";
    auto st = FileStaging::create(outPath, FileStagingPolicy::CreateNew);
    TS_REQUIRE(t, st.has_value());

    auto writeCb = [&](FileStagingWriter& w) -> bool {
        return write_all(w, slice->view()).has_value() && w.finish().has_value();
    };
    TS_CHECK(t, (*st)->withWriter(writeCb).state() == StagingState::PendingVerify);
    TS_CHECK(t, (*st)->verify().state() == StagingState::ReadyToCommit);
    const auto cr = (*st)->commit();
    TS_CHECK(t, cr.state() == StagingState::Committed && cr.durability() == DurabilityStatus::Confirmed);
    TS_CHECK(t, std::filesystem::file_size(outPath) == 6);

    // Release slice & budget charge cleanly
    slice = Buffer{};
    c->release();
    TS_CHECK(t, budget.snapshot().occupied == 0 && budget.snapshot().reserved == 0);

    std::filesystem::remove_all(dir);
}

} // namespace

int main()
{
    TestCounter t;
    testV07ImmutableOutput(t);
    return t.finish("V07_ImmutableOutput");
}
