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
#include "render/camera/view_state.h"
#include "render/culling/draw_list.h"
#include "render/scene/render_scene.h"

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

Mat4 translationX(const float x, const float z = 0.0f) {
    Mat4 matrix = Mat4::identity();
    matrix.values[12] = x;
    matrix.values[14] = z;
    return matrix;
}

entt::entity makeRenderable(entt::registry& registry, const float x, const float z = 0.0f) {
    const entt::entity entity = registry.create();
    ecs::LocalToWorld localToWorld;
    localToWorld.value = translationX(x, z);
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

    EcsBatchDrawSource source(table, store, renderWorld, bridge, scene);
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

TEST_CASE("EcsBatchDrawSource expands transparent batches into sorted instance draws") {
    ecs::World world;
    makeRenderable(world.registry(), 0.0f, 0.8f);
    makeRenderable(world.registry(), 0.0f, 0.0f);
    makeRenderable(world.registry(), 0.0f, -0.8f);

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    InstanceStore store;
    REQUIRE(store.initialize(nullptr, makeLayout(), storeConfig()));
    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t archetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    InstanceStoreBatchAllocator allocator(store, archetypes);
    BatchTable table(BatchTableConfig{4, 2, &allocator});
    EcsBatchBuilder builder(table, store, archetype, 4);
    std::string error;
    REQUIRE(builder.rebuild(renderWorld, &error));

    ecs_asset::AssetRegistry assets;
    asset::Material transparent;
    transparent.name = "transparent";
    transparent.alphaMode = asset::AlphaMode::Blend;
    transparent.renderQueue = asset::kRenderQueueTransparent;
    const ecs_asset::MeshHandle mesh = assets.addMesh("cube", makeCube());
    const ecs_asset::MaterialHandle material = assets.addMaterial("transparent", transparent);
    ecs_asset::EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets));
    REQUIRE(bridge.sync(assets, renderWorld, &error));

    render::RenderScene scene;
    scene.meshes.push_back(assets.mesh(mesh));
    scene.materials.push_back(assets.material(material));

    EcsBatchDrawSource source(table, store, renderWorld, bridge, scene);
    source.rebuild();

    REQUIRE(source.items().size() == 3);
    for (const render::DrawItem& item : source.items()) {
        CHECK(item.transparent);
        CHECK(item.persistentInstances);
        CHECK(item.instanceCount == 1);
        CHECK(item.firstInstance < 3);
        CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::Forward)) != 0);
        CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::GBuffer)) == 0);
        CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::ShadowCaster)) == 0);
    }
    CHECK(source.items()[0].batchKey == source.items()[1].batchKey);

    render::Camera camera;
    camera.world = inverse(lookAtRH(Vec3(0.0f, 0.0f, 10.0f), Vec3(0.0f, 0.0f, 0.0f),
                                    Vec3(0.0f, 1.0f, 0.0f)));
    camera.yfov = 1.0f;
    camera.aspect = 1280.0f / 720.0f;
    camera.nearClip = 0.1f;
    camera.farClip = 100.0f;
    render::ViewState viewState;
    viewState.update(camera, 1280, 720, 1.0f, false, false);

    render::DrawListDesc desc;
    desc.passTags = render::kForwardPassMask;
    desc.queueRange = render::kRenderQueueRangeAllTransparentWithLowRes;
    desc.sortingCriteria = render::kTransparentSortingCriteria;
    desc.frustumCull = false;
    render::DrawList list;
    list.buildFromSource(source, viewState, desc);

    REQUIRE(list.size() == 3);
    CHECK(list.items()[0].world.values[14] == doctest::Approx(-0.8f));
    CHECK(list.items()[1].world.values[14] == doctest::Approx(0.0f));
    CHECK(list.items()[2].world.values[14] == doctest::Approx(0.8f));
    CHECK(list.items()[0].distance > list.items()[1].distance);
    CHECK(list.items()[1].distance > list.items()[2].distance);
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

    EcsBatchDrawSource source(table, store, renderWorld, bridge, scene);
    source.rebuild();
    CHECK(source.items().empty());
}

TEST_CASE("EcsBatchDrawSource applies filter settings to draw items") {
    ecs::World world;
    const entt::entity entity = makeRenderable(world.registry(), 0.0f);

    ecs::RenderFilterSettings filter;
    filter.renderingLayerMask = 0x1234u;
    filter.motionMode = ecs::MotionVectorGenerationMode::Camera;
    filter.shadowCastingMode = ecs::ShadowCastingMode::ShadowsOnly;
    filter.receiveShadows = false;
    filter.staticShadowCaster = true;
    world.registry().emplace<ecs::RenderFilterSettings>(entity, filter);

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

    EcsBatchDrawSource source(table, store, renderWorld, bridge, scene);
    source.rebuild();

    REQUIRE(source.items().size() == 1);
    const render::DrawItem& item = source.items().front();
    CHECK(item.lightLayerMask == 0x1234u);
    CHECK(item.shadowCastingMode == render::ShadowCastingMode::ShadowsOnly);
    CHECK(item.motionMode == render::MotionVectorGenerationMode::Camera);
    CHECK_FALSE(item.receiveShadows);
    CHECK(item.staticShadowCaster);
    CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::ShadowCaster)) != 0);
    CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::GBuffer)) == 0);
    CHECK((item.passMask & render::kMotionVectorsPassMask) == 0);
}
