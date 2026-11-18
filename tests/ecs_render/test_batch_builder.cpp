#include "ecs/components.h"
#include "ecs/world.h"
#include "ecs_render/batch_builder.h"
#include "ecs_render/batch_table.h"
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
