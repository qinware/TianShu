#include <tianshu/buffers.hpp>
#include "test_assert.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <memory>
#include <memory_resource>
#include <span>

namespace {

using namespace TianShu::Buffers;
using TianShu::TestSupport::TestCounter;

// Counting upstream PMR resource to verify P04 zero-allocation slicing and exact deallocation
class CountingResource final : public std::pmr::memory_resource
{
public:
    std::size_t allocCount = 0;
    std::size_t deallocCount = 0;
    std::size_t liveBytes = 0;

protected:
    void* do_allocate(std::size_t bytes, std::size_t alignment) override
    {
        void* p = std::pmr::new_delete_resource()->allocate(bytes, alignment);
        ++allocCount;
        liveBytes += bytes;
        return p;
    }

    void do_deallocate(void* p, std::size_t bytes, std::size_t alignment) override
    {
        ++deallocCount;
        liveBytes -= bytes;
        std::pmr::new_delete_resource()->deallocate(p, bytes, alignment);
    }

    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override
    {
        return this == &other;
    }
};

// M07: temporary Buffer must NOT allow calling view()
template<class B>
concept CanViewRvalue = requires(B&& b) { std::move(b).view(); };
static_assert(!CanViewRvalue<Buffer>);
static_assert(!CanViewRvalue<const Buffer>);

void testCopySliceAndLifetime(TestCounter& t)
{
    CountingResource res;
    const std::array<std::byte, 8> src{
        std::byte{0}, std::byte{1}, std::byte{2}, std::byte{3},
        std::byte{4}, std::byte{5}, std::byte{6}, std::byte{7}};

    Buffer outerSlice;
    {
        auto b = Buffer::copyFrom(src, &res);
        TS_REQUIRE(t, b.has_value());
        TS_CHECK(t, res.allocCount == 1 && res.deallocCount == 0);

        // Nested slices must NOT allocate (P04)
        auto s1 = b->slice(2, 4); // [2, 6)
        TS_REQUIRE(t, s1.has_value());
        auto s2 = s1->slice(1, 2); // [3, 5)
        TS_REQUIRE(t, s2.has_value());
        TS_CHECK(t, res.allocCount == 1);

        // End zero-length slice is valid and retains underlying block
        auto z = b->slice(8, 0);
        TS_REQUIRE(t, z.has_value() && z->hasStorage() && z->empty());

        // Out-of-bounds slice fails without altering original owner
        auto bad = b->slice(9, 0);
        TS_CHECK(t, !bad.has_value() && bad.error() == BufferError::InvalidRange);
        TS_CHECK(t, b->size() == 8);

        outerSlice = std::move(*s2);
        TS_CHECK(t, !s2->hasStorage());
        // Cannot slice moved-out buffer
        auto badEmpty = s2->slice(0, 0);
        TS_CHECK(t, !badEmpty && badEmpty.error() == BufferError::EmptyOwner);
    }

    // Original owner destroyed, outerSlice still alive & valid
    TS_CHECK(t, res.deallocCount == 0);
    const auto v = outerSlice.view();
    TS_CHECK(t, v.size() == 2 && v[0] == std::byte{3} && v[1] == std::byte{4});

    // Zero-length slice from outerSlice still keeps block alive after outerSlice reset
    auto zeroKeep = outerSlice.slice(2, 0);
    TS_REQUIRE(t, zeroKeep.has_value());
    outerSlice = Buffer{};
    TS_CHECK(t, res.deallocCount == 0);
    zeroKeep = Buffer{};
    TS_CHECK(t, res.deallocCount == 1 && res.liveBytes == 0);
}

void testAdoptFailureAndWritableAliasRejection(TestCounter& t)
{
    int releaseCount = 0;
    auto owner = std::make_unique<std::array<std::byte, 4>>(
        std::array<std::byte, 4>{std::byte{10}, std::byte{20}, std::byte{30}, std::byte{40}});

    // X15: reject adoption when writable alias cannot be revoked
    auto aliasRejected = Buffer::adopt(
        owner,
        std::span<const std::byte>{owner->data(), owner->size()},
        [&](std::unique_ptr<std::array<std::byte, 4>> ptr) noexcept {
            ++releaseCount;
            ptr.reset();
        },
        /*writableAliasesRevoked=*/false);
    TS_CHECK(t, !aliasRejected && aliasRejected.error() == BufferError::WritableAliasPresent);
    TS_CHECK(t, owner != nullptr && (*owner)[0] == std::byte{10} && releaseCount == 0);

    // E06: control block allocation failure leaves owner intact & calls deleter ZERO times!
    auto allocFailed = Buffer::adopt(
        owner,
        std::span<const std::byte>{owner->data(), owner->size()},
        [&](std::unique_ptr<std::array<std::byte, 4>> ptr) noexcept {
            ++releaseCount;
            ptr.reset();
        },
        /*writableAliasesRevoked=*/true,
        std::pmr::null_memory_resource());
    TS_CHECK(t, !allocFailed && allocFailed.error() == BufferError::AllocationFailed);
    TS_CHECK(t, owner != nullptr && (*owner)[3] == std::byte{40} && releaseCount == 0);

    // Succeeding adoption transfers ownership and releases exactly once on last slice drop
    CountingResource ctrlRes;
    {
        auto adopted = Buffer::adopt(
            owner,
            std::span<const std::byte>{owner->data(), owner->size()},
            [&](std::unique_ptr<std::array<std::byte, 4>> ptr) noexcept {
                ++releaseCount;
                ptr.reset();
            },
            /*writableAliasesRevoked=*/true,
            &ctrlRes);
        TS_REQUIRE(t, adopted.has_value());
        TS_CHECK(t, owner == nullptr && releaseCount == 0);
        TS_CHECK(t, adopted->view()[2] == std::byte{30});
    }
    TS_CHECK(t, releaseCount == 1 && ctrlRes.liveBytes == 0);
}

} // namespace

int main()
{
    TestCounter t;
    testCopySliceAndLifetime(t);
    testAdoptFailureAndWritableAliasRejection(t);
    return t.finish("C03_Buffers");
}
