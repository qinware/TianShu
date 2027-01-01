#include <tianshu/buffers.hpp>
#include <tianshu/resources/budget.hpp>

#include <cstddef>
#include <cstdint>

#if defined(_WIN32)
#define TS_TEST_A06_EXPORT __declspec(dllexport)
#else
#define TS_TEST_A06_EXPORT __attribute__((visibility("default")))
#endif

extern "C" TS_TEST_A06_EXPORT int ts_a06_plugin_b_run(int seed) noexcept
{
    TianShu::Resources::Budget budget(512);
    auto r = budget.reserve(128);
    if (!r) {
        return -1;
    }
    auto c = r->commit(128);
    if (!c) {
        return -2;
    }

    const std::byte data[] = {
        static_cast<std::byte>((seed * 2) & 0xFF),
        static_cast<std::byte>((seed * 3) & 0xFF)};
    auto buf = TianShu::Buffers::Buffer::copyFrom(data);
    if (!buf) {
        c->release();
        return -3;
    }

    const int sum = static_cast<int>(std::to_integer<unsigned char>(buf->view()[0])) +
                    static_cast<int>(std::to_integer<unsigned char>(buf->view()[1]));
    c->release();
    return (budget.snapshot().available() == 512) ? sum : -5;
}
