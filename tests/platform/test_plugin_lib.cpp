#include <atomic>
#include <cstdint>
#include <stdexcept>

namespace {

std::atomic<int> g_destroyCount{0};

} // namespace

#if defined(_WIN32)
#define TS_TEST_PLUGIN_EXPORT __declspec(dllexport)
#else
#define TS_TEST_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

extern "C" {

TS_TEST_PLUGIN_EXPORT int ts_plugin_add(int a, int b) noexcept
{
    return a + b;
}

TS_TEST_PLUGIN_EXPORT void ts_plugin_invoke_callback(void (*cb)(void*), void* ctx) noexcept
{
    if (cb != nullptr) {
        cb(ctx);
    }
}

TS_TEST_PLUGIN_EXPORT int ts_plugin_throw_after_increment(int* counter) noexcept(false)
{
    if (counter != nullptr) {
        ++(*counter);
    }
    throw std::runtime_error("plugin exception");
}

struct PluginOwnedObject
{
    int value = 0;
    int* externalDestructCounter = nullptr;
};

TS_TEST_PLUGIN_EXPORT PluginOwnedObject* ts_plugin_create_object(int value, int* externalDestructCounter) noexcept
{
    return new (std::nothrow) PluginOwnedObject{value, externalDestructCounter};
}

TS_TEST_PLUGIN_EXPORT int ts_plugin_read_object(const PluginOwnedObject* obj) noexcept
{
    return obj ? obj->value : -1;
}

TS_TEST_PLUGIN_EXPORT void ts_plugin_destroy_object(PluginOwnedObject* obj) noexcept
{
    if (obj != nullptr) {
        if (obj->externalDestructCounter != nullptr) {
            ++(*obj->externalDestructCounter);
        }
        g_destroyCount.fetch_add(1, std::memory_order_relaxed);
        delete obj;
    }
}

TS_TEST_PLUGIN_EXPORT int ts_plugin_destroy_count() noexcept
{
    return g_destroyCount.load(std::memory_order_relaxed);
}

} // extern "C"
