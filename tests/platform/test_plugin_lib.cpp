#include <atomic>
#include <cstdint>
#include <stdexcept>

namespace {

std::atomic<int> g_destroyCount{0};

} // namespace

extern "C" {

int ts_plugin_add(int a, int b) noexcept
{
    return a + b;
}

void ts_plugin_invoke_callback(void (*cb)(void*), void* ctx) noexcept
{
    if (cb != nullptr) {
        cb(ctx);
    }
}

int ts_plugin_throw_after_increment(int* counter)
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

PluginOwnedObject* ts_plugin_create_object(int value, int* externalDestructCounter) noexcept
{
    return new (std::nothrow) PluginOwnedObject{value, externalDestructCounter};
}

int ts_plugin_read_object(const PluginOwnedObject* obj) noexcept
{
    return obj ? obj->value : -1;
}

void ts_plugin_destroy_object(PluginOwnedObject* obj) noexcept
{
    if (obj != nullptr) {
        if (obj->externalDestructCounter != nullptr) {
            ++(*obj->externalDestructCounter);
        }
        g_destroyCount.fetch_add(1, std::memory_order_relaxed);
        delete obj;
    }
}

int ts_plugin_destroy_count() noexcept
{
    return g_destroyCount.load(std::memory_order_relaxed);
}

} // extern "C"
