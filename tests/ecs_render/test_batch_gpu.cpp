#include "ecs_render/batch_table.h"
#include "ecs_render/graphics_archetype.h"
#include "ecs_render/instance_batch_allocator.h"
#include "ecs_render/instance_store.h"

#include <doctest/doctest.h>

using namespace hbg;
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

InstanceStoreConfig storeConfig() {
    InstanceStoreConfig config;
    config.allocatorBytes = 1024;
    config.initialBufferBytes = 256;
    config.maxBufferBytes = 1024;
    config.copyChunkBytes = 64;
    config.name = "test.batchStore";
    return config;
}

BatchKey makeKey(const std::uint32_t mesh, const std::uint32_t material) {
    BatchKey key;
    key.meshId = mesh;
    key.materialId = material;
    return key;
}

} // namespace

TEST_CASE("BatchTable allocates one GPU range per batch") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    REQUIRE(store.initialize(nullptr, layout, storeConfig()));

    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t archetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    InstanceStoreBatchAllocator allocator(store, archetypes);
    BatchTable table(BatchTableConfig{4, 2, &allocator});

    const BatchKey key = makeKey(1, 2);
    BatchSlot slots[5];
    for (BatchSlot& slot : slots) {
        slot = table.acquire(key, 4, archetype);
        REQUIRE(slot.valid());
    }

    REQUIRE(table.batch(0) != nullptr);
    REQUIRE(table.batch(1) != nullptr);
    CHECK(table.batch(0)->gpuAllocation == GpuAllocation{0, 256});
    CHECK(table.batch(0)->gpuStride == 64);
    CHECK(table.batch(1)->gpuAllocation == GpuAllocation{256, 512});
    CHECK(table.batch(1)->gpuStride == 64);
    CHECK(table.gpuBacked());
    CHECK(table.gpuInstanceIndex(slots[0]) == 0);
    CHECK(table.gpuInstanceIndex(slots[3]) == 3);
    CHECK(table.gpuInstanceIndex(slots[4]) == 4);

    const BatchTableStats stats = table.stats();
    CHECK(stats.gpuBatches == 2);
    CHECK(stats.gpuBytes == 512);
    CHECK(stats.activeBatches == 2);
    CHECK(stats.liveInstances == 5);
    CHECK(store.stats().usedBytes == 512);
}

TEST_CASE("BatchTable garbage collection releases and reuses GPU ranges") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    REQUIRE(store.initialize(nullptr, layout, storeConfig()));

    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t archetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    InstanceStoreBatchAllocator allocator(store, archetypes);
    BatchTable table(BatchTableConfig{4, 2, &allocator});

    const BatchKey key = makeKey(3, 4);
    const BatchSlot slot = table.acquire(key, 4, archetype);
    REQUIRE(slot.valid());
    REQUIRE(store.stats().usedBytes == 256);

    REQUIRE(table.release(slot));
    table.endFrame();
    table.endFrame();
    CHECK(table.collectGarbage() == 1);
    CHECK(store.stats().usedBytes == 0);
    CHECK(table.stats().gpuBatches == 0);
    CHECK(table.stats().gpuBytes == 0);

    const BatchSlot reused = table.acquire(makeKey(5, 6), 4, archetype);
    REQUIRE(reused.valid());
    CHECK(table.batch(reused.batch)->gpuAllocation == GpuAllocation{0, 256});
    CHECK(table.gpuInstanceIndex(reused) == 0);
}

TEST_CASE("InstanceStoreBatchAllocator rejects incompatible layouts") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    REQUIRE(store.initialize(nullptr, layout, storeConfig()));

    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t tooLarge = archetypes.findOrAdd(GraphicsArchetype({}, 128));
    InstanceStoreBatchAllocator allocator(store, archetypes);

    const std::uint32_t validArchetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    const BatchGpuAllocation invalid = allocator.allocate(kInvalidBatch, 4);
    const BatchGpuAllocation oversized = allocator.allocate(tooLarge, 4);
    const BatchGpuAllocation tooMany = allocator.allocate(
        validArchetype, allocator.maxEntitiesPerBatch(validArchetype) + 1);
    CHECK(!invalid.valid());
    CHECK(!oversized.valid());
    CHECK(!tooMany.valid());
    CHECK(allocator.maxEntitiesPerBatch(validArchetype) == kMaxBytesPerBatch / 64);
    CHECK(store.stats().usedBytes == 0);

    BatchTable table(BatchTableConfig{4, 2, &allocator});
    CHECK(!table.acquire(makeKey(1, 1), 4, tooLarge).valid());
    CHECK(table.stats().activeBatches == 0);
    CHECK(table.stats().gpuBatches == 0);
}

TEST_CASE("BatchTable clear and destruction release GPU ranges") {
    InstanceStore store;
    const gfx::VertexLayout layout = makeLayout();
    REQUIRE(store.initialize(nullptr, layout, storeConfig()));

    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t archetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    InstanceStoreBatchAllocator allocator(store, archetypes);

    BatchTable table(BatchTableConfig{4, 2, &allocator});
    REQUIRE(table.acquire(makeKey(1, 2), 4, archetype).valid());
    REQUIRE(store.stats().usedBytes == 256);
    table.clear();
    CHECK(store.stats().usedBytes == 0);

    {
        BatchTable scoped(BatchTableConfig{4, 2, &allocator});
        REQUIRE(scoped.acquire(makeKey(3, 4), 4, archetype).valid());
        REQUIRE(store.stats().usedBytes == 256);
    }
    CHECK(store.stats().usedBytes == 0);
}
