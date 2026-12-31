#include <tianshu/handles.hpp>
#include <tianshu/memory/arena.hpp>
#include <tianshu/memory/budgeted.hpp>
#include <tianshu/resources/budget.hpp>
#include "test_assert.hpp"

#include <cstring>
#include <memory>
#include <memory_resource>
#include <mutex>
#include <optional>
#include <vector>

namespace {

using namespace TianShu;
using namespace TianShu::Memory;
using namespace TianShu::Resources;
using TianShu::TestSupport::TestCounter;

// Host bounded mailbox following Concurrency.Mailbox design rule (no library queue module; X07, P06).
enum class MailboxStatus { Ok, Full, Closed, Empty };

template<class T>
class HostBoundedMailbox
{
public:
    explicit HostBoundedMailbox(std::size_t capacity)
        : m_slots(capacity)
    {
    }

    MailboxStatus trySend(T& item) noexcept
    {
        std::scoped_lock lock{m_mutex};
        // X07: closed ALWAYS takes precedence over full; both retain caller's input!
        if (m_closed) {
            return MailboxStatus::Closed;
        }
        if (m_count == m_slots.size()) {
            return MailboxStatus::Full;
        }
        const std::size_t tail = (m_head + m_count) % m_slots.size();
        m_slots[tail].emplace(std::move(item));
        ++m_count;
        return MailboxStatus::Ok;
    }

    MailboxStatus tryReceive(std::optional<T>& out) noexcept
    {
        std::scoped_lock lock{m_mutex};
        if (m_count > 0) {
            out.emplace(std::move(*m_slots[m_head]));
            m_slots[m_head].reset();
            m_head = (m_head + 1) % m_slots.size();
            --m_count;
            return MailboxStatus::Ok;
        }
        return m_closed ? MailboxStatus::Closed : MailboxStatus::Empty;
    }

    void close() noexcept
    {
        std::scoped_lock lock{m_mutex};
        m_closed = true;
    }

private:
    std::mutex m_mutex;
    std::vector<std::optional<T>> m_slots;
    std::size_t m_head = 0;
    std::size_t m_count = 0;
    bool m_closed = false;
};

// V10: C08 + C09 + C10 + C21 (closure 6) + host bounded mailbox (X03, X07, X14, P06).
void testV10BatchObjects(TestCounter& t)
{
    Budget budget{16384};
    BudgetedResource<Budget> budgeted{budget, *std::pmr::new_delete_resource()};
    Arena arena{{&budgeted, 1024, 0}};
    HandleTable table;

    auto batchMark = arena.mark();
    TS_REQUIRE(t, batchMark.has_value());

    struct BatchItem
    {
        std::span<std::byte> storage;
        int id = 0;
    };

    auto blk1 = arena.allocate(64, 16);
    auto blk2 = arena.allocate(64, 16);
    TS_REQUIRE(t, blk1.has_value() && blk2.has_value());
    blk1->front() = std::byte{0x11};
    blk2->front() = std::byte{0x22};

    auto h1 = table.emplace<BatchItem>(*blk1, 1);
    auto h2 = table.emplace<BatchItem>(*blk2, 2);
    TS_REQUIRE(t, h1.has_value() && h2.has_value());

    // Host mailbox capacity 1: send h1 succeeds, send h2 returns Full retaining h2,
    // close then send h2 returns Closed retaining h2 (X07)!
    HostBoundedMailbox<Handle> mb{1};
    Handle send1 = *h1;
    Handle send2 = *h2;
    TS_CHECK(t, mb.trySend(send1) == MailboxStatus::Ok);
    TS_CHECK(t, mb.trySend(send2) == MailboxStatus::Full && send2.valid());
    mb.close();
    TS_CHECK(t, mb.trySend(send2) == MailboxStatus::Closed && send2.valid());

    // Receive h1 -> acquire lease -> remove h1 concurrently -> lease keeps access valid before arena rewind (X14)!
    std::optional<Handle> rec;
    TS_CHECK(t, mb.tryReceive(rec) == MailboxStatus::Ok && rec.has_value());
    {
        auto guard = table.acquire<BatchItem>(*rec);
        TS_REQUIRE(t, guard.has_value() && guard->get().id == 1);
        TS_CHECK(t, table.remove(*h1).has_value());
        // Old handle fails new acquisition; existing lease still accesses storage safely!
        TS_CHECK(t, !table.acquire<BatchItem>(*h1).has_value());
        TS_CHECK(t, guard->get().storage.front() == std::byte{0x11});
    }
    TS_CHECK(t, table.remove(*h2).has_value());

    // After ALL leases have exited, rewind arena and verify budget returns to 0!
    TS_CHECK(t, table.liveCount() == 0);
    TS_CHECK(t, arena.rewind(*batchMark).has_value());
    arena.reset();
    TS_CHECK(t, budget.snapshot().occupied == 0 && budget.snapshot().reserved == 0);
}

} // namespace

int main()
{
    TestCounter t;
    testV10BatchObjects(t);
    return t.finish("V10_BatchObjects");
}
