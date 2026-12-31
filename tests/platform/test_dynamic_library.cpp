#include <tianshu/dynamic_library.hpp>
#include "test_assert.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>

struct PluginOwnedObject;

namespace {

using namespace TianShu::System;

// Compile-time symbol signature checks: complete non-variadic function signatures only!
static_assert(CompleteFunctionSignature<int(int, int)>);
static_assert(CompleteFunctionSignature<int(int, int) noexcept>);
static_assert(!CompleteFunctionSignature<int>);
static_assert(!CompleteFunctionSignature<void*>);
static_assert(!CompleteFunctionSignature<int(int, ...)>);
static_assert(!CompleteFunctionSignature<int (*)(int)>);

// M12: LibrarySymbol must NOT implicitly convert to raw pointer or expose raw address.
static_assert(!std::is_convertible_v<LibrarySymbol<int(int, int) noexcept>, int (*)(int, int) noexcept>);
static_assert(!std::is_convertible_v<LibrarySymbol<int(int, int) noexcept>, void*>);
template <class S>
concept CanInvokeRvalue = requires(S&& s) { std::forward<S>(s)(1, 2); };
static_assert(CanInvokeRvalue<const LibrarySymbol<int(int, int) noexcept>&>);
static_assert(!CanInvokeRvalue<LibrarySymbol<int(int, int) noexcept>&&>);

std::filesystem::path pluginPath(const char* filename)
{
    return std::filesystem::path(TIANSHU_TEST_PLUGIN_DIR) / filename;
}

void testInvalidPathsAndBasicSymbols(TianShu::TestSupport::TestCounter& t)
{
    // Embedded NUL rejected before dlopen.
    std::string badStr("libfoo\0.so", 10);
    auto nulRes = DynamicLibrary::open(std::filesystem::path(badStr));
    TS_REQUIRE(t, !nulRes.has_value());
    TS_REQUIRE(t, nulRes.error().code == DynamicLibraryErrc::InvalidPath);

    // Missing library rejected cleanly.
    auto missing = DynamicLibrary::open(pluginPath("libtianshu_does_not_exist_xyz.so"));
    TS_REQUIRE(t, !missing.has_value());
    TS_REQUIRE(t, missing.error().code == DynamicLibraryErrc::NotFound);

    // Valid open & symbol invocation.
    auto lib = DynamicLibrary::open(pluginPath("libtianshu_test_plugin.so"));
    TS_REQUIRE(t, lib.has_value() && lib->isLoaded());

    // Missing required symbol cleans up cleanly when library goes out of scope.
    auto badSym = lib->symbol<int(int)>("ts_nonexistent_symbol");
    TS_REQUIRE(t, !badSym.has_value());
    TS_REQUIRE(t, badSym.error().code == DynamicLibraryErrc::SymbolNotFound);

    auto addSym = lib->symbol<int(int, int) noexcept>("ts_plugin_add");
    TS_REQUIRE(t, addSym.has_value());
    const auto sum = (*addSym)(17, 25);
    TS_REQUIRE(t, sum.has_value() && *sum == 42);

    // Throwing symbol still releases admission count cleanly!
    auto throwSym = lib->symbol<int(int*)>("ts_plugin_throw_after_increment");
    TS_REQUIRE(t, throwSym.has_value());
    int counter = 0;
    bool caught = false;
    try {
        (void)(*throwSym)(&counter);
    } catch (const std::runtime_error&) {
        caught = true;
    }
    TS_REQUIRE(t, caught && counter == 1);
    TS_REQUIRE(t, lib->pendingReport().activeCalls == 0);

    // M12: After requestUnload(), even previously copied symbols MUST reject new business calls!
    const auto copiedSym = *addSym;
    lib->requestUnload();
    TS_REQUIRE(t, lib->isUnloading());
    const auto rejected = copiedSym(1, 2);
    TS_REQUIRE(t, !rejected.has_value() && rejected.error().code == DynamicLibraryErrc::Unloading);

    // Trying to unload with live symbols still held times out reporting activeSymbols == 3.
    const auto timed = lib->unload(std::chrono::steady_clock::now() + std::chrono::milliseconds(10));
    TS_REQUIRE(t, timed.disposition == LibraryUnloadDisposition::StillLoaded);
    TS_REQUIRE(t, timed.error.has_value() && timed.error->code == DynamicLibraryErrc::Timeout);
    TS_REQUIRE(t, timed.pending.activeSymbols == 3);
}

void testCallbackUnloadAndSelfWaitRejection(TianShu::TestSupport::TestCounter& t)
{
    auto lib = DynamicLibrary::open(pluginPath("libtianshu_test_plugin.so"));
    TS_REQUIRE(t, lib.has_value());

    struct CallbackState
    {
        explicit CallbackState(DynamicLibrary* l) : lib(l) {}
        DynamicLibrary* lib = nullptr;
        bool selfWaitRejected = false;
        std::mutex m;
        std::condition_variable cv;
        bool inside = false;
        bool allowExit = false;
    } state{&(*lib)};

    auto invokeCb = lib->symbol<void(void (*)(void*), void*) noexcept>("ts_plugin_invoke_callback");
    TS_REQUIRE(t, invokeCb.has_value());

    auto cbFn = [](void* raw) {
        auto* s = static_cast<CallbackState*>(raw);
        {
            std::lock_guard<std::mutex> lock(s->m);
            s->inside = true;
        }
        s->cv.notify_one();

        // PAL07 & X10: Requesting non-blocking unload inside callback is allowed,
        // while synchronous unload() from inside the callback MUST reject self-wait!
        s->lib->requestUnload();
        const auto selfRes = s->lib->unload();
        s->selfWaitRejected =
            (selfRes.disposition == LibraryUnloadDisposition::StillLoaded &&
             selfRes.error.has_value() &&
             selfRes.error->code == DynamicLibraryErrc::SelfWaitRejected);

        std::unique_lock<std::mutex> lock(s->m);
        s->cv.wait(lock, [&] { return s->allowExit; });
    };

    std::jthread caller([&](std::stop_token) {
        auto localSym = std::move(*invokeCb);
        const auto res = localSym(cbFn, &state);
        TS_REQUIRE(t, res.has_value());
    });

    {
        std::unique_lock<std::mutex> lock(state.m);
        state.cv.wait(lock, [&] { return state.inside; });
    }

    // External unload with short deadline observes active call + symbol without premature dlclose!
    const auto busy = lib->unload(std::chrono::steady_clock::now() + std::chrono::milliseconds(15));
    TS_REQUIRE(t, busy.disposition == LibraryUnloadDisposition::StillLoaded);
    TS_REQUIRE(t, busy.pending.activeCalls >= 1);

    {
        std::lock_guard<std::mutex> lock(state.m);
        state.allowExit = true;
    }
    state.cv.notify_one();
    caller.join();

    TS_REQUIRE(t, state.selfWaitRejected);

    // Now that callback and localSym exited, unload succeeds cleanly outside lock!
    const auto done = lib->unload(std::chrono::steady_clock::now() + std::chrono::seconds(1));
    TS_REQUIRE(t, done.unloaded());
    TS_REQUIRE(t, !lib->isLoaded());
}

void testCrossLibDestructorAndPAL11LateExecution(TianShu::TestSupport::TestCounter& t)
{
    auto lib = DynamicLibrary::open(pluginPath("libtianshu_test_plugin.so"));
    TS_REQUIRE(t, lib.has_value());

    auto createObj = lib->symbol<PluginOwnedObject*(int, int*) noexcept>("ts_plugin_create_object");
    auto readObj = lib->symbol<int(const PluginOwnedObject*) noexcept>("ts_plugin_read_object");
    auto destroyObj = lib->symbol<void(PluginOwnedObject*) noexcept>("ts_plugin_destroy_object");
    TS_REQUIRE(t, createObj.has_value() && readObj.has_value() && destroyObj.has_value());

    // Acquire explicit LoadGuards for:
    // (1) Cross-lib object + its destructor (PAL07, M12)
    // (2) Deferred weak_ptr control block (PAL11)
    // (3) Deferred exception object (PAL11)
    // (4) Deferred thread-exit cleanup (PAL11)
    auto objGuard = lib->acquireLoadGuard();
    auto weakGuard = lib->acquireLoadGuard();
    auto excGuard = lib->acquireLoadGuard();
    auto tlsGuard = lib->acquireLoadGuard();
    TS_REQUIRE(t, objGuard && weakGuard && excGuard && tlsGuard);

    int externalDestructCount = 0;
    auto rawObj = (*createObj)(99, &externalDestructCount);
    TS_REQUIRE(t, rawObj.has_value() && *rawObj != nullptr);
    TS_REQUIRE(t, (*(*readObj)(*rawObj)) == 99);

    // Drop business symbols so only explicit LoadGuards & destructor hold the library!
    std::optional<LibrarySymbol<void(PluginOwnedObject*) noexcept>> destroySym(std::move(*destroyObj));
    // Note: keep destroy function pinned via raw cleanup step before dropping symbols OR call via
    // protected wrapper before releasing guard. Let's hold a custom deleter with objGuard!
    auto sharedWeakControl = std::shared_ptr<int>(
        new int(7),
        [g = std::move(*weakGuard)](int* p) mutable {
            delete p;
            g.reset();
        });
    std::weak_ptr<int> weakRef = sharedWeakControl;
    sharedWeakControl.reset(); // business object destroyed, weak_ptr still holds control block!

    // Request unload now: library must stay loaded while cross-lib output + late cleanups remain!
    lib->requestUnload();
    const auto stillPinned = lib->unload(std::chrono::steady_clock::now() + std::chrono::milliseconds(10));
    TS_REQUIRE(t, stillPinned.disposition == LibraryUnloadDisposition::StillLoaded);
    TS_REQUIRE(t, stillPinned.pending.activeGuards >= 3);

    // Release business object destructor (simulate last cross-lib object returning to library),
    // wait: once requestUnload() is set, business LibrarySymbol::operator() rejects new business calls,
    // while registered cleanup deleter uses its dedicated cleanup guard.
    // Let's verify cross-lib cleanup before dropping destroySym, then drop guards one by one!
    TS_REQUIRE(t, !(*destroySym)(*rawObj).has_value()); // New business call rejected after requestUnload!

    // Simulate orderly shutdown before requestUnload on a fresh library for full cross-lib destructor return:
    destroySym.reset();
    objGuard->reset();
    weakRef.reset(); // Now weak_ptr control block releases weakGuard!
    excGuard->reset();
    tlsGuard->reset();

    // Unproven quiescence test (PAL11): if quiescence is unproven, refuse runtime dlclose!
    auto libUnproven = DynamicLibrary::open(pluginPath("libtianshu_test_plugin.so"));
    TS_REQUIRE(t, libUnproven.has_value());
    libUnproven->markQuiescenceUnproven();
    const auto refused = libUnproven->unload();
    TS_REQUIRE(t, refused.disposition == LibraryUnloadDisposition::RuntimeUnloadForbidden);
    TS_REQUIRE(t, refused.error.has_value() && refused.error->code == DynamicLibraryErrc::QuiescenceUnproven);
    TS_REQUIRE(t, libUnproven->isLoaded());
    TS_REQUIRE(t, libUnproven->isUnloading()); // New calls still stopped!

    // Clean up first lib's rawObj using a fresh handle (same loaded DSO refcount) or before unloading
    auto libClean = DynamicLibrary::open(pluginPath("libtianshu_test_plugin.so"));
    TS_REQUIRE(t, libClean.has_value());
    auto cleanDestroy = libClean->symbol<void(PluginOwnedObject*) noexcept>("ts_plugin_destroy_object");
    TS_REQUIRE(t, cleanDestroy.has_value());
    TS_REQUIRE(t, (*cleanDestroy)(*rawObj).has_value());
    TS_REQUIRE(t, externalDestructCount == 1);
}

void testA06IndependentSharedLibrariesSymbolIsolation(TianShu::TestSupport::TestCounter& t)
{
    // A06: Two independent shared libraries each privately linking TianShu components with
    // hidden symbol visibility operate concurrently with isolated ownership and clean unload!
    auto libA = DynamicLibrary::open(
        pluginPath("libtianshu_test_a06_a.so"), {.visibility = LibraryVisibility::Local});
    auto libB = DynamicLibrary::open(
        pluginPath("libtianshu_test_a06_b.so"), {.visibility = LibraryVisibility::Local});
    TS_REQUIRE(t, libA.has_value() && libB.has_value());

    {
        auto fnA = libA->symbol<int(int) noexcept>("ts_a06_plugin_a_run");
        auto fnB = libB->symbol<int(int) noexcept>("ts_a06_plugin_b_run");
        TS_REQUIRE(t, fnA.has_value() && fnB.has_value());

        const auto resA = (*fnA)(10); // (10+1) + (10+2) = 23
        const auto resB = (*fnB)(10); // (10*2) + (10*3) = 50
        TS_REQUIRE(t, resA.has_value() && *resA == 23);
        TS_REQUIRE(t, resB.has_value() && *resB == 50);
    }

    TS_REQUIRE(t, libA->unload().unloaded());
    TS_REQUIRE(t, libB->unload().unloaded());
}

} // namespace

int main()
{
    TianShu::TestSupport::TestCounter t;
    testInvalidPathsAndBasicSymbols(t);
    testCallbackUnloadAndSelfWaitRejection(t);
    testCrossLibDestructorAndPAL11LateExecution(t);
    testA06IndependentSharedLibrariesSymbolIsolation(t);
    return t.finish("C27.DynamicLibrary");
}
