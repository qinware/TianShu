#include "diagnostics/diagnostics.hpp"
#include "test_assert.hpp"

#include <array>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using namespace TianShu::Diagnostics;
using TianShu::TestSupport::TestCounter;

struct RecordingSink
{
    bool accept = true;
    bool throwOnEvent = false;
    int calls = 0;
    std::vector<std::uint64_t> seenSequences;

    bool operator()(const EventView& ev)
    {
        ++calls;
        if (throwOnEvent) {
            throw std::runtime_error("sink threw");
        }
        if (!accept) {
            return false;
        }
        // Old sink reads known field and safely ignores unknown optional fields (M06)
        (void)ev.findField("bytes");
        seenSequences.push_back(ev.sequence());
        return true;
    }
};
static_assert(EventSink<RecordingSink>);

void testM06X08ReentrancyCloseAndIsolation(TestCounter& t)
{
    // 1. Optional new fields ignored, rejection and thrown exception each count drop ONCE
    {
        RecordingSink sink;
        EventDispatcher<RecordingSink> disp{sink};

        const std::array<EventField, 2> fields{
            EventField{"bytes", 64, {}},
            EventField{"new_optional_field", 999, "extra"}
        };
        TS_CHECK(t, disp.emit("alloc", fields));
        sink.accept = false;
        TS_CHECK(t, !disp.emit("alloc", fields));
        sink.accept = true;
        sink.throwOnEvent = true;
        TS_CHECK(t, !disp.emit("alloc", fields));
        TS_CHECK(t, disp.droppedCount() == 2 && sink.seenSequences.size() == 1 && sink.seenSequences[0] == 1);
    }

    // 2. Mutual reentrancy A -> B -> A stops at A, counting drop once on emitter; close inside callback no deadlock!
    {
        struct MutualSink
        {
            std::function<void()> onEvent;
            int calls = 0;

            bool operator()(const EventView&)
            {
                ++calls;
                if (onEvent) {
                    onEvent();
                }
                return true;
            }
        };

        MutualSink sinkA;
        MutualSink sinkB;
        EventDispatcher<MutualSink> dispA{sinkA};
        EventDispatcher<MutualSink> dispB{sinkB};
        sinkA.onEvent = [&]() {
            (void)dispB.emit("nested", {});
            dispA.close(); // MUST NOT deadlock!
        };
        sinkB.onEvent = [&]() {
            (void)dispA.emit("back_to_a", {});
        };

        TS_CHECK(t, dispA.emit("root", {}));
        // A emitted -> called B -> B tried to emit back to A (suppressed as reentrant, droppedCount=1 on A) -> A closed itself!
        TS_CHECK(t, sinkA.calls == 1 && sinkB.calls == 1);
        TS_CHECK(t, dispA.droppedCount() == 1 && dispA.isClosed());
        // Post-close emit rejected & counted
        TS_CHECK(t, !dispA.emit("after_close", {}));
        TS_CHECK(t, sinkA.calls == 1 && dispA.droppedCount() == 2);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testM06X08ReentrancyCloseAndIsolation(t);
    return t.finish("C11_Diagnostics");
}
