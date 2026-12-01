#include "ecs_asset/scene_importer.h"

#include "ecs/components.h"
#include "ecs/world.h"
#include "ecs_render/extraction.h"
#include "ecs_render/render_world.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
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

std::array<float, 16> translationRecord(float x, float y, float z) {
    std::array<float, 16> matrix{};
    matrix[0] = 1.0f;
    matrix[5] = 1.0f;
    matrix[10] = 1.0f;
    matrix[12] = x;
    matrix[13] = y;
    matrix[14] = z;
    matrix[15] = 1.0f;
    return matrix;
}

void writeInstanceBlob(const std::filesystem::path& path,
                       const std::vector<std::array<float, 16>>& records) {
    constexpr std::uint32_t magic = 0x49534345u;
    constexpr std::uint32_t version = 1u;
    const std::uint32_t count = static_cast<std::uint32_t>(records.size());
    constexpr std::uint32_t stride = 64u;
    constexpr std::uint32_t flags = 0u;

    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    file.write(reinterpret_cast<const char*>(&version), sizeof(version));
    file.write(reinterpret_cast<const char*>(&count), sizeof(count));
    file.write(reinterpret_cast<const char*>(&stride), sizeof(stride));
    file.write(reinterpret_cast<const char*>(&flags), sizeof(flags));
    for (const auto& record : records) {
        file.write(reinterpret_cast<const char*>(record.data()), sizeof(float) * 16);
    }
}

void writeTga(const std::filesystem::path& path, std::uint8_t r, std::uint8_t g,
              std::uint8_t b, std::uint8_t a) {
    std::array<std::uint8_t, 18> header{};
    header[2] = 2;
    header[12] = 1;
    header[14] = 1;
    header[16] = 32;
    header[17] = 0x28;

    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(header.data()), header.size());
    const std::array<std::uint8_t, 4> pixel{b, g, r, a};
    file.write(reinterpret_cast<const char*>(pixel.data()), pixel.size());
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

TEST_CASE("importInstanceGroup adds per-instance lightmap properties") {
    ecs::World world;
    AssetRegistry assets;
    assets.addMesh("rock", makeMesh());
    assets.addMaterial("rock_mat", asset::Material{});

    InstanceGroup group;
    group.mesh = "rock";
    group.material = "rock_mat";
    group.count = 1;
    group.hasLightmap = true;
    group.lightmapIndex = 2;
    group.lightmapSet = 3;
    group.lightmapST = Vec4(0.5f, 0.25f, 0.125f, 0.75f);

    InstanceBlob blob;
    blob.count = 1;
    blob.transforms = {translation(1.0f, 0.0f, 0.0f)};

    std::string error;
    REQUIRE(importInstanceGroup(world, assets, group, blob, &error));
    auto view = world.registry().view<ecs::BuiltinMaterialPropertyUnity_LightmapST,
                                      ecs::BuiltinMaterialPropertyUnity_LightmapIndex>();
    REQUIRE(view.size_hint() == 1);
    const entt::entity entity = *view.begin();
    const auto& st = world.registry().get<ecs::BuiltinMaterialPropertyUnity_LightmapST>(entity);
    const auto& index =
        world.registry().get<ecs::BuiltinMaterialPropertyUnity_LightmapIndex>(entity);
    CHECK(st.value == Vec4(0.5f, 0.25f, 0.125f, 0.75f));
    CHECK(index.value.x == doctest::Approx(2.0f));
    CHECK(index.value.y == doctest::Approx(3.0f));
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
        CHECK_FALSE(staticWorld.registry().all_of<FrozenRenderSceneTag>(entity));
        CHECK_FALSE(staticWorld.registry().all_of<BuiltinMaterialPropertyUnity_MatrixPreviousM>(entity));
    });
    CHECK(staticCount == 1);

    ecs::World frozenWorld;
    AssetRegistry frozenAssets;
    SceneImportStats frozenStats;
    REQUIRE(importRenderScene(frozenWorld, frozenAssets, scene,
                              SceneImportOptions{true, true}, &frozenStats, &error));
    CHECK(frozenStats.entities == 1);
    auto frozenView = frozenWorld.registry().view<StaticTag, FrozenRenderSceneTag,
                                                   RenderFilterSettings>();
    std::size_t frozenCount = 0;
    for (const entt::entity entity : frozenView) {
        ++frozenCount;
        const FrozenRenderSceneTag& frozen =
            frozenWorld.registry().get<FrozenRenderSceneTag>(entity);
        const RenderFilterSettings& filter =
            frozenWorld.registry().get<RenderFilterSettings>(entity);
        CHECK(frozen.sceneGuid.high == 0);
        CHECK(frozen.sceneGuid.low == 0);
        CHECK(frozen.sectionIndex == 0);
        CHECK(frozen.hasStreamedLOD == 0);
        CHECK(filter.motionMode == MotionVectorGenerationMode::Camera);
    }
    CHECK(frozenCount == 1);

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



TEST_CASE("importInstanceGroup adds custom and ambient probe components") {
    ecs::World world;
    AssetRegistry assets;
    assets.addMesh("rock", makeMesh());
    assets.addMaterial("rock_mat", asset::Material{});

    InstanceBlob blob;
    blob.count = 1;
    blob.transforms = {translation(0.0f, 0.0f, 0.0f)};

    InstanceGroup ambient;
    ambient.mesh = "rock";
    ambient.material = "rock_mat";
    ambient.count = 1;
    ambient.probeUsage = hbg::ecs_lighting::ProbeUsage::Ambient;
    std::string error;
    REQUIRE(importInstanceGroup(world, assets, ambient, blob, &error));
    CHECK(world.registry().storage<AmbientProbeTag>().size() == 1);

    ecs::World customWorld;
    InstanceGroup custom = ambient;
    custom.probeUsage = hbg::ecs_lighting::ProbeUsage::Custom;
    custom.hasCustomSH = true;
    custom.customSH = hbg::ecs_lighting::makeConstantSH(Vec3(0.3f, 0.5f, 0.7f));
    REQUIRE(importInstanceGroup(customWorld, assets, custom, blob, &error));
    CHECK(customWorld.registry().storage<CustomProbeTag>().size() == 1);
    auto shView = customWorld.registry()
                      .view<CustomProbeTag,
                            BuiltinMaterialPropertyUnity_SHCoefficients>();
    REQUIRE(std::distance(shView.begin(), shView.end()) == 1);
    const entt::entity entity = *shView.begin();
    const auto& sh = shView.get<BuiltinMaterialPropertyUnity_SHCoefficients>(entity).value;
    CHECK(sh.sh[0].w == doctest::Approx(0.3f));
    CHECK(sh.sh[1].w == doctest::Approx(0.5f));
    CHECK(sh.sh[2].w == doctest::Approx(0.7f));
}

TEST_CASE("importInstanceGroup interpolates blend probe SH per entity") {
    ecs::World world;
    AssetRegistry assets;
    assets.addMesh("rock", makeMesh());
    assets.addMaterial("rock_mat", asset::Material{});

    hbg::ecs_lighting::ProbeSet probes;
    probes.probes = {
        hbg::ecs_lighting::ProbeSample{
            Vec3(0.0f, 0.0f, 0.0f),
            hbg::ecs_lighting::makeConstantSH(Vec3(1.0f, 0.0f, 0.0f))},
        hbg::ecs_lighting::ProbeSample{
            Vec3(1.0f, 0.0f, 0.0f),
            hbg::ecs_lighting::makeConstantSH(Vec3(0.0f, 1.0f, 0.0f))},
        hbg::ecs_lighting::ProbeSample{
            Vec3(0.0f, 1.0f, 0.0f),
            hbg::ecs_lighting::makeConstantSH(Vec3(0.0f, 0.0f, 1.0f))},
        hbg::ecs_lighting::ProbeSample{
            Vec3(0.0f, 0.0f, 1.0f),
            hbg::ecs_lighting::makeConstantSH(Vec3(1.0f, 1.0f, 1.0f))},
    };
    probes.tetrahedra = {{{0, 1, 2, 3}}};
    std::string error;
    REQUIRE(hbg::ecs_lighting::validateProbeSet(probes, &error));

    InstanceGroup group;
    group.mesh = "rock";
    group.material = "rock_mat";
    group.count = 4;
    group.probeUsage = hbg::ecs_lighting::ProbeUsage::Blend;
    InstanceBlob blob;
    blob.count = 4;
    blob.transforms = {translation(0.0f, 0.0f, 0.0f),
                       translation(1.0f, 0.0f, 0.0f),
                       translation(0.0f, 1.0f, 0.0f),
                       translation(0.0f, 0.0f, 1.0f)};

    REQUIRE(importInstanceGroup(world, assets, group, blob, &error, &probes));
    REQUIRE(world.registry().storage<BlendProbeTag>().size() == 4);
    std::array<bool, 4> seen{};
    auto view = world.registry()
                    .view<LocalToWorld, BuiltinMaterialPropertyUnity_SHCoefficients>();
    view.each([&seen, &world](const entt::entity entity, const LocalToWorld& transform,
                              const BuiltinMaterialPropertyUnity_SHCoefficients& sh) {
        CHECK(world.registry().all_of<BlendProbeTag>(entity));
        if (transform.value.values[12] == 0.0f &&
            transform.value.values[13] == 0.0f &&
            transform.value.values[14] == 0.0f) {
            seen[0] = sh.value.sh[0].w == doctest::Approx(1.0f);
        } else if (transform.value.values[12] == 1.0f) {
            seen[1] = sh.value.sh[1].w == doctest::Approx(1.0f);
        } else if (transform.value.values[13] == 1.0f) {
            seen[2] = sh.value.sh[2].w == doctest::Approx(1.0f);
        } else if (transform.value.values[14] == 1.0f) {
            seen[3] = sh.value.sh[0].w == doctest::Approx(1.0f) &&
                      sh.value.sh[1].w == doctest::Approx(1.0f) &&
                      sh.value.sh[2].w == doctest::Approx(1.0f);
        }
    });
    CHECK(seen[0]);
    CHECK(seen[1]);
    CHECK(seen[2]);
    CHECK(seen[3]);
}

TEST_CASE("importInstanceGroup samples light probe proxy volumes") {
    ecs::World world;
    AssetRegistry assets;
    assets.addMesh("rock", makeMesh());
    assets.addMaterial("rock_mat", asset::Material{});

    std::vector<hbg::ecs_lighting::LightProbeVolume> volumes(1);
    volumes[0].name = "room";
    volumes[0].min = Vec3(0.0f, 0.0f, 0.0f);
    volumes[0].max = Vec3(1.0f, 1.0f, 1.0f);
    volumes[0].resolution = {2, 2, 2};
    for (std::uint32_t z = 0; z < 2; ++z) {
        for (std::uint32_t y = 0; y < 2; ++y) {
            for (std::uint32_t x = 0; x < 2; ++x) {
                volumes[0].sh.push_back(hbg::ecs_lighting::makeConstantSH(
                    Vec3(static_cast<float>(x), static_cast<float>(y),
                         static_cast<float>(z))));
            }
        }
    }

    InstanceGroup group;
    group.mesh = "rock";
    group.material = "rock_mat";
    group.count = 2;
    group.probeUsage = hbg::ecs_lighting::ProbeUsage::ProxyVolume;
    group.probeVolume = "room";
    InstanceBlob blob;
    blob.count = 2;
    blob.transforms = {translation(0.0f, 0.0f, 0.0f),
                       translation(1.0f, 0.0f, 0.0f)};

    std::string error;
    REQUIRE(importInstanceGroup(world, assets, group, blob, &error, nullptr, nullptr,
                                &volumes));
    CHECK(error.empty());
    CHECK(world.registry().storage<ProxyVolumeProbeTag>().size() == 2);
    auto view = world.registry()
                    .view<ProxyVolumeProbeTag, LocalToWorld,
                          BuiltinMaterialPropertyUnity_SHCoefficients>();
    REQUIRE(std::distance(view.begin(), view.end()) == 2);
    bool red = false;
    bool green = false;
    view.each([&red, &green](const ProxyVolumeProbeTag& tag, const LocalToWorld& transform,
                             const BuiltinMaterialPropertyUnity_SHCoefficients& sh) {
        CHECK(tag.volumeIndex == 0);
        if (transform.value.values[12] == 0.0f) {
            red = sh.value.sh[0].w == doctest::Approx(0.0f) &&
                  sh.value.sh[1].w == doctest::Approx(0.0f);
        } else {
            green = sh.value.sh[0].w == doctest::Approx(1.0f);
        }
    });
    CHECK(red);
    CHECK(green);

    ecs::World missingWorld;
    group.probeVolume = "missing";
    error.clear();
    CHECK_FALSE(importInstanceGroup(missingWorld, assets, group, blob, &error, nullptr,
                                    nullptr, &volumes));
    CHECK(error.find("unknown probe volume") != std::string::npos);
}

TEST_CASE("importEcsSidecar passes probe volumes to instance groups") {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ecs_graphics_probe_volume_import_test";
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);
    std::filesystem::create_directories(directory, ec);
    REQUIRE_FALSE(ec);

    const std::filesystem::path sidecarPath = directory / "scene.ecs.json";
    writeInstanceBlob(directory / "rocks.ecsinst",
                      {translationRecord(0.0f, 0.0f, 0.0f)});
    std::ofstream sidecarFile(sidecarPath, std::ios::binary);
    sidecarFile << R"({
        "ecs": {
            "probeVolumes": [{
                "name": "room",
                "min": [-1, -1, -1],
                "max": [1, 1, 1],
                "resolution": [1, 1, 1],
                "sh": [[[0, 0, 0, 0.25], [0, 0, 0, 0.5], [0, 0, 0, 0.75], [0, 0, 0, 0],
                         [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 1]]]
            }],
            "instanceGroups": [{
                "name": "rocks", "mesh": "rock", "material": "rock_mat",
                "count": 1, "transforms": "rocks.ecsinst",
                "probe": { "mode": "proxyVolume", "volume": "room" }
            }]
        }
    })";
    sidecarFile.close();

    ecs::World world;
    AssetRegistry assets;
    assets.addMesh("rock", makeMesh());
    assets.addMaterial("rock_mat", asset::Material{});
    EcsSidecarImportStats stats;
    std::string error;
    REQUIRE(importEcsSidecar(world, assets, sidecarPath, nullptr, &stats, &error));
    CHECK(error.empty());
    CHECK(world.size() == 1);
    CHECK(stats.probeVolumes == 1);
    CHECK(stats.probeVolumeProbes == 1);
    CHECK(world.registry().storage<ProxyVolumeProbeTag>().size() == 1);
    auto view = world.registry().view<ProxyVolumeProbeTag,
                                      BuiltinMaterialPropertyUnity_SHCoefficients>();
    REQUIRE(view.size_hint() == 1);
    const auto& sh = view.get<BuiltinMaterialPropertyUnity_SHCoefficients>(*view.begin()).value;
    CHECK(sh.sh[0].w == doctest::Approx(0.25f));
    CHECK(sh.sh[1].w == doctest::Approx(0.5f));
    CHECK(sh.sh[2].w == doctest::Approx(0.75f));
}

TEST_CASE("importEcsSidecar imports LOD groups with per-level entities") {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ecs_graphics_lod_import_test";
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);
    std::filesystem::create_directories(directory, ec);
    REQUIRE_FALSE(ec);

    const std::filesystem::path sidecarPath = directory / "scene.ecs.json";
    writeInstanceBlob(directory / "rocks.ecsinst",
                      {translationRecord(0.0f, 0.0f, 0.0f)});
    std::ofstream sidecarFile(sidecarPath, std::ios::binary);
    sidecarFile << R"({
        "ecs": {
            "lodGroups": [{
                "name": "rock_lod",
                "size": 2.0,
                "levels": [
                    { "mesh": "rock", "screenRelativeHeight": 0.5 },
                    { "mesh": "rock_low", "material": "rock_low_mat",
                      "screenRelativeHeight": 0.25 }
                ]
            }],
            "instanceGroups": [{
                "name": "rocks", "mesh": "rock", "material": "rock_mat",
                "count": 1, "transforms": "rocks.ecsinst", "lodGroup": "rock_lod"
            }]
        }
    })";
    sidecarFile.close();

    ecs::World world;
    AssetRegistry assets;
    assets.addMesh("rock", makeMesh());
    asset::Mesh low = makeMesh();
    low.name = "rock_low";
    assets.addMesh("rock_low", std::move(low));
    assets.addMaterial("rock_mat", asset::Material{});
    assets.addMaterial("rock_low_mat", asset::Material{});

    EcsSidecarImportStats stats;
    std::string error;
    REQUIRE(importEcsSidecar(world, assets, sidecarPath, nullptr, &stats, &error));
    CHECK(error.empty());
    CHECK(world.size() == 3);
    CHECK(stats.instanceGroups == 1);
    CHECK(stats.entities == 2);
    CHECK(stats.lodGroups == 1);

    const auto lodGroups = world.registry().view<MeshLODGroupComponent>();
    REQUIRE(lodGroups.size() == 1);
    const MeshLODGroupComponent& group = world.registry().get<MeshLODGroupComponent>(
        *lodGroups.begin());
    CHECK(group.lodDistances0.x == doctest::Approx(4.0f));
    CHECK(group.lodDistances0.y == doctest::Approx(8.0f));

    std::size_t high = 0;
    std::size_t lowCount = 0;
    for (const entt::entity entity : world.registry().view<MeshLODComponent>()) {
        const MeshLODComponent& lod = world.registry().get<MeshLODComponent>(entity);
        if (lod.lodMask == 1) {
            ++high;
            CHECK(world.registry().get<MaterialMeshInfo>(entity).materialArrayIndex() == 0);
        } else {
            ++lowCount;
            CHECK(lod.lodMask == 2);
            CHECK(world.registry().get<MaterialMeshInfo>(entity).materialArrayIndex() == 1);
        }
    }
    CHECK(high == 1);
    CHECK(lowCount == 1);
}

TEST_CASE("importEcsSidecar loads relative lightmaps blobs and probes") {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ecs_graphics_sidecar_import_test";
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);
    std::filesystem::create_directories(directory, ec);
    REQUIRE_FALSE(ec);

    const std::filesystem::path sidecarPath = directory / "scene.ecs.json";
    const std::filesystem::path transformsPath = directory / "rocks.ecsinst";
    const std::filesystem::path lightmapPath = directory / "lm0.tga";
    const std::filesystem::path lightmapDirectionPath = directory / "lm0_dir.tga";
    const std::filesystem::path lightmapShadowMaskPath = directory / "lm0_mask.tga";
    writeInstanceBlob(transformsPath,
                      {translationRecord(0.0f, 0.0f, 0.0f),
                       translationRecord(1.0f, 0.0f, 0.0f)});
    writeTga(lightmapPath, 32, 64, 128, 255);
    writeTga(lightmapDirectionPath, 255, 128, 64, 153);
    writeTga(lightmapShadowMaskPath, 200, 180, 160, 255);

    std::ofstream sidecarFile(sidecarPath, std::ios::binary);
    sidecarFile << R"({
        "ecs": {
            "probes": {
                "positions": [[0, 0, 0], [1, 0, 0]],
                "sh": [
                    [[0, 0, 0, 1], [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 0],
                     [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 1]],
                    [[0, 0, 0, 0], [0, 0, 0, 1], [0, 0, 0, 0], [0, 0, 0, 0],
                     [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 1]]
                ]
            },
            "lightmaps": [{ "name": "lm0", "file": "lm0.tga",
                            "direction": "lm0_dir.tga",
                            "shadowMask": "lm0_mask.tga" }],
            "instanceGroups": [{
                "name": "rocks",
                "mesh": "rock",
                "material": "rock_mat",
                "count": 2,
                "transforms": "rocks.ecsinst",
                "static": true,
                "lightmap": { "index": 0, "st": [1, 1, 0, 0] },
                "probe": "blend"
            }]
        }
    })";
    sidecarFile.close();

    ecs::World world;
    AssetRegistry assets;
    assets.addMesh("rock", makeMesh());
    assets.addMaterial("rock_mat", asset::Material{});

    asset::LightmapSet lightmaps;
    EcsSidecarImportStats stats;
    std::string error;
    REQUIRE(importEcsSidecar(world, assets, sidecarPath, &lightmaps, &stats, &error));
    CHECK(error.empty());
    CHECK(world.size() == 2);
    CHECK(stats.instanceGroups == 1);
    CHECK(stats.entities == 2);
    CHECK(stats.lightmapLayers == 1);
    CHECK(stats.lightmapDirectionLayers == 1);
    CHECK(stats.lightmapShadowMaskLayers == 1);
    CHECK(stats.probes == 2);
    REQUIRE(lightmaps.layerCount() == 1);
    CHECK(lightmaps.layerStride() == 3);
    CHECK(lightmaps.colors[0].name == "lm0");
    CHECK(lightmaps.colors[0].width == 1);
    CHECK(lightmaps.colors[0].height == 1);
    REQUIRE(lightmaps.directions.size() == 1);
    CHECK(lightmaps.directions[0].name == "lm0.direction");
    REQUIRE(lightmaps.shadowMasks.size() == 1);
    CHECK(lightmaps.shadowMasks[0].name == "lm0.shadowMask");

    CHECK(world.registry().storage<BlendProbeTag>().size() == 2);
    auto view = world.registry().view<LocalToWorld,
                                      BuiltinMaterialPropertyUnity_LightmapST,
                                      BuiltinMaterialPropertyUnity_LightmapIndex,
                                      BuiltinMaterialPropertyUnity_SHCoefficients>();
    REQUIRE(view.size_hint() == 2);
    bool red = false;
    bool green = false;
    view.each([&red, &green](const LocalToWorld& transform,
                             const BuiltinMaterialPropertyUnity_LightmapST& st,
                             const BuiltinMaterialPropertyUnity_LightmapIndex& index,
                             const BuiltinMaterialPropertyUnity_SHCoefficients& sh) {
        CHECK(st.value == Vec4(1.0f, 1.0f, 0.0f, 0.0f));
        CHECK(index.value.x == doctest::Approx(0.0f));
        if (transform.value.values[12] == 0.0f) {
            red = sh.value.sh[0].w == doctest::Approx(1.0f);
        } else {
            green = sh.value.sh[1].w == doctest::Approx(1.0f);
        }
    });
    CHECK(red);
    CHECK(green);
}
