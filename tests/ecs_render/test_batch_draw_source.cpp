#include "asset/mesh.h"
#include "ecs/components.h"
#include "ecs/world.h"
#include "ecs_asset/asset_registry.h"
#include "ecs_asset/ecs_render_scene.h"
#include "ecs_render/batch_builder.h"
#include "ecs_render/batch_table.h"
#include "ecs_render/ecs_batch_draw_source.h"
#include "ecs_render/extraction.h"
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
    config.name = "test.batchDrawSource";
    return config;
}

asset::Mesh makeCube() {
    asset::Mesh mesh;
    mesh.vertices.resize(3);
    mesh.indices = {0, 1, 2};
    mesh.bounds.min = Vec3(-0.5f, -0.5f, -0.5f);
    mesh.bounds.max = Vec3(0.5f, 0.5f, 0.5f);
    asset::SubMesh submesh;
    submesh.indexCount = 3;
    submesh.bounds = mesh.bounds;
    mesh.submeshes.push_back(submesh);
    return mesh;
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

} // namespace

TEST_CASE("EcsBatchDrawSource builds one persistent item per batch") {
    ecs::World world;
    makeRenderable(world.registry(), 1.0f);
    makeRenderable(world.registry(), 2.0f);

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

    ecs_asset::AssetRegistry assets;
    const ecs_asset::MeshHandle mesh = assets.addMesh("cube", makeCube());
    const ecs_asset::MaterialHandle material =
        assets.addMaterial("default", asset::Material{});
    ecs_asset::EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets));
    REQUIRE(bridge.sync(assets, renderWorld, &error));

    render::RenderScene scene;
    scene.meshes.push_back(assets.mesh(mesh));
    scene.materials.push_back(assets.material(material));

    EcsBatchDrawSource source(table, store, bridge, scene);
    source.rebuild();

    REQUIRE(source.items().size() == 1);
    const render::DrawItem& item = source.items().front();
    CHECK(item.persistentInstances);
    CHECK(item.meshIndex == 0);
    CHECK(item.materialIndex == 0);
    CHECK(item.indexCount == 3);
    CHECK(item.instanceCount == 2);
    CHECK(item.firstInstance == 0);
    CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::ShadowCaster)) != 0);
    CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::DepthOnly)) != 0);
    CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::GBuffer)) != 0);
    CHECK((item.passMask & render::kMotionVectorsPassMask) != 0);
    CHECK((item.passMask & render::kForwardPassMask) != 0);
    CHECK(item.worldBounds.valid());
    CHECK(item.batchKey != 0);
    CHECK(!source.instanceBuffer().valid());
}

TEST_CASE("EcsBatchDrawSource skips batches without a mesh view") {
    ecs::World world;
    makeRenderable(world.registry(), 0.0f);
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

    ecs_asset::AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    assets.addMaterial("default", asset::Material{});
    ecs_asset::EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets));
    REQUIRE(bridge.sync(assets, renderWorld, &error));

    render::RenderScene scene;
    scene.meshes.push_back(assets.mesh(ecs_asset::MeshHandle{0}));
    scene.materials.push_back(assets.material(ecs_asset::MaterialHandle{0}));
    scene.meshes.clear();

    EcsBatchDrawSource source(table, store, bridge, scene);
    source.rebuild();
    CHECK(source.items().empty());
}
