#ifndef TIANSHU_TESTS_SUPPORT_TEST_ASSERT_HPP
#define TIANSHU_TESTS_SUPPORT_TEST_ASSERT_HPP

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string_view>

namespace TianShu::TestSupport {

struct TestCounter
{
    std::atomic<int> passed{0};
    std::atomic<int> failed{0};

    void check(bool condition, std::string_view expr, const char* file, int line) noexcept
    {
        if (condition) {
            passed.fetch_add(1, std::memory_order_relaxed);
        } else {
            failed.fetch_add(1, std::memory_order_relaxed);
            std::fprintf(stderr, "[FAIL] %s:%d: %.*s\n",
                file, line, static_cast<int>(expr.size()), expr.data());
        }
    }

    [[nodiscard]] int finish(std::string_view suiteName) const noexcept
    {
        const int p = passed.load(std::memory_order_relaxed);
        const int f = failed.load(std::memory_order_relaxed);
        std::printf("[%s] %.*s: passed=%d failed=%d\n",
            f == 0 ? "PASS" : "FAIL",
            static_cast<int>(suiteName.size()), suiteName.data(),
            p, f);
        return f == 0 ? 0 : 1;
    }
};

} // namespace TianShu::TestSupport

#define TS_CHECK(counter, expr) (counter).check(static_cast<bool>(expr), #expr, __FILE__, __LINE__)
#define TS_REQUIRE(counter, expr)                                                                  \
    do {                                                                                           \
        const bool ts_req_ok_ = static_cast<bool>(expr);                                           \
        (counter).check(ts_req_ok_, #expr, __FILE__, __LINE__);                                    \
        if (!ts_req_ok_) {                                                                         \
            return;                                                                                \
        }                                                                                          \
    } while (false)

#endif
