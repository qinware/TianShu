#include <tianshu/memory/budgeted.hpp>
#include <tianshu/resources/budget.hpp>
#include <tianshu/resources/hierarchy.hpp>
#include "test_assert.hpp"

#include <memory_resource>

namespace {

using namespace TianShu::Memory;
using namespace TianShu::Resources;
using TianShu::TestSupport::TestCounter;

// V08 CASE1: External provider only (closure 1 — no built-in ledgers needed)
enum class SimpleExtErr { Insufficient, Other };
struct SimpleExtProvider
{
    std::size_t avail = 0;
    struct Charge
    {
        SimpleExtProvider* p;
        std::size_t n;
        Charge(SimpleExtProvider* x, std::size_t b) noexcept : p(x), n(b) {}
        Charge(const Charge&) = delete;
        Charge(Charge&& o) noexcept : p(o.p), n(o.n) { o.p = nullptr; o.n = 0; }
        Charge& operator=(Charge&&) = delete;
        void release() noexcept { if (p) { p->avail += n; p = nullptr; n = 0; } }
    };
    struct Reservation
    {
        SimpleExtProvider* p;
        std::size_t n;
        Reservation(SimpleExtProvider* x, std::size_t b) noexcept : p(x), n(b) {}
        Reservation(const Reservation&) = delete;
        Reservation(Reservation&& o) noexcept : p(o.p), n(o.n) { o.p = nullptr; o.n = 0; }
        Reservation& operator=(Reservation&&) = delete;
        ~Reservation() noexcept { if (p) { p->avail += n; p = nullptr; n = 0; } }
        std::expected<Charge, SimpleExtErr> commit(std::size_t b) noexcept
        {
            auto* x = p; p = nullptr; n = 0;
            return Charge{x, b};
        }
    };
    std::expected<Reservation, SimpleExtErr> reserve(std::size_t b) noexcept
    {
        if (b == 0 || b > avail) return std::unexpected(SimpleExtErr::Insufficient);
        avail -= b;
        return Reservation{this, b};
    }
};
static_assert(BudgetProvider<SimpleExtProvider>);
static_assert(BudgetProvider<Budget>);
static_assert(BudgetProvider<BudgetNode>);

void testV08SharedLimit(TestCounter& t)
{
    // CASE1: C08 external provider
    {
        SimpleExtProvider ext{2048};
        BudgetedResource<SimpleExtProvider> res{ext, *std::pmr::new_delete_resource()};
        auto p = res.tryAllocate(64, 16);
        TS_REQUIRE(t, p.has_value() && ext.avail < 2048);
        res.deallocateBlock(*p, 64, 16);
        TS_CHECK(t, ext.avail == 2048);
    }

    // CASE2: C08 + C09 fixed partition comparison (root=100, partition A claims 80 -> B cannot carve 80!)
    {
        Budget parent{100};
        auto partARes = parent.reserve(80);
        TS_REQUIRE(t, partARes.has_value());
        auto partACharge = partARes->commit(80);
        TS_REQUIRE(t, partACharge.has_value());
        Budget childA{80};
        // Partition B requesting 80 fails because parent only has 20 left!
        auto partBRes = parent.reserve(80);
        TS_CHECK(t, !partBRes && partBRes.error() == BudgetError::Insufficient);
        // Using BudgetedResource on childA only charges childA, NEVER double-charges parent!
        const auto req = BudgetedResource<Budget>::totalRequestBytes(1, 1);
        TS_REQUIRE(t, req.has_value());
        BudgetedResource<Budget> resA{childA, *std::pmr::new_delete_resource()};
        if (*req <= 80) {
            auto blk = resA.tryAllocate(1, 1);
            TS_REQUIRE(t, blk.has_value());
            TS_CHECK(t, parent.snapshot().occupied == 80 && childA.snapshot().occupied == *req);
            resA.deallocateBlock(*blk, 1, 1);
        }
        partACharge->release();
        TS_CHECK(t, parent.snapshot().occupied == 0 && childA.snapshot().occupied == 0);
    }

    // CASE3: C08 + C17 shared hierarchy (root=100, A=80, B=80; A uses 70 -> B 40 fails; A releases 10 -> B 40 ok)
    {
        auto root = BudgetNode::createRoot(100);
        auto nodeA = root->createChild(80);
        auto nodeB = root->createChild(80);
        TS_REQUIRE(t, root.has_value() && nodeA.has_value() && nodeB.has_value());

        auto rA = nodeA->reserve(70);
        auto cA = rA->commit(70);
        TS_REQUIRE(t, cA.has_value());
        TS_CHECK(t, !nodeB->reserve(40).has_value());
        TS_CHECK(t, cA->releasePartial(10).has_value());
        auto rB = nodeB->reserve(40);
        TS_REQUIRE(t, rB.has_value());
        auto cB = rB->commit(40);
        TS_REQUIRE(t, cB.has_value());
        TS_CHECK(t, root->snapshot().occupied == 100);
        cA->release();
        cB->release();
        TS_CHECK(t, root->snapshot().occupied == 0);

        // Also exercise BudgetedResource<BudgetNode> end-to-end
        auto root2 = BudgetNode::createRoot(4096);
        auto leaf2 = root2->createChild(2048);
        BudgetedResource<BudgetNode> resLeaf{*leaf2, *std::pmr::new_delete_resource()};
        auto blk = resLeaf.tryAllocate(128, 16);
        TS_REQUIRE(t, blk.has_value());
        TS_CHECK(t, root2->snapshot().occupied == leaf2->snapshot().occupied && root2->snapshot().occupied >= 128);
        resLeaf.deallocateBlock(*blk, 128, 16);
        TS_CHECK(t, root2->snapshot().occupied == 0 && leaf2->snapshot().occupied == 0);
    }
}

} // namespace

int main()
{
    TestCounter t;
    testV08SharedLimit(t);
    return t.finish("V08_SharedLimit");
}
