#include "ecs_render/instance_store.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstdint>
#include <vector>

using namespace hbg::ecs_render;
namespace gfx = hbg::gfx;

namespace {

gfx::VertexLayout makeLayout() {
    gfx::VertexLayout layout;
    layout.add(bgfx::Attrib::TexCoord0, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord1, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord2, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord3, 4, bgfx::AttribType::Float)
        .end();
    return layout;
}

InstanceStoreConfig smallConfig() {
    InstanceStoreConfig config;
    config.allocatorBytes = 1024;
    config.initialBufferBytes = 256;
    config.maxBufferBytes = 1024;
    config.copyChunkBytes = 64;
    config.name = "test.instanceStore";
    return config;
}

std::vector<std::byte> pattern(const std::size_t size, const std::uint8_t value) {
    return std::vector<std::byte>(size, static_cast<std::byte>(value));
}

} // namespace

TEST_CASE("InstanceStore allocates stride-aligned ranges") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    REQUIRE(store.initialize(nullptr, layout, smallConfig()));

    CHECK(store.initialized());
    CHECK(!store.gpuBacked());
    CHECK(store.stride() == 64);
    CHECK(store.capacity() == 256);
    CHECK(store.allocatorCapacity() == 1024);
    CHECK(store.maxCapacity() == 1024);
    CHECK(store.validate());

    const GpuAllocation first = store.allocate(1);
    REQUIRE(first == GpuAllocation{0, 64});
    CHECK(store.startVertex(first) == 0);

    const GpuAllocation second = store.allocate(128);
    REQUIRE(second == GpuAllocation{64, 192});
    CHECK(store.startVertex(second) == 1);

    const InstanceStoreStats stats = store.stats();
    CHECK(stats.usedBytes == 192);
    CHECK(stats.freeBytes == 832);
    CHECK(stats.bytesPerInstance == 64);
    CHECK(store.validate());
}

TEST_CASE("InstanceStore grows the physical buffer and preserves shadow data") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    REQUIRE(store.initialize(nullptr, layout, smallConfig()));

    const GpuAllocation first = store.allocate(128);
    const GpuAllocation second = store.allocate(128);
    REQUIRE(first == GpuAllocation{0, 128});
    REQUIRE(second == GpuAllocation{128, 256});

    const auto firstData = pattern(128, 0x11);
    const auto secondData = pattern(128, 0x22);
    REQUIRE(store.write(first, firstData.data(), firstData.size()));
    REQUIRE(store.write(second, secondData.data(), secondData.size()));
    REQUIRE(store.cpuData().size() == 256);

    const GpuAllocation third = store.allocate(64);
    REQUIRE(third == GpuAllocation{256, 320});
    CHECK(store.capacity() == 512);
    CHECK(store.cpuData().size() == 512);
    CHECK(store.cpuData()[0] == std::byte{0x11});
    CHECK(store.cpuData()[127] == std::byte{0x11});
    CHECK(store.cpuData()[128] == std::byte{0x22});
    CHECK(store.cpuData()[255] == std::byte{0x22});
    CHECK(store.cpuData()[256] == std::byte{0x00});
    CHECK(store.validate());
}

TEST_CASE("InstanceStore grows through many chunks without losing data") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    InstanceStoreConfig config = smallConfig();
    config.allocatorBytes = 1u << 20;
    config.initialBufferBytes = 256;
    config.maxBufferBytes = 1u << 20;
    config.copyChunkBytes = 64;
    REQUIRE(store.initialize(nullptr, layout, config));

    std::vector<GpuAllocation> allocations;
    allocations.reserve(1024);
    bool allocatedAll = true;
    for (std::uint32_t index = 0; index < 1024; ++index) {
        const GpuAllocation allocation = store.allocate(1);
        if (allocation.empty()) {
            allocatedAll = false;
            break;
        }
        const auto data = pattern(64, static_cast<std::uint8_t>(index));
        if (!store.write(allocation, data.data(), data.size())) {
            allocatedAll = false;
            break;
        }
        allocations.push_back(allocation);
    }
    CHECK(allocatedAll);
    REQUIRE(allocations.size() == 1024);
    CHECK(store.capacity() >= 1024ull * 64ull);

    bool dataPreserved = true;
    for (std::uint32_t index = 0; index < allocations.size(); ++index) {
        const std::uint64_t offset = allocations[index].begin;
        if (store.cpuData()[offset] != static_cast<std::byte>(index & 0xffu) ||
            store.cpuData()[offset + 63] != static_cast<std::byte>(index & 0xffu)) {
            dataPreserved = false;
            break;
        }
    }
    CHECK(dataPreserved);
    CHECK(store.validate());

    for (const GpuAllocation allocation : allocations) {
        store.release(allocation);
    }
    CHECK(store.stats().usedBytes == 0);
    CHECK(store.validate());
}

TEST_CASE("InstanceStore reuses released ranges") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    REQUIRE(store.initialize(nullptr, layout, smallConfig()));

    const GpuAllocation first = store.allocate(64);
    const GpuAllocation second = store.allocate(64);
    const GpuAllocation third = store.allocate(64);
    REQUIRE(first == GpuAllocation{0, 64});
    REQUIRE(second == GpuAllocation{64, 128});
    REQUIRE(third == GpuAllocation{128, 192});

    store.release(second);
    CHECK(store.validate());

    const GpuAllocation reused = store.allocate(64);
    CHECK(reused == second);
    CHECK(store.validate());

    store.release(first);
    store.release(third);
    store.release(reused);
    CHECK(store.stats().usedBytes == 0);
    CHECK(store.validate());
}

TEST_CASE("InstanceStore validates write ranges and alignment") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    REQUIRE(store.initialize(nullptr, layout, smallConfig()));

    const GpuAllocation allocation = store.allocate(128);
    const auto data = pattern(64, 0x5a);
    CHECK(store.write(allocation, data.data(), data.size()));
    CHECK_FALSE(store.write(16, data.data(), data.size()));
    CHECK_FALSE(store.write(allocation, data.data(), 32));
    CHECK_FALSE(store.write(store.capacity() - 64, data.data(), 128));
    CHECK_FALSE(store.write(allocation.begin, nullptr, 64));
    CHECK(store.write(allocation.begin, data.data(), 0));
    CHECK(store.validate());
}

TEST_CASE("InstanceStore writes byte ranges for packed material properties") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    REQUIRE(store.initialize(nullptr, layout, smallConfig()));

    const auto data = pattern(16, 0x7c);
    CHECK(store.writeBytes(16, data.data(), data.size()));
    CHECK(store.cpuData()[16] == std::byte{0x7c});
    CHECK(store.cpuData()[31] == std::byte{0x7c});
    CHECK_FALSE(store.writeBytes(18, data.data(), data.size()));
    CHECK_FALSE(store.writeBytes(16, data.data(), 6));
    CHECK_FALSE(store.writeBytes(store.capacity() - 8, data.data(), data.size()));
    CHECK_FALSE(store.writeBytes(16, nullptr, data.size()));
    CHECK(store.writeBytes(16, data.data(), 0));
    CHECK(store.validate());
}

TEST_CASE("InstanceStore rejects impossible growth") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    InstanceStoreConfig config = smallConfig();
    config.allocatorBytes = 256;
    config.initialBufferBytes = 256;
    config.maxBufferBytes = 256;
    REQUIRE(store.initialize(nullptr, layout, config));

    const GpuAllocation full = store.allocate(256);
    REQUIRE(full == GpuAllocation{0, 256});
    CHECK(store.allocate(64).empty());
    CHECK_FALSE(store.ensureCapacity(512));
    CHECK(store.capacity() == 256);
    CHECK(store.validate());
}

TEST_CASE("InstanceStore rejects invalid configuration and layout") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();

    InstanceStoreConfig config = smallConfig();
    config.initialBufferBytes = 128;
    config.maxBufferBytes = 64;
    CHECK_FALSE(store.initialize(nullptr, layout, config));
    CHECK_FALSE(store.initialized());

    gfx::VertexLayout unfinished;
    unfinished.add(bgfx::Attrib::TexCoord0, 4, bgfx::AttribType::Float);
    CHECK_FALSE(store.initialize(nullptr, unfinished, smallConfig()));
}
