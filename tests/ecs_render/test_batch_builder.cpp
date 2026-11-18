#include "ecs/components.h"
#include "ecs/world.h"
#include "ecs_render/batch_builder.h"
#include "ecs_render/batch_table.h"
#include "ecs_render/dirty_tracker.h"
#include "ecs_render/extraction.h"
#include "ecs_render/graphics_archetype.h"
#include "ecs_render/instance_batch_allocator.h"
#include "ecs_render/instance_store.h"

#include <doctest/doctest.h>

#include <cstddef>
#include <cstring>
#include <span>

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

gfx::VertexLayout makeMotionLayout() {
    gfx::VertexLayout layout;
    layout.add(bgfx::Attrib::TexCoord0, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord1, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord2, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord3, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord4, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord5, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord6, 4, bgfx::AttribType::Float)
        .add(bgfx::Attrib::TexCoord7, 4, bgfx::AttribType::Float)
        .end();
    return layout;
}

InstanceStoreConfig storeConfig() {
    InstanceStoreConfig config;
    config.allocatorBytes = 1024;
    config.initialBufferBytes = 256;
    config.maxBufferBytes = 1024;
    config.copyChunkBytes = 64;
    config.name = "test.batchBuilder";
    return config;
}

Mat4 translationX(const float x) {
    Mat4 matrix = Mat4::identity();
    matrix.values[12] = x;
    return matrix;
}

entt::entity makeRenderable(entt::registry& registry, const float x) {
    const entt::entity entity = registry.create();
    ecs::LocalToWorld localToWorld;
    localToWorld.value = translationX(x);
    registry.emplace<ecs::LocalToWorld>(entity, localToWorld);
    ecs::RenderBounds bounds;
    bounds.value.min = Vec3(-0.5f, -0.5f, -0.5f);
    bounds.value.max = Vec3(0.5f, 0.5f, 0.5f);
    registry.emplace<ecs::RenderBounds>(entity, bounds);
    registry.emplace<ecs::MaterialMeshInfo>(entity,
                                             ecs::MaterialMeshInfo::fromArrayIndices(0, 0));
    return entity;
}

float readFloat(const std::span<const std::byte> bytes, const std::size_t offset) {
    float value = 0.0f;
    std::memcpy(&value, bytes.data() + offset, sizeof(value));
    return value;
}

std::size_t gpuOffset(const RenderBatch& batch, const std::uint32_t slotInBatch,
                      const std::uint32_t stride) {
    return static_cast<std::size_t>(batch.gpuAllocation.begin) +
           static_cast<std::size_t>(slotInBatch) * stride;
}

} // namespace

TEST_CASE("EcsBatchBuilder writes transforms and assigns render slots") {
    ecs::World world;
    const entt::entity first = makeRenderable(world.registry(), 1.0f);
    const entt::entity second = makeRenderable(world.registry(), 2.0f);

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);
    REQUIRE(renderWorld.liveCount() == 2);

    InstanceStore store;
    REQUIRE(store.initialize(nullptr, makeLayout(), storeConfig()));
    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t archetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    InstanceStoreBatchAllocator allocator(store, archetypes);
    BatchTable table(BatchTableConfig{2, 2, &allocator});
    EcsBatchBuilder builder(table, store, archetype, 2);

    std::string error;
    REQUIRE(builder.rebuild(renderWorld, &error));
    CHECK(error.empty());
    CHECK(builder.slotsWritten() == 2);
    CHECK(builder.bytesWritten() == 128);
    const std::uint32_t firstSlot = renderWorld.find(first);
    const std::uint32_t secondSlot = renderWorld.find(second);
    REQUIRE(firstSlot != RenderWorld::kInvalidSlot);
    REQUIRE(secondSlot != RenderWorld::kInvalidSlot);
    CHECK(renderWorld.batchId(firstSlot) == 0);
    CHECK(renderWorld.batchId(secondSlot) == 0);
    CHECK(renderWorld.slotInBatch(firstSlot) + renderWorld.slotInBatch(secondSlot) == 1);

    REQUIRE(table.batch(0) != nullptr);
    CHECK(table.batch(0)->gpuAllocation == GpuAllocation{0, 128});
    CHECK(table.batch(0)->liveCount == 2);
    CHECK(table.batch(0)->bounds.valid());
    CHECK(store.cpuData().size() >= 128);
    CHECK(readFloat(store.cpuData(), firstSlot * 64 + 12 * sizeof(float)) ==
          doctest::Approx(renderWorld.localToWorld()[firstSlot].values[12]));
    CHECK(readFloat(store.cpuData(), secondSlot * 64 + 12 * sizeof(float)) ==
          doctest::Approx(renderWorld.localToWorld()[secondSlot].values[12]));

    const UploadStats uploadStats = builder.uploads().stats();
    CHECK(uploadStats.uploadedBytes == 128);
    CHECK(uploadStats.uploadedRanges == 1);
}

TEST_CASE("EcsBatchBuilder writes previous transforms for motion vectors") {
    ecs::World world;
    const entt::entity entity = makeRenderable(world.registry(), 1.0f);
    ecs::BuiltinMaterialPropertyUnity_MatrixPreviousM previous;
    previous.value = translationX(-3.0f);
    world.registry().emplace<ecs::BuiltinMaterialPropertyUnity_MatrixPreviousM>(entity, previous);

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    InstanceStore store;
    REQUIRE(store.initialize(nullptr, makeMotionLayout(), storeConfig()));
    CHECK(store.stride() == 128);
    CHECK(store.previousTransformOffset() == 64);
    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t archetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    InstanceStoreBatchAllocator allocator(store, archetypes);
    BatchTable table(BatchTableConfig{2, 2, &allocator});
    EcsBatchBuilder builder(table, store, archetype, 2);

    std::string error;
    REQUIRE(builder.rebuild(renderWorld, &error));
    const std::uint32_t slot = renderWorld.find(entity);
    REQUIRE(slot != RenderWorld::kInvalidSlot);

    CHECK(readFloat(store.cpuData(), slot * 128 + 12 * sizeof(float)) ==
          doctest::Approx(1.0f));
    CHECK(readFloat(store.cpuData(), slot * 128 + 64 + 12 * sizeof(float)) ==
          doctest::Approx(-3.0f));
}

TEST_CASE("EcsBatchBuilder reports missing GPU setup") {
    ecs::World world;
    makeRenderable(world.registry(), 0.0f);
    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    InstanceStore store;
    REQUIRE(store.initialize(nullptr, makeLayout(), storeConfig()));
    BatchTable table(BatchTableConfig{2, 2, nullptr});
    EcsBatchBuilder builder(table, store, 0, 2);

    std::string error;
    CHECK(!builder.rebuild(renderWorld, &error));
    CHECK(!error.empty());
    CHECK(renderWorld.batchId(0) == kInvalidBatch);
}

TEST_CASE("EcsBatchBuilder updates dirty transforms without rebuilding") {
    ecs::World world;
    RenderWorld renderWorld;
    DirtyTracker dirty;
    DirtyObserver observer(world.registry(), renderWorld, dirty);

    const entt::entity first = makeRenderable(world.registry(), 1.0f);
    const entt::entity second = makeRenderable(world.registry(), 2.0f);
    extractDirty(world.registry(), renderWorld, dirty, true);
    REQUIRE(renderWorld.liveCount() == 2);

    InstanceStore store;
    REQUIRE(store.initialize(nullptr, makeLayout(), storeConfig()));
    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t archetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    InstanceStoreBatchAllocator allocator(store, archetypes);
    BatchTable table(BatchTableConfig{2, 2, &allocator});
    EcsBatchBuilder builder(table, store, archetype, 2);

    std::string error;
    REQUIRE(builder.rebuild(renderWorld, &error));
    dirty.consume(DirtyFlags::All);
    REQUIRE(dirty.empty());

    const std::uint32_t firstSlot = renderWorld.find(first);
    const std::uint32_t secondSlot = renderWorld.find(second);
    REQUIRE(firstSlot != RenderWorld::kInvalidSlot);
    REQUIRE(secondSlot != RenderWorld::kInvalidSlot);
    REQUIRE(renderWorld.batchId(firstSlot) == renderWorld.batchId(secondSlot));
    const BatchId batchId = renderWorld.batchId(secondSlot);
    const RenderBatch* batch = table.batch(batchId);
    REQUIRE(batch != nullptr);
    const std::uint32_t slotInBatch = renderWorld.slotInBatch(secondSlot);
    const std::size_t offset = gpuOffset(*batch, slotInBatch, store.stride());
    CHECK(readFloat(store.cpuData(), offset + 12 * sizeof(float)) == doctest::Approx(2.0f));

    const std::uint64_t uploadedBefore = builder.uploads().stats().uploadedBytes;
    world.registry().get<ecs::LocalToWorld>(second).value = translationX(20.0f);
    world.registry().patch<ecs::LocalToWorld>(second);

    extractDirty(world.registry(), renderWorld, dirty);
    CHECK(hasFlag(dirty.flags(secondSlot), DirtyFlags::Transform));
    REQUIRE(builder.update(renderWorld, dirty, &error));
    CHECK(error.empty());
    CHECK(builder.bytesWritten() == 64);
    CHECK(builder.slotsWritten() == 1);
    CHECK(renderWorld.batchId(secondSlot) == batchId);
    CHECK(renderWorld.slotInBatch(secondSlot) == slotInBatch);
    CHECK(readFloat(store.cpuData(), offset + 12 * sizeof(float)) == doctest::Approx(20.0f));
    const std::size_t firstOffset =
        gpuOffset(*table.batch(batchId), renderWorld.slotInBatch(firstSlot), store.stride());
    CHECK(readFloat(store.cpuData(), firstOffset + 12 * sizeof(float)) == doctest::Approx(1.0f));
    CHECK(builder.uploads().stats().uploadedBytes == uploadedBefore + 64);
    CHECK(dirty.empty());
}

TEST_CASE("EcsBatchBuilder retires removed slots and recomputes bounds") {
    ecs::World world;
    RenderWorld renderWorld;
    DirtyTracker dirty;
    DirtyObserver observer(world.registry(), renderWorld, dirty);

    makeRenderable(world.registry(), 1.0f);
    makeRenderable(world.registry(), 2.0f);
    const entt::entity third = makeRenderable(world.registry(), 3.0f);
    extractDirty(world.registry(), renderWorld, dirty, true);
    REQUIRE(renderWorld.liveCount() == 3);

    InstanceStore store;
    REQUIRE(store.initialize(nullptr, makeLayout(), storeConfig()));
    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t archetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    InstanceStoreBatchAllocator allocator(store, archetypes);
    BatchTable table(BatchTableConfig{3, 2, &allocator});
    EcsBatchBuilder builder(table, store, archetype, 3);

    std::string error;
    REQUIRE(builder.rebuild(renderWorld, &error));
    dirty.consume(DirtyFlags::All);

    const std::uint32_t thirdSlot = renderWorld.find(third);
    REQUIRE(thirdSlot != RenderWorld::kInvalidSlot);
    const BatchId batchId = renderWorld.batchId(thirdSlot);
    const std::uint32_t thirdSlotInBatch = renderWorld.slotInBatch(thirdSlot);
    const RenderBatch* batch = table.batch(batchId);
    REQUIRE(batch != nullptr);
    CHECK(batch->bounds.max.x == doctest::Approx(3.5f));
    const std::size_t thirdOffset = gpuOffset(*batch, thirdSlotInBatch, store.stride());
    CHECK(readFloat(store.cpuData(), thirdOffset + 12 * sizeof(float)) == doctest::Approx(3.0f));

    world.destroy(third);
    extractDirty(world.registry(), renderWorld, dirty, true);
    CHECK(renderWorld.find(third) == RenderWorld::kInvalidSlot);
    REQUIRE(builder.update(renderWorld, dirty, &error));
    CHECK(builder.bytesWritten() == 64);
    CHECK(builder.slotsWritten() == 1);
    CHECK(renderWorld.liveCount() == 2);

    batch = table.batch(batchId);
    REQUIRE(batch != nullptr);
    CHECK(batch->liveCount == 2);
    CHECK(batch->highWater == 3);
    CHECK(batch->bounds.max.x == doctest::Approx(2.5f));
    CHECK(readFloat(store.cpuData(), thirdOffset + 12 * sizeof(float)) == doctest::Approx(0.0f));
    CHECK(readFloat(store.cpuData(), thirdOffset) == doctest::Approx(0.0f));

    const entt::entity fourth = makeRenderable(world.registry(), 4.0f);
    extractDirty(world.registry(), renderWorld, dirty, true);
    REQUIRE(builder.update(renderWorld, dirty, &error));
    CHECK(renderWorld.find(fourth) != RenderWorld::kInvalidSlot);
    CHECK(renderWorld.liveCount() == 3);
    CHECK(builder.bytesWritten() == 64);
    batch = table.batch(batchId);
    REQUIRE(batch != nullptr);
    CHECK(batch->liveCount == 3);
    CHECK(batch->bounds.max.x == doctest::Approx(4.5f));
    const std::uint32_t fourthSlot = renderWorld.find(fourth);
    const std::size_t fourthOffset =
        gpuOffset(*batch, renderWorld.slotInBatch(fourthSlot), store.stride());
    CHECK(readFloat(store.cpuData(), fourthOffset + 12 * sizeof(float)) == doctest::Approx(4.0f));
    CHECK(dirty.empty());
}

TEST_CASE("EcsBatchBuilder migrates slots when material changes") {
    ecs::World world;
    RenderWorld renderWorld;
    DirtyTracker dirty;
    DirtyObserver observer(world.registry(), renderWorld, dirty);

    const entt::entity first = makeRenderable(world.registry(), 1.0f);
    makeRenderable(world.registry(), 2.0f);
    extractDirty(world.registry(), renderWorld, dirty, true);
    REQUIRE(renderWorld.liveCount() == 2);

    InstanceStore store;
    REQUIRE(store.initialize(nullptr, makeLayout(), storeConfig()));
    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t archetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    InstanceStoreBatchAllocator allocator(store, archetypes);
    BatchTable table(BatchTableConfig{2, 2, &allocator});
    EcsBatchBuilder builder(table, store, archetype, 2);

    std::string error;
    REQUIRE(builder.rebuild(renderWorld, &error));
    dirty.consume(DirtyFlags::All);

    const std::uint32_t firstSlot = renderWorld.find(first);
    const BatchId oldBatchId = renderWorld.batchId(firstSlot);
    const std::uint32_t oldSlotInBatch = renderWorld.slotInBatch(firstSlot);
    const RenderBatch* oldBatch = table.batch(oldBatchId);
    REQUIRE(oldBatch != nullptr);
    const std::size_t oldOffset = gpuOffset(*oldBatch, oldSlotInBatch, store.stride());

    world.registry().get<ecs::MaterialMeshInfo>(first) =
        ecs::MaterialMeshInfo::fromArrayIndices(1, 0);
    world.registry().patch<ecs::MaterialMeshInfo>(first);
    extractDirty(world.registry(), renderWorld, dirty);
    REQUIRE(builder.update(renderWorld, dirty, &error));
    CHECK(builder.bytesWritten() == 128);
    CHECK(builder.slotsWritten() == 2);

    const BatchId newBatchId = renderWorld.batchId(firstSlot);
    CHECK(newBatchId != oldBatchId);
    CHECK(newBatchId != kInvalidBatch);
    const RenderBatch* newBatch = table.batch(newBatchId);
    REQUIRE(newBatch != nullptr);
    CHECK(newBatch->key.materialId == 1);
    CHECK(newBatch->liveCount == 1);
    CHECK(newBatch->bounds.min.x == doctest::Approx(0.5f));
    CHECK(newBatch->bounds.max.x == doctest::Approx(1.5f));

    oldBatch = table.batch(oldBatchId);
    REQUIRE(oldBatch != nullptr);
    CHECK(oldBatch->liveCount == 1);
    CHECK(oldBatch->bounds.min.x == doctest::Approx(1.5f));
    CHECK(oldBatch->bounds.max.x == doctest::Approx(2.5f));
    CHECK(readFloat(store.cpuData(), oldOffset + 12 * sizeof(float)) == doctest::Approx(0.0f));

    const std::size_t newOffset =
        gpuOffset(*newBatch, renderWorld.slotInBatch(firstSlot), store.stride());
    CHECK(readFloat(store.cpuData(), newOffset + 12 * sizeof(float)) == doctest::Approx(1.0f));

    BatchKey oldKey;
    oldKey.meshId = 0;
    oldKey.materialId = 0;
    CHECK(table.find(oldKey) == oldBatchId);
    BatchKey newKey = oldKey;
    newKey.materialId = 1;
    CHECK(table.find(newKey) == newBatchId);
    CHECK(dirty.empty());
}

TEST_CASE("EcsBatchBuilder overwrites a retired slot without overlapping uploads") {
    ecs::World world;
    RenderWorld renderWorld;
    DirtyTracker dirty;
    DirtyObserver observer(world.registry(), renderWorld, dirty);

    const entt::entity first = makeRenderable(world.registry(), 1.0f);
    makeRenderable(world.registry(), 2.0f);
    extractDirty(world.registry(), renderWorld, dirty, true);

    InstanceStore store;
    REQUIRE(store.initialize(nullptr, makeLayout(), storeConfig()));
    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t archetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    InstanceStoreBatchAllocator allocator(store, archetypes);
    BatchTable table(BatchTableConfig{2, 2, &allocator});
    EcsBatchBuilder builder(table, store, archetype, 2);

    std::string error;
    REQUIRE(builder.rebuild(renderWorld, &error));
    dirty.consume(DirtyFlags::All);

    const std::uint32_t firstSlot = renderWorld.find(first);
    const BatchId batchId = renderWorld.batchId(firstSlot);
    const std::uint32_t slotInBatch = renderWorld.slotInBatch(firstSlot);
    const RenderBatch* batch = table.batch(batchId);
    REQUIRE(batch != nullptr);

    world.destroy(first);
    const entt::entity replacement = makeRenderable(world.registry(), 5.0f);
    extractDirty(world.registry(), renderWorld, dirty, true);
    CHECK(renderWorld.find(first) == RenderWorld::kInvalidSlot);
    REQUIRE(renderWorld.find(replacement) == firstSlot);
    REQUIRE(builder.update(renderWorld, dirty, &error));
    CHECK(builder.bytesWritten() == 64);
    CHECK(builder.slotsWritten() == 1);

    batch = table.batch(batchId);
    REQUIRE(batch != nullptr);
    CHECK(batch->liveCount == 2);
    const std::size_t offset = gpuOffset(*batch, slotInBatch, store.stride());
    CHECK(readFloat(store.cpuData(), offset + 12 * sizeof(float)) == doctest::Approx(5.0f));
    CHECK(batch->bounds.min.x == doctest::Approx(1.5f));
    CHECK(batch->bounds.max.x == doctest::Approx(5.5f));
    CHECK(dirty.empty());
}

TEST_CASE("EcsBatchBuilder interns render filter settings into batch keys") {
    ecs::World world;
    const entt::entity first = makeRenderable(world.registry(), 1.0f);
    const entt::entity second = makeRenderable(world.registry(), 2.0f);

    ecs::RenderFilterSettings firstFilter;
    firstFilter.layer = 3;
    firstFilter.renderingLayerMask = 0x1234u;
    firstFilter.motionMode = ecs::MotionVectorGenerationMode::Camera;
    firstFilter.shadowCastingMode = ecs::ShadowCastingMode::Off;
    firstFilter.receiveShadows = false;
    world.registry().emplace<ecs::RenderFilterSettings>(first, firstFilter);

    ecs::RenderFilterSettings secondFilter;
    secondFilter.renderingLayerMask = 0x5678u;
    secondFilter.shadowCastingMode = ecs::ShadowCastingMode::ShadowsOnly;
    secondFilter.staticShadowCaster = true;
    world.registry().emplace<ecs::RenderFilterSettings>(second, secondFilter);

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    InstanceStore store;
    REQUIRE(store.initialize(nullptr, makeLayout(), storeConfig()));
    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t archetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    InstanceStoreBatchAllocator allocator(store, archetypes);
    BatchTable table(BatchTableConfig{2, 2, &allocator});
    EcsBatchBuilder builder(table, store, archetype, 2);

    std::string error;
    REQUIRE(builder.rebuild(renderWorld, &error));
    REQUIRE(table.batchCount() == 2);
    CHECK(table.filterCount() == 3);

    const BatchId firstBatch = renderWorld.batchId(renderWorld.find(first));
    const BatchId secondBatch = renderWorld.batchId(renderWorld.find(second));
    REQUIRE(firstBatch != kInvalidBatch);
    REQUIRE(secondBatch != kInvalidBatch);
    CHECK(firstBatch != secondBatch);

    const RenderBatch* firstRenderBatch = table.batch(firstBatch);
    const RenderBatch* secondRenderBatch = table.batch(secondBatch);
    REQUIRE(firstRenderBatch != nullptr);
    REQUIRE(secondRenderBatch != nullptr);
    CHECK(firstRenderBatch->key.filterIndex != secondRenderBatch->key.filterIndex);

    const BatchFilterSettings* storedFirst = table.filter(firstRenderBatch->key.filterIndex);
    const BatchFilterSettings* storedSecond = table.filter(secondRenderBatch->key.filterIndex);
    REQUIRE(storedFirst != nullptr);
    REQUIRE(storedSecond != nullptr);
    CHECK(storedFirst->layer == 3);
    CHECK(storedFirst->renderingLayerMask == 0x1234u);
    CHECK(storedFirst->motionMode == BatchMotionMode::Camera);
    CHECK(storedFirst->shadowCastingMode == BatchShadowMode::Off);
    CHECK_FALSE(storedFirst->receiveShadows);
    CHECK(storedSecond->renderingLayerMask == 0x5678u);
    CHECK(storedSecond->shadowCastingMode == BatchShadowMode::ShadowsOnly);
    CHECK(storedSecond->staticShadowCaster);
}

TEST_CASE("EcsBatchBuilder migrates slots when filter settings change") {
    ecs::World world;
    RenderWorld renderWorld;
    DirtyTracker dirty;
    DirtyObserver observer(world.registry(), renderWorld, dirty);

    const entt::entity entity = makeRenderable(world.registry(), 1.0f);
    extractDirty(world.registry(), renderWorld, dirty, true);

    InstanceStore store;
    REQUIRE(store.initialize(nullptr, makeLayout(), storeConfig()));
    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t archetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    InstanceStoreBatchAllocator allocator(store, archetypes);
    BatchTable table(BatchTableConfig{2, 2, &allocator});
    EcsBatchBuilder builder(table, store, archetype, 2);

    std::string error;
    REQUIRE(builder.rebuild(renderWorld, &error));
    dirty.consume(DirtyFlags::All);

    const std::uint32_t slot = renderWorld.find(entity);
    REQUIRE(slot != RenderWorld::kInvalidSlot);
    const BatchId oldBatchId = renderWorld.batchId(slot);
    REQUIRE(oldBatchId != kInvalidBatch);

    ecs::RenderFilterSettings filter;
    filter.renderingLayerMask = 0x0042u;
    filter.shadowCastingMode = ecs::ShadowCastingMode::Off;
    world.registry().emplace<ecs::RenderFilterSettings>(entity, filter);
    extractDirty(world.registry(), renderWorld, dirty);

    REQUIRE(builder.update(renderWorld, dirty, &error));
    const BatchId newBatchId = renderWorld.batchId(slot);
    REQUIRE(newBatchId != kInvalidBatch);
    CHECK(newBatchId != oldBatchId);

    const RenderBatch* newBatch = table.batch(newBatchId);
    REQUIRE(newBatch != nullptr);
    const BatchFilterSettings* stored = table.filter(newBatch->key.filterIndex);
    REQUIRE(stored != nullptr);
    CHECK(stored->renderingLayerMask == 0x0042u);
    CHECK(stored->shadowCastingMode == BatchShadowMode::Off);
}
