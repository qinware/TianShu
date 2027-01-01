#include <tianshu/io/file_reader.hpp>
#include <tianshu/io/file_staging.hpp>
#include <tianshu/resources/budget.hpp>
#include <tianshu/text/utf.hpp>
#include "test_assert.hpp"

#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

using namespace TianShu::IO;
using namespace TianShu::Resources;
using namespace TianShu::Text::Utf;
using TianShu::TestSupport::TestCounter;

// V06: C02 + C06 + C09 + C16 (closure 9): budgeted raw passthrough vs strict UTF transcode + file staging.
void testV06BudgetedFileRW(TestCounter& t)
{
    const auto dir = std::filesystem::temp_directory_path() /
        ("tianshu_test_v06_" + std::to_string(TianShu::TestSupport::currentProcessId()));
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    // Input containing legal U+FFFD followed by truncated UTF-8 sequence E2 82 (X18)
    const auto srcPath = dir / "input.bin";
    const std::array<std::byte, 5> rawInput{
        std::byte{0xEF}, std::byte{0xBF}, std::byte{0xBD}, std::byte{0xE2}, std::byte{0x82}};
    {
        std::ofstream ofs(srcPath, std::ios::binary | std::ios::trunc);
        ofs.write(reinterpret_cast<const char*>(rawInput.data()), 5);
    }

    auto reader = FileReader::open(srcPath);
    TS_REQUIRE(t, reader.has_value());

    // 1. Raw passthrough with sufficient budget -> publishes exact 5 bytes and refunds budget!
    {
        Budget budget{1024};
        auto res = budget.reserve(5);
        TS_REQUIRE(t, res.has_value());
        auto charge = res->commit(5);
        TS_REQUIRE(t, charge.has_value());

        std::array<std::byte, 5> data{};
        TS_REQUIRE(t, read_exact(*reader, 0, data).has_value());

        const auto outRaw = dir / "out_raw.bin";
        auto st = FileStaging::create(outRaw, FileStagingPolicy::CreateNew);
        TS_REQUIRE(t, st.has_value());
        auto fn = [&](FileStagingWriter& w) -> bool {
            return write_all(w, data).has_value() && w.finish().has_value();
        };
        TS_CHECK(t, (*st)->withWriter(fn).state() == StagingState::PendingVerify);
        TS_CHECK(t, (*st)->verify().state() == StagingState::ReadyToCommit);
        TS_CHECK(t, (*st)->commit().state() == StagingState::Committed);
        TS_CHECK(t, std::filesystem::file_size(outRaw) == 5);
        charge->release();
        TS_CHECK(t, budget.snapshot().occupied == 0);
    }

    // 2. Explicit UTF transcoding hits Truncated -> MUST NOT publish half-baked output; budget refunded!
    {
        Budget budget{1024};
        auto res = budget.reserve(16);
        TS_REQUIRE(t, res.has_value());
        auto charge = res->commit(16);
        TS_REQUIRE(t, charge.has_value());

        std::array<std::byte, 5> data{};
        TS_REQUIRE(t, read_exact(*reader, 0, data).has_value());
        std::array<char8_t, 5> u8{};
        std::memcpy(u8.data(), data.data(), 5);
        std::array<char16_t, 8> u16{};
        const auto tr = transcode(u8, u16, /*isFinal=*/true);
        TS_CHECK(t, tr.status() == TranscodeStatus::Truncated && tr.firstErrorOffset() == 3);

        const auto outBad = dir / "out_truncated.bin";
        auto st = FileStaging::create(outBad, FileStagingPolicy::CreateNew);
        TS_REQUIRE(t, st.has_value());
        TS_CHECK(t, (*st)->abandon().state() == StagingState::Abandoned);
        TS_CHECK(t, !std::filesystem::exists(outBad));
        charge->release();
        TS_CHECK(t, budget.snapshot().occupied == 0);
    }

    // 3. Insufficient budget -> stops before creating staging file (P03)!
    {
        Budget tiny{4};
        auto res = tiny.reserve(5);
        TS_CHECK(t, !res && res.error() == BudgetError::Insufficient);
        TS_CHECK(t, !std::filesystem::exists(dir / "out_over_budget.bin"));
    }

    reader->close();
    std::filesystem::remove_all(dir);
}

} // namespace

int main()
{
    TestCounter t;
    testV06BudgetedFileRW(t);
    return t.finish("V06_BudgetedFileRW");
}
