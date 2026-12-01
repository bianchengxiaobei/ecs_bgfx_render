#include "asset/mesh.h"
#include "ecs/components.h"
#include "ecs/world.h"
#include "ecs_asset/asset_registry.h"
#include "ecs_asset/ecs_render_scene.h"
#include "ecs_render/batch_builder.h"
#include "ecs_render/batch_table.h"
#include "ecs_render/ecs_batch_draw_source.h"
#include "render/material/material_system.h"
#include "ecs_render/extraction.h"
#include "ecs_render/graphics_archetype.h"
#include "ecs_render/instance_batch_allocator.h"
#include "ecs_render/instance_store.h"
#include "ecs_render/material_property_registry.h"
#include "render/camera/view_state.h"
#include "render/culling/draw_list.h"
#include "render/scene/render_scene.h"

#include <doctest/doctest.h>

#include <array>
#include <cstring>
#include <span>
#include <vector>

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

gfx::VertexLayout makePropertyLayout() {
    gfx::VertexLayout layout;
    for (std::uint8_t index = 0; index < 16; ++index) {
        layout.add(static_cast<bgfx::Attrib::Enum>(bgfx::Attrib::TexCoord0 + index), 4,
                   bgfx::AttribType::Float);
    }
    layout.end();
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

asset::Mesh makeTwoSubmeshCube() {
    asset::Mesh mesh;
    mesh.vertices.resize(6);
    mesh.indices = {0, 1, 2, 3, 4, 5};
    mesh.bounds.min = Vec3(-0.5f, -0.5f, -0.5f);
    mesh.bounds.max = Vec3(0.5f, 0.5f, 0.5f);
    asset::SubMesh first;
    first.indexOffset = 0;
    first.indexCount = 3;
    first.bounds = mesh.bounds;
    mesh.submeshes.push_back(first);
    asset::SubMesh second;
    second.indexOffset = 3;
    second.indexCount = 3;
    second.bounds = mesh.bounds;
    mesh.submeshes.push_back(second);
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

asset::Mesh makeSkinnedCube() {
    asset::Mesh mesh = makeCube();
    mesh.hasSkin = true;
    mesh.boneWeights.resize(mesh.vertices.size());
    for (std::size_t index = 0; index < mesh.boneWeights.size(); ++index) {
        mesh.boneWeights[index].weights = Vec4(1.0f, 0.0f, 0.0f, 0.0f);
        mesh.vertices[index].skinWeights = Vec4(1.0f, 0.0f, 0.0f, 0.0f);
    }
    return mesh;
}

asset::Skin makeIdentitySkin() {
    asset::Skin skin;
    skin.boneCount = 1;
    skin.jointWorld = {Mat4::identity()};
    skin.inverseBindMatrices = {Mat4::identity()};
    skin.matrices = {Mat4::identity()};
    return skin;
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

    render::Camera camera;
    camera.world = inverse(lookAtRH(Vec3(0.0f, 0.0f, 10.0f), Vec3(0.0f, 0.0f, 0.0f),
                                    Vec3(0.0f, 1.0f, 0.0f)));
    camera.yfov = 1.0f;
    camera.aspect = 1280.0f / 720.0f;
    camera.nearClip = 0.1f;
    camera.farClip = 100.0f;
    render::ViewState viewState;
    viewState.update(camera, 1280, 720, 1.0f, false, false);
    source.prepare(viewState);
    CHECK(source.commandPathActive());
    REQUIRE(source.commands().size() == 1);
    CHECK(source.commands()[0].itemIndex == 0);
    CHECK(source.commands()[0].firstInstance == 0);
    CHECK(source.commands()[0].instanceCount == 2);
    CHECK_FALSE(source.commands()[0].compactedInstances);
    CHECK(source.compactedInstanceData().empty());
    CHECK(source.compactedInstanceCount() == 0);
}

TEST_CASE("EcsBatchDrawSource marks negative-scale batches for flipped winding") {
    ecs::World world;
    const entt::entity first = makeRenderable(world.registry(), 1.0f);
    const entt::entity second = makeRenderable(world.registry(), 2.0f);
    for (const entt::entity entity : {first, second}) {
        Mat4& worldMatrix = world.registry().get<ecs::LocalToWorld>(entity).value;
        worldMatrix.values[0] = -1.0f;
    }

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
    CHECK(item.flipWinding);
    CHECK_FALSE(item.forceNoCull);
    CHECK((item.batchStateKey & render::kWindingStateKeyBit) != 0);
}

TEST_CASE("EcsBatchDrawSource compacts partially visible batches into one command") {
    ecs::World world;
    makeRenderable(world.registry(), 0.0f);
    makeRenderable(world.registry(), 0.0f, 500.0f);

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

    render::Camera camera;
    camera.world = inverse(lookAtRH(Vec3(0.0f, 0.0f, 10.0f), Vec3(0.0f, 0.0f, 0.0f),
                                    Vec3(0.0f, 1.0f, 0.0f)));
    camera.yfov = 1.0f;
    camera.aspect = 1280.0f / 720.0f;
    camera.nearClip = 0.1f;
    camera.farClip = 100.0f;
    render::ViewState viewState;
    viewState.update(camera, 1280, 720, 1.0f, false, false);
    source.prepare(viewState);
    CHECK(source.commandPathActive());
    REQUIRE(source.commands().size() == 1);
    const render::EcsDrawCommand& command = source.commands().front();
    CHECK(command.itemIndex == 0);
    CHECK(command.firstInstance == 0);
    CHECK(command.instanceCount == 1);
    CHECK(command.compactedInstances);
    CHECK(source.compactedInstanceCount() == 1);

    const std::span<const std::byte> compacted = source.compactedInstanceData();
    REQUIRE(compacted.size() == store.stride());
    const BatchId batchId = static_cast<BatchId>(source.items().front().batchKey - 1);
    const RenderBatch* batch = table.batch(batchId);
    REQUIRE(batch != nullptr);
    std::uint32_t visibleSlot = UINT32_MAX;
    for (std::uint32_t slot = 0; slot < renderWorld.slotCount(); ++slot) {
        if (renderWorld.validSlot(slot) && renderWorld.worldBounds()[slot].center().z < 100.0f) {
            visibleSlot = slot;
            break;
        }
    }
    REQUIRE(visibleSlot != UINT32_MAX);
    const std::uint64_t gpuInstance = table.gpuInstanceIndex(
        BatchSlot{batchId, renderWorld.slotInBatch(visibleSlot)});
    REQUIRE(gpuInstance != UINT64_MAX);
    const auto sourceBytes = store.cpuData();
    const std::uint64_t sourceOffset = gpuInstance * store.stride();
    REQUIRE(sourceOffset + store.stride() <= sourceBytes.size());
    CHECK(std::memcmp(compacted.data(), sourceBytes.data() + sourceOffset, store.stride()) == 0);

    for (std::uint32_t slot = 0; slot < renderWorld.slotCount(); ++slot) {
        if (!renderWorld.validSlot(slot)) {
            continue;
        }
        Bounds& bounds = renderWorld.worldBounds()[slot];
        bounds.min = Vec3(-0.5f, -0.5f, 499.5f);
        bounds.max = Vec3(0.5f, 0.5f, 500.5f);
    }
    source.prepare(viewState);
    CHECK(source.commandPathActive());
    CHECK(source.commands().empty());
    CHECK(source.compactedInstanceCount() == 0);
}

TEST_CASE("EcsBatchDrawSource culls Hi-Z occluded instances before building commands") {
    ecs::World world;
    makeRenderable(world.registry(), 2.0f);
    makeRenderable(world.registry(), 0.0f, -5.0f);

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
    REQUIRE(source.items().front().instanceCount == 2);

    render::Camera camera;
    camera.world = inverse(lookAtRH(Vec3(0.0f, 0.0f, 10.0f), Vec3(0.0f, 0.0f, 0.0f),
                                    Vec3(0.0f, 1.0f, 0.0f)));
    camera.yfov = 1.0f;
    camera.aspect = 1280.0f / 720.0f;
    camera.nearClip = 0.1f;
    camera.farClip = 100.0f;
    render::ViewState viewState;
    viewState.update(camera, 1280, 720, 1.0f, false, false);

    std::vector<float> depth(160u * 90u, 0.991f);
    render::EcsOcclusionSnapshot snapshot;
    snapshot.viewProjection = viewState.constants().viewProj;
    snapshot.nearPlane = camera.nearClip;
    snapshot.width = 160;
    snapshot.height = 90;
    snapshot.sequence = 1;
    source.setOcclusionData(snapshot, depth);

    source.prepare(viewState);
    CHECK(source.occlusionStats().active);
    CHECK(source.occlusionStats().tested == 2);
    CHECK(source.occlusionStats().occluded == 1);
    REQUIRE(source.commands().size() == 1);
    CHECK(source.commands().front().instanceCount == 1);
    CHECK(source.commands().front().compactedInstances);
    CHECK(source.compactedInstanceCount() == 1);

    source.clearOcclusionData();
    source.prepare(viewState);
    CHECK_FALSE(source.occlusionStats().active);
    CHECK(source.occlusionStats().tested == 0);
    CHECK(source.commands().size() == 1);
    CHECK(source.commands().front().instanceCount == 2);
}

TEST_CASE("EcsBatchDrawSource routes unlit materials through the forward-only pass") {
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
    asset::Material material;
    material.name = "unlit";
    material.type = asset::MaterialType::Unlit;
    const ecs_asset::MeshHandle mesh = assets.addMesh("cube", makeCube());
    const ecs_asset::MaterialHandle materialHandle = assets.addMaterial("unlit", material);
    ecs_asset::EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets));
    REQUIRE(bridge.sync(assets, renderWorld, &error));

    render::RenderScene scene;
    scene.meshes.push_back(assets.mesh(mesh));
    scene.materials.push_back(assets.material(materialHandle));

    EcsBatchDrawSource source(table, store, renderWorld, bridge, scene);
    source.rebuild();
    REQUIRE(source.items().size() == 1);
    const render::DrawItem& item = source.items().front();
    CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::ForwardOnly)) != 0);
    CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::DepthForwardOnly)) != 0);
    CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::ShadowCaster)) != 0);
    CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::Forward)) == 0);
    CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::GBuffer)) == 0);
    CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::DepthOnly)) == 0);

    render::Camera camera;
    camera.world = inverse(lookAtRH(Vec3(0.0f, 0.0f, 10.0f), Vec3(0.0f, 0.0f, 0.0f),
                                    Vec3(0.0f, 1.0f, 0.0f)));
    camera.yfov = 1.0f;
    camera.aspect = 1280.0f / 720.0f;
    camera.nearClip = 0.1f;
    camera.farClip = 100.0f;
    render::ViewState viewState;
    viewState.update(camera, 1280, 720, 1.0f, false, false);
    source.prepare(viewState);

    render::DrawListDesc desc;
    desc.passTags = render::kForwardOnlyOpaquePassMask;
    desc.queueRange = render::kRenderQueueRangeAllOpaque;
    desc.frustumCull = false;
    render::DrawList forwardOnly;
    forwardOnly.buildFromSource(source, viewState, desc);
    CHECK(forwardOnly.size() == 1);

    desc.passTags = render::kAllTransparentPassMask;
    desc.queueRange = render::kRenderQueueRangeAllTransparentWithLowRes;
    render::DrawList transparent;
    transparent.buildFromSource(source, viewState, desc);
    CHECK(transparent.size() == 0);
}

TEST_CASE("EcsBatchDrawSource routes SH forward-only and lightmap through GBuffer") {
    ecs::World world;
    const entt::entity shEntity = makeRenderable(world.registry(), -1.0f);
    const entt::entity lightmapEntity = makeRenderable(world.registry(), 0.0f);
    makeRenderable(world.registry(), 1.0f);

    ecs::BuiltinMaterialPropertyUnity_SHCoefficients sh;
    sh.value.sh[0] = Vec4(0.1f, 0.2f, 0.3f, 0.4f);
    world.registry().emplace<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(shEntity, sh);
    world.registry().emplace<ecs::BuiltinMaterialPropertyUnity_LightmapST>(lightmapEntity).value =
        Vec4(1.0f, 1.0f, 0.0f, 0.0f);
    world.registry()
        .emplace<ecs::BuiltinMaterialPropertyUnity_LightmapIndex>(lightmapEntity)
        .value = Vec4(0.0f, 0.0f, 0.0f, 0.0f);

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    InstanceStoreConfig propertyStoreConfig = storeConfig();
    propertyStoreConfig.allocatorBytes = 4096;
    propertyStoreConfig.maxBufferBytes = 4096;
    InstanceStore store;
    REQUIRE(store.initialize(nullptr, makePropertyLayout(), propertyStoreConfig));
    MaterialPropertyRegistry properties;
    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t emptyArchetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    InstanceStoreBatchAllocator allocator(store, archetypes);
    BatchTable table(BatchTableConfig{4, 2, &allocator});
    EcsBatchBuilder builder(table, store, emptyArchetype, 4);
    builder.setMaterialPropertySource(world.registry(), properties, archetypes);
    std::string error;
    INFO(error);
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
    REQUIRE(source.items().size() == 3);

    std::uint32_t forwardOnlyCount = 0;
    std::uint32_t gbufferCount = 0;
    std::uint32_t lightmapCount = 0;
    for (const render::DrawItem& item : source.items()) {
        const bool hasSH = (item.instancePropertyMask & kInstanceSHPropertyMask) != 0;
        const bool hasLightmap = (item.instancePropertyMask & kInstanceLightmapPropertyMask) != 0;
        if (hasSH) {
            ++forwardOnlyCount;
            CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::ForwardOnly)) != 0);
            CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::Forward)) == 0);
            CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::GBuffer)) == 0);
            CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::DepthOnly)) != 0);
            CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::ShadowCaster)) != 0);
        } else {
            ++gbufferCount;
            CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::ForwardOnly)) == 0);
            CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::Forward)) != 0);
            CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::GBuffer)) != 0);
            if (hasLightmap) {
                ++lightmapCount;
                CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::DepthOnly)) != 0);
                CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::ShadowCaster)) != 0);
            }
        }
    }
    CHECK(forwardOnlyCount == 1);
    CHECK(gbufferCount == 2);
    CHECK(lightmapCount == 1);

    render::Camera camera;
    camera.world = inverse(lookAtRH(Vec3(0.0f, 0.0f, 10.0f), Vec3(0.0f, 0.0f, 0.0f),
                                    Vec3(0.0f, 1.0f, 0.0f)));
    camera.yfov = 1.0f;
    camera.aspect = 1280.0f / 720.0f;
    camera.nearClip = 0.1f;
    camera.farClip = 100.0f;
    render::ViewState viewState;
    viewState.update(camera, 1280, 720, 1.0f, false, false);
    source.prepare(viewState);

    render::DrawListDesc desc;
    desc.queueRange = render::kRenderQueueRangeAllOpaque;
    desc.frustumCull = false;
    desc.passTags = render::kForwardOnlyOpaquePassMask;
    render::DrawList forwardOnly;
    forwardOnly.buildFromSource(source, viewState, desc);
    CHECK(forwardOnly.size() == 1);

    desc.passTags = render::shaderPassMask(render::ShaderPass::GBuffer);
    render::DrawList gbuffer;
    gbuffer.buildFromSource(source, viewState, desc);
    CHECK(gbuffer.size() == 2);

    desc.passTags = render::kForwardPassMask;
    render::DrawList opaque;
    opaque.buildFromSource(source, viewState, desc);
    CHECK(opaque.size() == 3);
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
    source.prepare(viewState);
    CHECK(source.commandPathActive());
    REQUIRE(source.commands().size() == 3);
    for (const render::EcsDrawCommand& command : source.commands()) {
        CHECK(command.instanceCount == 1);
        CHECK_FALSE(command.compactedInstances);
    }

    render::DrawList list;
    list.buildFromSource(source, viewState, desc);
    render::DrawList commandList;
    commandList.buildFromCommands(source, viewState, desc);

    REQUIRE(list.size() == 3);
    REQUIRE(commandList.size() == 3);
    for (std::size_t index = 0; index < 3; ++index) {
        CHECK(commandList.items()[index].world.values[14] ==
              doctest::Approx(list.items()[index].world.values[14]));
        CHECK(commandList.items()[index].commandIndex != UINT32_MAX);
    }
    CHECK(list.items()[0].world.values[14] == doctest::Approx(-0.8f));
    CHECK(list.items()[1].world.values[14] == doctest::Approx(0.0f));
    CHECK(list.items()[2].world.values[14] == doctest::Approx(0.8f));
    CHECK(list.items()[0].distance > list.items()[1].distance);
    CHECK(list.items()[1].distance > list.items()[2].distance);

    camera.world = inverse(lookAtRH(Vec3(0.0f, 0.0f, 1000.0f), Vec3(0.0f, 0.0f, 1001.0f),
                                    Vec3(0.0f, 1.0f, 0.0f)));
    viewState.update(camera, 1280, 720, 1.0f, false, false);
    source.prepare(viewState);
    CHECK(source.commands().empty());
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
    filter.sortingLayer = 7;
    filter.sortingOrder = -4;
    filter.rendererPriority = 11;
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
    CHECK(item.sortKey.sortingLayer == 7);
    CHECK(item.sortKey.sortingOrder == -4);
    CHECK(item.sortKey.rendererPriority == 11);
    CHECK(item.shadowCastingMode == render::ShadowCastingMode::ShadowsOnly);
    CHECK(item.motionMode == render::MotionVectorGenerationMode::Camera);
    CHECK_FALSE(item.receiveShadows);
    CHECK(item.staticShadowCaster);
    CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::ShadowCaster)) != 0);
    CHECK((item.passMask & render::shaderPassMask(render::ShaderPass::GBuffer)) == 0);
    CHECK((item.passMask & render::kMotionVectorsPassMask) == 0);
}

TEST_CASE("EcsBatchDrawSource emits skinned entities as per-instance draws") {
    ecs::World world;
    const entt::entity first = makeRenderable(world.registry(), -1.0f);
    const entt::entity second = makeRenderable(world.registry(), 1.0f);

    ecs_asset::AssetRegistry assets;
    const ecs_asset::MeshHandle mesh = assets.addMesh("skin", makeSkinnedCube());
    const ecs_asset::MaterialHandle material =
        assets.addMaterial("default", asset::Material{});
    const ecs_asset::SkinHandle skin = assets.addSkin("skinAsset", makeIdentitySkin());
    world.registry().emplace<ecs::SkinAssetHandle>(first, ecs::SkinAssetHandle{skin.value});
    world.registry().emplace<ecs::SkinAssetHandle>(second, ecs::SkinAssetHandle{skin.value});

    RenderWorld skinnedWorld;
    extractAll(world.registry(), skinnedWorld);

    InstanceStore store;
    REQUIRE(store.initialize(nullptr, makeLayout(), storeConfig()));
    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t archetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    InstanceStoreBatchAllocator allocator(store, archetypes);
    BatchTable table(BatchTableConfig{2, 2, &allocator});
    EcsBatchBuilder builder(table, store, archetype, 2);
    std::string error;
    REQUIRE(builder.rebuild(skinnedWorld, &error));

    ecs_asset::EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets));
    REQUIRE(bridge.sync(assets, skinnedWorld, &error, false));

    render::RenderScene scene;
    scene.meshes.push_back(assets.mesh(mesh));
    scene.materials.push_back(assets.material(material));

    EcsBatchDrawSource source(table, store, skinnedWorld, bridge, scene, nullptr, &assets);
    source.rebuild();

    REQUIRE(source.items().size() == 2);
    for (const render::DrawItem& item : source.items()) {
        REQUIRE(item.skin != nullptr);
        CHECK(item.skin->valid());
        CHECK_FALSE(item.persistentInstances);
        CHECK(item.instanceCount == 1);
        CHECK(item.forceSeparateBatch);
    }

    source.updateDeformation();
    std::array<std::uint32_t, 2> currentOffsets{};
    for (std::size_t index = 0; index < source.items().size(); ++index) {
        const render::DrawItem& item = source.items()[index];
        currentOffsets[index] = item.deformedVertexOffset;
        CHECK(item.deformedVertexOffset != UINT32_MAX);
        CHECK(item.deformedVertexCount == 3);
        CHECK(item.skinInfluenceCount == 1);
        CHECK(item.previousDeformedVertexOffset == UINT32_MAX);
        CHECK(item.previousDeformedVertexCount == 0);
    }
    render::EcsPickInstance pick;
    const std::uint32_t firstSlot = skinnedWorld.find(first);
    REQUIRE(firstSlot != RenderWorld::kInvalidSlot);
    REQUIRE(source.fillPickInstance(firstSlot, pick));
    CHECK(pick.deformedVertexOffset != UINT32_MAX);
    CHECK(pick.deformedVertexCount == 3);
    source.updateDeformation();
    for (std::size_t index = 0; index < source.items().size(); ++index) {
        const render::DrawItem& item = source.items()[index];
        CHECK(item.previousDeformedVertexOffset == currentOffsets[index]);
        CHECK(item.previousDeformedVertexCount == item.deformedVertexCount);
    }
    source.resetDeformationHistory();
    for (const render::DrawItem& item : source.items()) {
        CHECK(item.previousDeformedVertexOffset == UINT32_MAX);
        CHECK(item.previousDeformedVertexCount == 0);
    }

    render::Camera camera;
    camera.world = inverse(lookAtRH(Vec3(0.0f, 0.0f, 10.0f), Vec3(0.0f, 0.0f, 0.0f),
                                    Vec3(0.0f, 1.0f, 0.0f)));
    render::ViewState viewState;
    viewState.update(camera, 1280, 720, 1.0f, false, false);
    source.prepare(viewState);
    CHECK_FALSE(source.commandPathActive());
    CHECK(source.commands().empty());
}

TEST_CASE("Wireframe ranges follow mesh submesh boundaries") {
    asset::Mesh mesh = makeTwoSubmeshCube();
    const render::WireframeIndexData data = render::buildWireframeIndexData(mesh);
    CHECK(data.indices.size() == 12);
    REQUIRE(data.ranges.size() == 2);
    CHECK(data.ranges[0].indexOffset == 0);
    CHECK(data.ranges[0].indexCount == 6);
    CHECK(data.ranges[1].indexOffset == 6);
    CHECK(data.ranges[1].indexCount == 6);

    asset::Mesh single;
    single.indices = {0, 1, 2};
    const render::WireframeIndexData singleData = render::buildWireframeIndexData(single);
    CHECK(singleData.indices.size() == 6);
    REQUIRE(singleData.ranges.size() == 1);
    CHECK(singleData.ranges[0].indexOffset == 0);
    CHECK(singleData.ranges[0].indexCount == 6);
}

TEST_CASE("EcsBatchDrawSource resolves each entity's selected submesh range") {
    ecs::World world;
    const entt::entity first = makeRenderable(world.registry(), 1.0f);
    const entt::entity second = makeRenderable(world.registry(), 2.0f);
    world.registry().get<ecs::MaterialMeshInfo>(second).submesh = 1;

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
    const ecs_asset::MeshHandle mesh = assets.addMesh("twoSubmesh", makeTwoSubmeshCube());
    const ecs_asset::MaterialHandle material =
        assets.addMaterial("default", asset::Material{});
    ecs_asset::EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets));
    REQUIRE(bridge.sync(assets, renderWorld, &error, false));

    EcsBatchDrawSource source(table, store, renderWorld, bridge, bridge.scene(), nullptr,
                              &assets);
    source.rebuild();

    std::vector<render::EcsPickInstance> instances;
    source.collectPickInstances(instances);
    REQUIRE(instances.size() == 2);
    std::uint32_t firstOffset = UINT32_MAX;
    std::uint32_t secondOffset = UINT32_MAX;
    for (const render::EcsPickInstance& instance : instances) {
        CHECK(instance.subMeshIndex == 0);
        CHECK(instance.indexCount == 3);
        CHECK(instance.meshIndex < bridge.scene().meshes.size());
        if (renderWorld.entity(instance.slot) == first) {
            firstOffset = instance.indexOffset;
        } else if (renderWorld.entity(instance.slot) == second) {
            secondOffset = instance.indexOffset;
        }
    }
    CHECK(firstOffset == 0);
    CHECK(secondOffset == 3);
    CHECK(bridge.findMeshView(0, 0, 0) != bridge.findMeshView(0, 0, 1));
    (void)mesh;
    (void)material;
}

TEST_CASE("EcsBatchDrawSource exposes pickable entity slots and applies EG empty include semantics") {
    ecs::World world;
    const entt::entity first = makeRenderable(world.registry(), 1.0f);
    const entt::entity second = makeRenderable(world.registry(), 2.0f, 3.0f);
    const entt::entity disabled = makeRenderable(world.registry(), 3.0f);
    world.registry().emplace<ecs::DisableRendering>(disabled);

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
    std::vector<render::EcsPickInstance> instances;
    source.collectPickInstances(instances);
    REQUIRE(instances.size() == 2);
    bool sawFirst = false;
    bool sawSecond = false;
    std::uint32_t firstSlot = UINT32_MAX;
    std::uint32_t secondSlot = UINT32_MAX;
    for (const render::EcsPickInstance& instance : instances) {
        CHECK(instance.id() == instance.slot + 1);
        CHECK(instance.meshIndex == 0);
        CHECK(instance.materialIndex == 0);
        CHECK(instance.indexCount == 3);
        CHECK(instance.deformedVertexOffset == UINT32_MAX);
        CHECK(instance.deformedVertexCount == 0);
        CHECK_FALSE(instance.alphaClip);
        CHECK(instance.baseColorFactor.w == doctest::Approx(1.0f));
        CHECK(instance.alphaCutoff == doctest::Approx(0.5f));
        if (renderWorld.entity(instance.slot) == first) {
            sawFirst = true;
            firstSlot = instance.slot;
            CHECK(instance.world.values[12] == doctest::Approx(1.0f));
        } else if (renderWorld.entity(instance.slot) == second) {
            sawSecond = true;
            secondSlot = instance.slot;
            CHECK(instance.world.values[12] == doctest::Approx(2.0f));
            CHECK(instance.world.values[14] == doctest::Approx(3.0f));
        }
    }
    CHECK(sawFirst);
    CHECK(sawSecond);
    REQUIRE(firstSlot != UINT32_MAX);
    REQUIRE(secondSlot != UINT32_MAX);

    render::EcsPickInstance selected;
    CHECK(source.fillPickInstance(secondSlot, selected));
    CHECK(selected.slot == secondSlot);
    CHECK_FALSE(source.fillPickInstance(renderWorld.find(disabled), selected));
    CHECK_FALSE(source.fillPickInstance(UINT32_MAX, selected));

    const std::array<std::uint32_t, 1> includeSecond{secondSlot};
    source.setPickIncludeSlots(includeSecond);
    CHECK(source.pickFilterEnabled());
    source.collectPickInstances(instances);
    REQUIRE(instances.size() == 1);
    CHECK(instances.front().slot == secondSlot);
    CHECK_FALSE(source.fillPickInstance(firstSlot, selected));
    CHECK(source.fillPickInstance(secondSlot, selected));

    const std::array<std::uint32_t, 0> emptyInclude{};
    source.setPickIncludeSlots(emptyInclude);
    source.collectPickInstances(instances);
    CHECK(instances.empty());
    CHECK_FALSE(source.fillPickInstance(secondSlot, selected));

    source.clearPickFilters();
    CHECK_FALSE(source.pickFilterEnabled());
    source.collectPickInstances(instances);
    CHECK(instances.size() == 2);

    const std::array<std::uint32_t, 1> excludeFirst{firstSlot};
    source.setPickExcludeSlots(excludeFirst);
    source.collectPickInstances(instances);
    REQUIRE(instances.size() == 1);
    CHECK(instances.front().slot == secondSlot);
    CHECK_FALSE(source.fillPickInstance(firstSlot, selected));
    CHECK(source.fillPickInstance(secondSlot, selected));

    source.setPickIncludeSlots(includeSecond);
    source.setPickExcludeSlots(includeSecond);
    source.collectPickInstances(instances);
    CHECK(instances.empty());
    CHECK_FALSE(source.fillPickInstance(secondSlot, selected));

    source.clearPickFilters();
    source.collectPickInstances(instances);
    CHECK(instances.size() == 2);
    CHECK(source.fillPickInstance(firstSlot, selected));

    const std::uint32_t firstEntity = static_cast<std::uint32_t>(entt::to_entity(first));
    const std::uint32_t secondEntity = static_cast<std::uint32_t>(entt::to_entity(second));
    const std::array<std::uint32_t, 1> includeFirstEntity{firstEntity};
    source.setPickIncludeEntities(includeFirstEntity);
    CHECK(source.pickFilterEnabled());
    source.collectPickInstances(instances);
    REQUIRE(instances.size() == 1);
    CHECK(instances.front().slot == firstSlot);
    CHECK(source.fillPickInstance(firstSlot, selected));
    CHECK_FALSE(source.fillPickInstance(secondSlot, selected));

    const std::array<std::uint32_t, 0> emptyEntityInclude{};
    source.setPickIncludeEntities(emptyEntityInclude);
    source.collectPickInstances(instances);
    CHECK(instances.size() == 2);
    CHECK_FALSE(source.fillPickInstance(firstSlot, selected));
    CHECK_FALSE(source.fillPickInstance(secondSlot, selected));

    source.clearPickFilters();
    const std::array<std::uint32_t, 1> excludeSecondEntity{secondEntity};
    source.setPickExcludeEntities(excludeSecondEntity);
    source.collectPickInstances(instances);
    REQUIRE(instances.size() == 1);
    CHECK(instances.front().slot == firstSlot);
    CHECK(source.fillPickInstance(firstSlot, selected));
    CHECK_FALSE(source.fillPickInstance(secondSlot, selected));

    source.clearPickFilters();
    const std::array<std::uint32_t, 0> emptyEntityExclude{};
    source.setPickExcludeEntities(emptyEntityExclude);
    source.collectPickInstances(instances);
    CHECK(instances.size() == 2);

    source.setPickIncludeEntities(includeFirstEntity);
    source.setPickExcludeEntities(includeFirstEntity);
    source.collectPickInstances(instances);
    CHECK(instances.empty());

    source.clearPickFilters();
    source.setPickIncludeSlots(includeSecond);
    source.setPickIncludeEntities(includeFirstEntity);
    source.collectPickInstances(instances);
    CHECK(instances.empty());
    CHECK_FALSE(source.fillPickInstance(secondSlot, selected));

    source.clearPickFilters();
    CHECK_FALSE(source.pickFilterEnabled());
    source.collectPickInstances(instances);
    CHECK(instances.size() == 2);
}

TEST_CASE("EcsBatchDrawSource resolves effective alpha clip pick properties") {
    ecs::World world;
    const entt::entity entity = makeRenderable(world.registry(), 0.0f);
    world.registry().emplace<ecs::HDRPMaterialPropertyBaseColor>(entity).value =
        Vec4(1.0f, 1.0f, 1.0f, 0.25f);
    world.registry().emplace<ecs::HDRPMaterialPropertyAlphaCutoff>(entity).value = 0.75f;

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    InstanceStoreConfig config = storeConfig();
    config.allocatorBytes = 4096;
    config.maxBufferBytes = 4096;
    InstanceStore store;
    REQUIRE(store.initialize(nullptr, makePropertyLayout(), config));
    GraphicsArchetypeRegistry archetypes;
    const std::uint32_t emptyArchetype = archetypes.findOrAdd(GraphicsArchetype({}, 64));
    InstanceStoreBatchAllocator allocator(store, archetypes);
    BatchTable table(BatchTableConfig{2, 2, &allocator});
    EcsBatchBuilder builder(table, store, emptyArchetype, 2);
    MaterialPropertyRegistry properties;
    builder.setMaterialPropertySource(world.registry(), properties, archetypes);
    std::string error;
    INFO(error);
    REQUIRE(builder.rebuild(renderWorld, &error));

    ecs_asset::AssetRegistry assets;
    const ecs_asset::MeshHandle mesh = assets.addMesh("cube", makeCube());
    asset::Material alphaMaterial;
    alphaMaterial.alphaMode = asset::AlphaMode::Mask;
    alphaMaterial.alphaCutoff = 0.5f;
    alphaMaterial.alphaRemapMin = 0.25f;
    alphaMaterial.alphaRemapMax = 0.75f;
    alphaMaterial.cullMode = asset::CullMode::Front;
    alphaMaterial.baseColorFactor = Vec4(1.0f, 1.0f, 1.0f, 0.8f);
    const ecs_asset::MaterialHandle material =
        assets.addMaterial("default", alphaMaterial);
    ecs_asset::EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets));
    REQUIRE(bridge.sync(assets, renderWorld, &error));

    render::RenderScene scene;
    scene.meshes.push_back(assets.mesh(mesh));
    scene.materials.push_back(assets.material(material));

    EcsBatchDrawSource source(table, store, renderWorld, bridge, scene, &builder, &assets);
    source.rebuild();
    const std::uint32_t slot = renderWorld.find(entity);
    REQUIRE(slot != RenderWorld::kInvalidSlot);

    render::EcsPickInstance pick;
    REQUIRE(source.fillPickInstance(slot, pick));
    CHECK(pick.materialIndex == 0);
    CHECK(pick.alphaClip);
    CHECK(pick.baseColorFactor.w == doctest::Approx(0.25f));
    CHECK(pick.alphaCutoff == doctest::Approx(0.75f));
    CHECK(pick.alphaRemapMin == doctest::Approx(0.25f));
    CHECK(pick.alphaRemapMax == doctest::Approx(0.75f));
    CHECK(pick.cullMode == asset::CullMode::Front);
}
