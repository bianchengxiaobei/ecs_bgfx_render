#include "ecs_render/batch_table.h"
#include "ecs_render/graphics_archetype.h"

#include <doctest/doctest.h>

#include <limits>

using namespace hbg;
using namespace hbg::ecs_render;

namespace {

BatchKey makeKey(const std::uint32_t mesh, const std::uint32_t material,
                 const std::uint16_t submesh = 0, const std::uint16_t filter = 0,
                 const std::uint8_t lod = 0, const std::uint32_t layout = 0,
                 const std::uint32_t pipeline = 0) {
    BatchKey key;
    key.meshId = mesh;
    key.materialId = material;
    key.submesh = submesh;
    key.filterIndex = filter;
    key.lodIndex = lod;
    key.propertyLayoutId = layout;
    key.pipelineState = pipeline;
    return key;
}

Bounds makeBounds(const Vec3& min, const Vec3& max) {
    Bounds bounds;
    bounds.min = min;
    bounds.max = max;
    return bounds;
}

} // namespace

TEST_CASE("BatchKey equality and hash cover every field") {
    const BatchKey base = makeKey(1, 2, 3, 4, 5, 6, 7);
    const BatchKey same = makeKey(1, 2, 3, 4, 5, 6, 7);
    REQUIRE(base == same);
    CHECK(BatchKeyHash{}(base) == BatchKeyHash{}(same));

    BatchKey changed = base;
    changed.meshId = 8;
    CHECK(base != changed);
    changed = base;
    changed.materialId = 9;
    CHECK(base != changed);
    changed = base;
    changed.submesh = 10;
    CHECK(base != changed);
    changed = base;
    changed.filterIndex = 11;
    CHECK(base != changed);
    changed = base;
    changed.lodIndex = 12;
    CHECK(base != changed);
changed = base;
    changed.propertyLayoutId = 13;
    CHECK(base != changed);
    changed = base;
    changed.lightmapSet = 14;
    CHECK(base != changed);
    changed = base;
    changed.pipelineState = 14;
    CHECK(base != changed);
}

TEST_CASE("GraphicsArchetype sorts properties and derives capacity") {
    GraphicsArchetype archetype(
        {
            InstanceProperty{20, 16, 8, 2},
            InstanceProperty{10, 8, 4, 1},
        },
        64);

    REQUIRE(archetype.properties().size() == 2);
    CHECK(archetype.properties()[0].nameId == 10);
    CHECK(archetype.properties()[1].nameId == 20);
    CHECK(archetype.fixedBytesPerInstance() == 64);
    CHECK(archetype.propertyBytesPerInstance() == 24);
    CHECK(archetype.bytesPerInstance() == 88);
    CHECK(archetype.maxEntitiesPerBatch() == (kMaxBytesPerBatch - 64) / 24);
    CHECK(archetype.layoutId() != 0);

    GraphicsArchetype reordered(
        {
            InstanceProperty{10, 8, 4, 1},
            InstanceProperty{20, 16, 8, 2},
        },
        64);
    CHECK(archetype == reordered);
    CHECK(archetype.layoutId() == reordered.layoutId());

    GraphicsArchetype different(
        {
            InstanceProperty{10, 8, 4, 1},
        },
        64);
    CHECK(archetype != different);
    CHECK(archetype.layoutId() != different.layoutId());
}

TEST_CASE("GraphicsArchetype aligns property streams for SoA batch allocations") {
    const GraphicsArchetype archetype(
        {
            InstanceProperty{20, 16, 8, 2},
            InstanceProperty{10, 8, 4, 1},
        },
        64);

    const std::vector<PropertyStream> streams = archetype.propertyStreams(3);
    REQUIRE(streams.size() == 2);
    CHECK(streams[0].nameId == 10);
    CHECK(streams[0].offset == 0);
    CHECK(streams[0].sizeBytes == 32);
    CHECK(streams[1].nameId == 20);
    CHECK(streams[1].offset == 32);
    CHECK(streams[1].sizeBytes == 48);
    CHECK(archetype.batchPropertyBytes(3) == 80);
    CHECK(archetype.batchBytes(3) == 64 * 3 + 80);
    CHECK(archetype.batchPropertyBytes(0) == 0);

    const std::vector<PropertyStream> single = archetype.propertyStreams(1);
    REQUIRE(single.size() == 2);
    CHECK(single[0].sizeBytes == 16);
    CHECK(single[1].offset == 16);
    CHECK(single[1].sizeBytes == 16);
    CHECK(archetype.batchPropertyBytes(1) == 32);
}

TEST_CASE("GraphicsArchetypeRegistry deduplicates equivalent layouts") {
    GraphicsArchetypeRegistry registry;

    const std::uint32_t first = registry.findOrAdd(GraphicsArchetype(
        {
            InstanceProperty{2, 16, 16, 1},
            InstanceProperty{1, 8, 8, 1},
        },
        64));
    const std::uint32_t duplicate = registry.findOrAdd(GraphicsArchetype(
        {
            InstanceProperty{1, 8, 8, 1},
            InstanceProperty{2, 16, 16, 1},
        },
        64));
    const std::uint32_t different = registry.findOrAdd(GraphicsArchetype(
        {
            InstanceProperty{1, 8, 8, 1},
        },
        64));

    CHECK(first == 0);
    CHECK(duplicate == first);
    CHECK(different == 1);
    CHECK(registry.count() == 2);
    CHECK(registry.at(first).properties()[0].nameId == 1);
}

TEST_CASE("BatchTable splits one key across capacity-limited batches") {
    BatchTable table(BatchTableConfig{4, 2});
    const BatchKey key = makeKey(1, 2, 3, 4, 5, 100, 200);

    BatchSlot slots[5];
    for (std::uint32_t i = 0; i < 5; ++i) {
        slots[i] = table.acquire(key, 4);
        REQUIRE(slots[i].valid());
    }

    CHECK(slots[0].batch == 0);
    CHECK(slots[0].slot == 0);
    CHECK(slots[3].batch == 0);
    CHECK(slots[3].slot == 3);
    CHECK(slots[4].batch == 1);
    CHECK(slots[4].slot == 0);
    CHECK(table.batchesForKey(key).size() == 2);

    const RenderBatch* first = table.batch(0);
    const RenderBatch* second = table.batch(1);
    REQUIRE(first != nullptr);
    REQUIRE(second != nullptr);
    CHECK(first->firstInstance == 0);
    CHECK(first->capacity == 4);
    CHECK(first->liveCount == 4);
    CHECK(second->firstInstance == 4);
    CHECK(second->capacity == 4);
    CHECK(second->liveCount == 1);

    const BatchTableStats stats = table.stats();
    CHECK(stats.activeBatches == 2);
    CHECK(stats.liveInstances == 5);
    CHECK(stats.totalCapacity == 8);
    CHECK(stats.freeInstances == 3);
    CHECK(table.instanceIndex(slots[0]) == 0);
    CHECK(table.instanceIndex(slots[4]) == 4);
}

TEST_CASE("BatchTable reuses released slots and grows the next batch") {
    BatchTable table(BatchTableConfig{4, 2});
    const BatchKey key = makeKey(3, 4);

    const BatchSlot first = table.acquire(key, 4);
    const BatchSlot second = table.acquire(key, 4);
    const BatchSlot third = table.acquire(key, 4);
    REQUIRE(first.valid());
    REQUIRE(second.valid());
    REQUIRE(third.valid());
    CHECK(first.slot == 0);
    CHECK(second.slot == 1);
    CHECK(third.slot == 2);

    CHECK(table.release(second));
    const BatchSlot reused = table.acquire(key, 4);
    CHECK(reused.batch == first.batch);
    CHECK(reused.slot == 1);
    CHECK(table.batch(first.batch)->version == 5);

    CHECK(table.release(first));
    const BatchSlot reusedFirst = table.acquire(key, 4);
    CHECK(reusedFirst.batch == first.batch);
    CHECK(reusedFirst.slot == 0);

    const BatchSlot filled = table.acquire(key, 4);
    CHECK(filled.batch == first.batch);
    CHECK(filled.slot == 3);
    CHECK(table.stats().liveInstances == 4);

    const BatchSlot newBatch = table.acquire(key, 4);
    CHECK(newBatch.batch == 1);
    CHECK(newBatch.slot == 0);
    CHECK(table.stats().liveInstances == 5);
}

TEST_CASE("BatchTable keeps different keys in separate batches") {
    BatchTable table(BatchTableConfig{4, 2});
    const BatchKey alpha = makeKey(1, 1);
    const BatchKey beta = makeKey(1, 2);

    const BatchSlot a = table.acquire(alpha, 4);
    const BatchSlot b = table.acquire(beta, 4);
    REQUIRE(a.valid());
    REQUIRE(b.valid());
    CHECK(a.batch == 0);
    CHECK(b.batch == 1);
    CHECK(table.batch(0)->firstInstance == 0);
    CHECK(table.batch(1)->firstInstance == 4);
    CHECK(table.find(alpha) == a.batch);
    CHECK(table.find(beta) == b.batch);
    CHECK(table.find(makeKey(9, 9)) == kInvalidBatch);
    CHECK(table.findOrCreate(alpha, 4) == a.batch);

    const BatchId created = table.findOrCreate(makeKey(7, 7), 2);
    REQUIRE(created != kInvalidBatch);
    REQUIRE(table.batch(created) != nullptr);
    CHECK(table.batch(created)->capacity == 2);
    CHECK(table.batch(created)->firstInstance == 8);
    CHECK(table.stats().activeBatches == 3);
}

TEST_CASE("BatchTable delays garbage collection and reuses coalesced ranges") {
    BatchTable table(BatchTableConfig{4, 2});
    const BatchKey alpha = makeKey(1, 1);
    const BatchKey beta = makeKey(1, 2);

    const BatchSlot a = table.acquire(alpha, 4);
    const BatchSlot b = table.acquire(beta, 4);
    REQUIRE(table.release(a));
    REQUIRE(table.release(b));
    CHECK(table.collectGarbage() == 0);

    table.endFrame();
    CHECK(table.collectGarbage() == 0);
    table.endFrame();
    CHECK(table.collectGarbage() == 2);

    CHECK(!table.valid(0));
    CHECK(!table.valid(1));
    CHECK(table.batch(0) == nullptr);
    CHECK(table.stats().activeBatches == 0);
    CHECK(table.stats().totalCapacity == 0);
    CHECK(table.stats().freeInstanceRanges == 1);

    const BatchSlot reused = table.acquire(makeKey(2, 2), 4);
    REQUIRE(reused.valid());
    CHECK(reused.batch == 2);
    CHECK(table.batch(2)->firstInstance == 0);
    CHECK(table.instanceIndex(reused) == 0);
    CHECK(table.stats().totalCapacity == 4);
}

TEST_CASE("BatchTable rejects double release and stale slots") {
    BatchTable table(BatchTableConfig{2, 1});
    const BatchSlot slot = table.acquire(makeKey(1, 1), 2);
    REQUIRE(slot.valid());
    CHECK(table.release(slot));
    CHECK(!table.release(slot));

    table.endFrame();
    CHECK(table.collectGarbage() == 1);
    CHECK(!table.release(slot));
    CHECK(table.instanceIndex(slot) == UINT64_MAX);
    CHECK(table.stats().liveInstances == 0);
}

TEST_CASE("BatchTable aggregates bounds and resets versions") {
    BatchTable table(BatchTableConfig{4, 2});
    const BatchSlot slot = table.acquire(makeKey(5, 6), 4);
    REQUIRE(slot.valid());

    const std::uint32_t version = table.batch(slot.batch)->version;
    table.updateBounds(slot.batch, makeBounds(Vec3(-1, -1, -1), Vec3(1, 1, 1)));
    table.updateBounds(slot.batch, makeBounds(Vec3(0, 0, 0), Vec3(2, 2, 2)));
    REQUIRE(table.batch(slot.batch)->bounds.valid());
    CHECK(table.batch(slot.batch)->bounds.min.x == -1);
    CHECK(table.batch(slot.batch)->bounds.max.x == 2);
    CHECK(table.batch(slot.batch)->version == version + 2);

    table.resetBounds(slot.batch);
    CHECK(!table.batch(slot.batch)->bounds.valid());
    CHECK(table.batch(slot.batch)->version == version + 3);
}

TEST_CASE("BatchTable clear resets all allocation state") {
    BatchTable table(BatchTableConfig{3, 2});
    const BatchKey key = makeKey(1, 1);
    REQUIRE(table.acquire(key, 3).valid());
    table.endFrame();
    CHECK(table.frame() == 1);
    CHECK(table.stats().activeBatches == 1);

    table.clear();
    CHECK(table.frame() == 0);
    CHECK(table.stats().activeBatches == 0);
    CHECK(table.stats().liveInstances == 0);
    CHECK(table.stats().totalCapacity == 0);
    CHECK(table.find(key) == kInvalidBatch);

    const BatchSlot slot = table.acquire(key, 3);
    REQUIRE(slot.valid());
    CHECK(slot.batch == 0);
    CHECK(table.batch(slot.batch)->firstInstance == 0);
}



