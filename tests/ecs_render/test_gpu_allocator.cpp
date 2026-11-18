#include "ecs_render/gpu_allocator.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <random>
#include <vector>

using namespace hbg::ecs_render;

TEST_CASE("GpuAllocation reports size and empty state") {
    const GpuAllocation empty;
    CHECK(empty.empty());
    CHECK(empty.length() == 0);

    const GpuAllocation block = GpuAllocation::ofSize(16, 32);
    CHECK(!block.empty());
    CHECK(block.begin == 16);
    CHECK(block.end == 48);
    CHECK(block.length() == 32);
    CHECK(block == GpuAllocation{16, 48});
}

TEST_CASE("GpuAllocator exposes initial size and alignment") {
    GpuAllocator allocator(1024, 16);
    CHECK(allocator.size() == 1024);
    CHECK(allocator.freeSpace() == 1024);
    CHECK(allocator.usedSpace() == 0);
    CHECK(allocator.minimumAlignment() == 16);
    CHECK(allocator.empty());
    CHECK(!allocator.full());
    CHECK(allocator.onePastHighestUsedAddress() == 0);
    CHECK(allocator.freeBlockCount() == 1);
    CHECK(allocator.validate());

    const GpuAllocation block = allocator.allocate(17);
    REQUIRE(!block.empty());
    CHECK(block.begin == 0);
    CHECK(block.end == 32);
    CHECK(allocator.usedSpace() == 32);
    CHECK(allocator.onePastHighestUsedAddress() == 32);
    CHECK(allocator.validate());
}

TEST_CASE("GpuAllocator honors alignment and releases the cut-off space") {
    GpuAllocator allocator(1024, 16);
    const GpuAllocation first = allocator.allocate(16);
    REQUIRE(first == GpuAllocation{0, 16});

    const GpuAllocation aligned = allocator.allocate(16, 64);
    REQUIRE(!aligned.empty());
    CHECK(aligned.begin == 64);
    CHECK(aligned.end == 80);
    CHECK(aligned.begin % 64 == 0);
    CHECK(allocator.freeSpace() == 1024 - 32);
    CHECK(allocator.freeBlockCount() == 2);
    CHECK(allocator.validate());
}

TEST_CASE("GpuAllocator picks the smallest sufficient free block") {
    GpuAllocator allocator(512, 1);
    const GpuAllocation a = allocator.allocate(64);
    const GpuAllocation b = allocator.allocate(64);
    const GpuAllocation c = allocator.allocate(128);
    REQUIRE(a == GpuAllocation{0, 64});
    REQUIRE(b == GpuAllocation{64, 128});
    REQUIRE(c == GpuAllocation{128, 256});

    allocator.release(a);
    allocator.release(c);
    REQUIRE(allocator.validate());

    const GpuAllocation firstSmall = allocator.allocate(32);
    const GpuAllocation secondSmall = allocator.allocate(32);
    const GpuAllocation thirdSmall = allocator.allocate(32);
    CHECK(firstSmall.begin == 0);
    CHECK(secondSmall.begin == 32);
    CHECK(thirdSmall.begin == 128);
    CHECK(allocator.validate());
}

TEST_CASE("GpuAllocator coalesces adjacent free blocks") {
    GpuAllocator allocator(256, 16);
    const GpuAllocation a = allocator.allocate(32);
    const GpuAllocation b = allocator.allocate(32);
    const GpuAllocation c = allocator.allocate(32);
    REQUIRE(a == GpuAllocation{0, 32});
    REQUIRE(b == GpuAllocation{32, 64});
    REQUIRE(c == GpuAllocation{64, 96});

    allocator.release(b);
    allocator.release(a);
    allocator.release(c);
    CHECK(allocator.freeSpace() == 256);
    CHECK(allocator.freeBlockCount() == 1);
    CHECK(allocator.onePastHighestUsedAddress() == 0);
    CHECK(allocator.validate());

    const GpuAllocation all = allocator.allocate(256);
    REQUIRE(all == GpuAllocation{0, 256});
    CHECK(allocator.full());
    CHECK(allocator.validate());
}

TEST_CASE("GpuAllocator supports releasing sub-blocks") {
    GpuAllocator allocator(256, 16);
    const GpuAllocation block = allocator.allocate(128);
    REQUIRE(block == GpuAllocation{0, 128});

    allocator.release(GpuAllocation{0, 64});
    allocator.release(GpuAllocation{64, 128});
    CHECK(allocator.freeSpace() == 256);
    CHECK(allocator.freeBlockCount() == 1);
    CHECK(allocator.validate());

    const GpuAllocation all = allocator.allocate(256);
    REQUIRE(all == GpuAllocation{0, 256});
}

TEST_CASE("GpuAllocator grows by appending and coalescing the tail") {
    GpuAllocator allocator(256, 16);
    const GpuAllocation block = allocator.allocate(200);
    REQUIRE(block == GpuAllocation{0, 208});
    CHECK(allocator.onePastHighestUsedAddress() == 208);
    CHECK(allocator.validate());

    REQUIRE(allocator.resize(512));
    CHECK(allocator.size() == 512);
    CHECK(allocator.freeSpace() == 304);
    CHECK(allocator.onePastHighestUsedAddress() == 208);
    CHECK(allocator.validate());

    const GpuAllocation grown = allocator.allocate(240);
    REQUIRE(grown == GpuAllocation{208, 448});
    CHECK(allocator.onePastHighestUsedAddress() == 448);
    CHECK(allocator.validate());

    CHECK(!allocator.resize(128));
    CHECK(allocator.size() == 512);
    CHECK(allocator.validate());
}

TEST_CASE("GpuAllocator clear preserves size and resets allocations") {
    GpuAllocator allocator(256, 16);
    REQUIRE(!allocator.allocate(128).empty());
    allocator.clear();

    CHECK(allocator.size() == 256);
    CHECK(allocator.freeSpace() == 256);
    CHECK(allocator.usedSpace() == 0);
    CHECK(allocator.onePastHighestUsedAddress() == 0);
    CHECK(allocator.freeBlockCount() == 1);
    CHECK(allocator.validate());

    const GpuAllocation block = allocator.allocate(256);
    REQUIRE(block == GpuAllocation{0, 256});
    CHECK(allocator.full());
}

TEST_CASE("GpuAllocator ignores empty and duplicate releases") {
    GpuAllocator allocator(128, 16);
    const GpuAllocation block = allocator.allocate(64);
    REQUIRE(!block.empty());
    allocator.release({});
    allocator.release(block);
    allocator.release(block);
    CHECK(allocator.freeSpace() == 128);
    CHECK(allocator.freeBlockCount() == 1);
    CHECK(allocator.validate());
}

TEST_CASE("GpuAllocator fuzz allocation and release invariants") {
    GpuAllocator allocator(1u << 20, 16);
    std::mt19937 rng(12345);
    std::vector<GpuAllocation> live;

    for (int iteration = 0; iteration < 200; ++iteration) {
        const bool allocate = live.empty() || (rng() % 100) < 60;
        if (allocate) {
            const std::uint64_t size = 16 + (rng() % 256) * 16;
            const std::uint32_t alignment = 1u << (rng() % 7);
            const GpuAllocation block = allocator.allocate(size, alignment);
            if (!block.empty()) {
                CHECK(block.begin % std::max(16u, alignment) == 0);
                live.push_back(block);
            }
        } else {
            const std::size_t index = rng() % live.size();
            allocator.release(live[index]);
            live.erase(live.begin() + static_cast<std::ptrdiff_t>(index));
        }

        if (iteration % 10 == 0) {
            CHECK(allocator.validate());
        }
    }

    for (const GpuAllocation block : live) {
        allocator.release(block);
    }

    CHECK(allocator.freeSpace() == allocator.size());
    CHECK(allocator.usedSpace() == 0);
    CHECK(allocator.freeBlockCount() == 1);
    CHECK(allocator.onePastHighestUsedAddress() == 0);
    CHECK(allocator.validate());
}


