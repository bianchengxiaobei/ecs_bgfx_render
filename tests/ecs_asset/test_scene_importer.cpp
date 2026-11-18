#include "ecs_asset/scene_importer.h"

#include "ecs/components.h"
#include "ecs/world.h"
#include "ecs_render/extraction.h"
#include "ecs_render/render_world.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <vector>

using namespace hbg;
using namespace hbg::ecs;
using namespace hbg::ecs_asset;
using namespace hbg::ecs_render;

namespace {

Mat4 translation(float x, float y, float z) {
    Mat4 matrix = Mat4::identity();
    matrix.values[12] = x;
    matrix.values[13] = y;
    matrix.values[14] = z;
    return matrix;
}

asset::Mesh makeMesh() {
    asset::Mesh mesh;
    mesh.name = "rock";
    mesh.vertices.resize(3);
    mesh.indices = {0, 1, 2};
    mesh.bounds.min = Vec3(-1.0f, -1.0f, -1.0f);
    mesh.bounds.max = Vec3(1.0f, 1.0f, 1.0f);
    return mesh;
}

} // namespace

TEST_CASE("importInstanceGroup creates renderable entities") {
    ecs::World world;
    AssetRegistry assets;
    const MeshHandle mesh = assets.addMesh("rock", makeMesh());
    const MaterialHandle material = assets.addMaterial("rock_mat", asset::Material{});
    REQUIRE(mesh.valid());
    REQUIRE(material.valid());

    InstanceGroup group;
    group.name = "rocks";
    group.mesh = "rock";
    group.material = "rock_mat";
    group.count = 3;
    group.isStatic = true;

    InstanceBlob blob;
    blob.count = 3;
    blob.transforms = {translation(1.0f, 0.0f, 0.0f),
                       translation(2.0f, 0.0f, 0.0f),
                       translation(3.0f, 0.0f, 0.0f)};

    std::string error;
    REQUIRE(importInstanceGroup(world, assets, group, blob, &error));
    CHECK(error.empty());
    CHECK(world.size() == 3);

    auto view = world.registry().view<LocalToWorld, RenderBounds, WorldRenderBounds,
                                      MaterialMeshInfo, StaticTag>();
    std::vector<float> translations;
    std::vector<float> boundsMinX;
    view.each([&translations, &boundsMinX](const entt::entity, const LocalToWorld& localToWorld,
                                           const RenderBounds&, const WorldRenderBounds& worldBounds,
                                           const MaterialMeshInfo& info) {
        translations.push_back(localToWorld.value.values[12]);
        boundsMinX.push_back(worldBounds.value.min.x);
        CHECK(info.materialArrayIndex() == 0);
        CHECK(info.meshArrayIndex() == 0);
    });
    std::sort(translations.begin(), translations.end());
    std::sort(boundsMinX.begin(), boundsMinX.end());
    REQUIRE(translations.size() == 3);
    CHECK(translations[0] == doctest::Approx(1.0f));
    CHECK(translations[1] == doctest::Approx(2.0f));
    CHECK(translations[2] == doctest::Approx(3.0f));
    CHECK(boundsMinX[0] == doctest::Approx(0.0f));
    CHECK(boundsMinX[1] == doctest::Approx(1.0f));
    CHECK(boundsMinX[2] == doctest::Approx(2.0f));

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);
    CHECK(renderWorld.liveCount() == 3);
}

TEST_CASE("importInstanceGroup rejects missing assets and count mismatches") {
    ecs::World world;
    AssetRegistry assets;
    assets.addMesh("rock", makeMesh());
    assets.addMaterial("rock_mat", asset::Material{});

    InstanceGroup group;
    group.mesh = "missing";
    group.material = "rock_mat";
    group.count = 1;

    InstanceBlob blob;
    blob.count = 1;
    blob.transforms = {Mat4::identity()};

    std::string error;
    CHECK_FALSE(importInstanceGroup(world, assets, group, blob, &error));
    CHECK(error.find("mesh") != std::string::npos);

    group.mesh = "rock";
    group.count = 2;
    error.clear();
    CHECK_FALSE(importInstanceGroup(world, assets, group, blob, &error));
    CHECK(error.find("count") != std::string::npos);
}


namespace {

asset::Mesh makeSceneMesh(std::string name, std::size_t submeshCount) {
    asset::Mesh mesh = makeMesh();
    mesh.name = std::move(name);
    mesh.submeshes.clear();
    for (std::size_t index = 0; index < submeshCount; ++index) {
        asset::SubMesh submesh;
        submesh.indexOffset = 0;
        submesh.indexCount = 3;
        submesh.materialIndex = static_cast<std::uint32_t>(index);
        submesh.bounds = mesh.bounds;
        mesh.submeshes.push_back(submesh);
    }
    return mesh;
}

asset::ImageAsset makeImage(std::string name) {
    asset::ImageAsset image;
    image.name = std::move(name);
    image.width = 1;
    image.height = 1;
    image.pixels = {255, 255, 255, 255};
    return image;
}

} // namespace

TEST_CASE("importSceneAssets imports and remaps scene assets") {
    AssetRegistry assets;
    assets.addImage("existing", makeImage("existing"));

    render::RenderScene scene;
    scene.images.push_back(makeImage("white"));
    asset::Material material;
    material.name = "rock_mat";
    material.baseColorTexture.imageIndex = 0;
    scene.materials.push_back(material);
    scene.meshes.push_back(makeSceneMesh("rock", 1));

    const SceneAssetImport imported = importSceneAssets(scene, assets);
    REQUIRE(imported.ok());
    REQUIRE(imported.textures.size() == 1);
    REQUIRE(imported.meshes.size() == 1);
    REQUIRE(imported.materials.size() == 1);

    CHECK(imported.textures[0].value == 1);
    CHECK(assets.findImage("white") == imported.textures[0]);
    CHECK(assets.imageName(imported.textures[0]) == "white");
    CHECK(assets.findMesh("rock") == imported.meshes[0]);
    CHECK(assets.findMaterial("rock_mat") == imported.materials[0]);
    CHECK(assets.material(imported.materials[0]).baseColorTexture.imageIndex == 1);
}

TEST_CASE("importRenderScene creates per-submesh render entities") {
    ecs::World world;
    AssetRegistry assets;
    render::RenderScene scene;
    scene.images.push_back(makeImage("white"));

    asset::Material opaque;
    opaque.name = "opaque";
    scene.materials.push_back(opaque);
    asset::Material transparent;
    transparent.name = "transparent";
    transparent.alphaMode = asset::AlphaMode::Blend;
    scene.materials.push_back(transparent);

    scene.meshes.push_back(makeSceneMesh("two_submeshes", 2));
    render::RenderObject object;
    object.name = "object";
    object.meshIndex = 0;
    object.world = translation(2.0f, 0.0f, 0.0f);
    object.prevWorld = translation(1.0f, 0.0f, 0.0f);
    object.lightLayerMask = 0x1234;
    scene.objects.push_back(object);

    SceneImportStats stats;
    std::string error;
    REQUIRE(importRenderScene(world, assets, scene, SceneImportOptions{}, &stats, &error));
    CHECK(error.empty());
    CHECK(stats.objects == 1);
    CHECK(stats.entities == 2);
    CHECK(stats.submeshes == 2);
    CHECK(world.size() == 2);

    auto view = world.registry().view<LocalToWorld, RenderBounds, WorldRenderBounds, MaterialMeshInfo,
                                      RenderFilterSettings, BuiltinMaterialPropertyUnity_MatrixPreviousM>();
    std::vector<std::int8_t> submeshes;
    view.each([&submeshes, &world](const entt::entity entity, const LocalToWorld& localToWorld,
                                   const RenderBounds&, const WorldRenderBounds& worldBounds,
                                   const MaterialMeshInfo& info, const RenderFilterSettings& filter,
                                   const BuiltinMaterialPropertyUnity_MatrixPreviousM& previous) {
        submeshes.push_back(info.submesh);
        CHECK(localToWorld.value.values[12] == doctest::Approx(2.0f));
        CHECK(worldBounds.value.min.x == doctest::Approx(1.0f));
        CHECK(previous.value.values[12] == doctest::Approx(1.0f));
        CHECK(filter.renderingLayerMask == 0x1234u);
        CHECK(filter.motionMode == MotionVectorGenerationMode::Object);
        CHECK_FALSE(world.registry().all_of<StaticTag>(entity));
        CHECK(world.registry().all_of<WorldToLocalTag>(entity));
        CHECK(world.registry().all_of<PerInstanceCullingTag>(entity));
    });
    std::sort(submeshes.begin(), submeshes.end());
    REQUIRE(submeshes.size() == 2);
    CHECK(submeshes[0] == 0);
    CHECK(submeshes[1] == 1);

    std::size_t depthSorted = 0;
    for (const entt::entity entity : world.registry().view<DepthSortedTag>()) {
        (void)entity;
        ++depthSorted;
    }
    CHECK(depthSorted == 1);
}

TEST_CASE("importRenderScene marks static scenes and rejects invalid objects") {
    AssetRegistry assets;
    render::RenderScene scene;
    scene.images.push_back(makeImage("white"));
    scene.materials.push_back(asset::Material{});
    scene.meshes.push_back(makeSceneMesh("mesh", 1));
    render::RenderObject object;
    object.meshIndex = 0;
    object.world = translation(1.0f, 0.0f, 0.0f);
    object.prevWorld = object.world;
    scene.objects.push_back(object);

    ecs::World staticWorld;
    SceneImportStats staticStats;
    std::string error;
    REQUIRE(importRenderScene(staticWorld, assets, scene, SceneImportOptions{true}, &staticStats, &error));
    CHECK(staticStats.entities == 1);
    auto staticView = staticWorld.registry().view<StaticTag, RenderFilterSettings>();
    std::size_t staticCount = 0;
    staticView.each([&staticWorld, &staticCount](const entt::entity entity, const RenderFilterSettings& filter) {
        ++staticCount;
        CHECK(filter.motionMode == MotionVectorGenerationMode::Camera);
        CHECK_FALSE(staticWorld.registry().all_of<BuiltinMaterialPropertyUnity_MatrixPreviousM>(entity));
    });
    CHECK(staticCount == 1);

    render::RenderScene invalid = scene;
    invalid.objects[0].meshIndex = 99;
    ecs::World invalidWorld;
    SceneImportStats invalidStats;
    CHECK_FALSE(importRenderScene(invalidWorld, assets, invalid, SceneImportOptions{}, &invalidStats, &error));
    CHECK(error.find("unknown mesh") != std::string::npos);
    CHECK(invalidWorld.size() == 0);
}

TEST_CASE("importSceneAssets rejects invalid texture references") {
    AssetRegistry assets;
    render::RenderScene scene;
    asset::Material material;
    material.name = "bad";
    material.baseColorTexture.imageIndex = 2;
    scene.materials.push_back(material);

    const SceneAssetImport imported = importSceneAssets(scene, assets);
    CHECK_FALSE(imported.ok());
    CHECK(imported.error.find("unknown image") != std::string::npos);
    CHECK(assets.materialCount() == 0);
}


