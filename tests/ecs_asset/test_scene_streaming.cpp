#include "ecs_asset/scene_streaming.h"

#include "ecs_asset/ecs_render_scene.h"
#include "ecs_asset/scene_importer.h"
#include "ecs_render/batch_table.h"
#include "ecs_render/dirty_tracker.h"
#include "ecs_render/extraction.h"
#include "ecs_render/render_world.h"

#include <doctest/doctest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace hbg;
using namespace hbg::ecs;
using namespace hbg::ecs_asset;
using namespace hbg::ecs_render;

namespace {

Mat4 translation(const float x) {
    Mat4 matrix = Mat4::identity();
    matrix.values[12] = x;
    return matrix;
}

asset::Mesh makeCube() {
    asset::Mesh mesh;
    mesh.name = "cube";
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

const char* kTriangleGltf = R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "nodes": [ 0 ] } ],
  "nodes": [ { "mesh": 0 } ],
  "meshes": [ {
    "name": "Triangle",
    "primitives": [ { "attributes": { "POSITION": 0 } } ]
  } ],
  "accessors": [ {
    "bufferView": 0,
    "componentType": 5126,
    "count": 3,
    "type": "VEC3",
    "min": [ 0.0, 0.0, 0.0 ],
    "max": [ 1.0, 1.0, 0.0 ]
  } ],
  "bufferViews": [ { "buffer": 0, "byteOffset": 0, "byteLength": 36 } ],
  "buffers": [ {
    "byteLength": 36,
    "uri": "data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"
  } ]
})";

const char* kExternalTriangleGltf = R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "nodes": [ 0 ] } ],
  "nodes": [ { "mesh": 0 } ],
  "meshes": [ {
    "name": "Triangle",
    "primitives": [ { "attributes": { "POSITION": 0 } } ]
  } ],
  "accessors": [ {
    "bufferView": 0,
    "componentType": 5126,
    "count": 3,
    "type": "VEC3",
    "min": [ 0.0, 0.0, 0.0 ],
    "max": [ 1.0, 1.0, 0.0 ]
  } ],
  "bufferViews": [ { "buffer": 0, "byteOffset": 0, "byteLength": 36 } ],
  "buffers": [ { "byteLength": 36, "uri": "triangle.bin" } ]
})";

void writeTriangleBin(const std::filesystem::path& path) {
    const std::array<float, 9> positions = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(positions.data()),
               static_cast<std::streamsize>(positions.size() * sizeof(float)));
}

void writeInstanceBlob(const std::filesystem::path& path, const std::uint32_t count) {
    constexpr std::uint32_t magic = 0x49534345u;
    constexpr std::uint32_t version = 1u;
    constexpr std::uint32_t stride = 64u;
    constexpr std::uint32_t flags = 0u;
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    file.write(reinterpret_cast<const char*>(&version), sizeof(version));
    file.write(reinterpret_cast<const char*>(&count), sizeof(count));
    file.write(reinterpret_cast<const char*>(&stride), sizeof(stride));
    file.write(reinterpret_cast<const char*>(&flags), sizeof(flags));
    for (std::uint32_t index = 0; index < count; ++index) {
        const Mat4 matrix = translation(static_cast<float>(index) * 0.1f);
        file.write(reinterpret_cast<const char*>(matrix.values.data()), sizeof(float) * 16);
    }
}

void writeText(const std::filesystem::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary);
    file << text;
}

void writeTga(const std::filesystem::path& path, const std::uint8_t r, const std::uint8_t g,
              const std::uint8_t b, const std::uint8_t a) {
    std::array<std::uint8_t, 18> header{};
    header[2] = 2;
    header[12] = 1;
    header[14] = 1;
    header[16] = 32;
    header[17] = 0x28;

    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char*>(header.data()),
               static_cast<std::streamsize>(header.size()));
    const std::array<std::uint8_t, 4> pixel{b, g, r, a};
    file.write(reinterpret_cast<const char*>(pixel.data()),
               static_cast<std::streamsize>(pixel.size()));
}

asset::ImageAsset makeLightmapLayer(std::string name, const std::uint32_t width = 4,
                                    const std::uint32_t height = 4,
                                    const std::uint8_t seed = 0) {
    asset::ImageAsset image;
    image.name = std::move(name);
    image.width = width;
    image.height = height;
    image.format = gfx::TextureFormat::RGBA32F;
    image.pixels.resize(static_cast<std::size_t>(width) * height * sizeof(float) * 4u);
    if (!image.pixels.empty()) {
        image.pixels[0] = seed;
    }
    return image;
}

SceneChunk makeChunk(const std::string& name, const AssetRegistry& assets,
                     const std::uint32_t count) {
    SceneChunk chunk;
    chunk.name = name;
    InstanceGroup group;
    group.name = name;
    group.mesh = assets.meshName(MeshHandle{0});
    group.material = assets.materialName(MaterialHandle{0});
    group.count = count;
    group.isStatic = true;
    chunk.instanceGroups.push_back(std::move(group));
    InstanceBlob blob;
    blob.count = count;
    blob.transforms.reserve(count);
    for (std::uint32_t index = 0; index < count; ++index) {
        blob.transforms.push_back(translation(static_cast<float>(index) * 0.1f));
    }
    chunk.instanceBlobs.push_back(std::move(blob));
    return chunk;
}

bool waitForSettled(SceneStreamer& streamer, const std::string& name, std::string* error) {
    for (int attempt = 0; attempt < 2000; ++attempt) {
        streamer.poll(error);
        if (streamer.state(name) != SceneChunkState::Loading) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

std::filesystem::path testDirectory() {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ecs_graphics_streaming_test";
    std::error_code error;
    std::filesystem::remove_all(directory, error);
    std::filesystem::create_directories(directory, error);
    return directory;
}

} // namespace

TEST_CASE("loadSceneChunkManifest resolves entries and rejects duplicate names") {
    const std::filesystem::path directory = testDirectory();
    const std::filesystem::path manifest = directory / "scene.streaming.json";
    writeText(manifest, R"({
        "chunks": [
            { "name": "alpha", "sidecar": "alpha.ecs.json" },
            { "name": "beta", "sidecar": "beta.ecs.json" }
        ]
    })");

    std::vector<SceneChunkDesc> chunks;
    std::string error;
    REQUIRE(loadSceneChunkManifest(manifest, chunks, &error));
    CHECK(error.empty());
    REQUIRE(chunks.size() == 2);
    CHECK(chunks[0].name == "alpha");
    CHECK(chunks[0].sidecar == directory / "alpha.ecs.json");
    CHECK(chunks[1].name == "beta");

    writeText(manifest, R"({
        "chunks": [
            { "name": "alpha", "sidecar": "alpha.ecs.json" },
            { "name": "alpha", "sidecar": "beta.ecs.json" }
        ]
    })");
    CHECK_FALSE(loadSceneChunkManifest(manifest, chunks, &error));
    CHECK(error.find("duplicate") != std::string::npos);
}


TEST_CASE("SceneStreamer leases and releases chunk asset references") {
    World world;
    AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    const TextureHandle image = assets.addImage("albedo", asset::ImageAsset{});
    asset::Material material;
    material.name = "textured";
    material.baseColorTexture.imageIndex = static_cast<int>(image.value);
    assets.addMaterial("textured", material);

    CHECK(assets.meshRefCount(MeshHandle{0}) == 1);
    CHECK(assets.materialRefCount(MaterialHandle{0}) == 1);
    CHECK(assets.imageRefCount(image) == 1);

    SceneStreamer streamer(world, assets);
    REQUIRE(streamer.load(makeChunk("alpha", assets, 8)));
    CHECK(assets.meshRefCount(MeshHandle{0}) == 2);
    CHECK(assets.materialRefCount(MaterialHandle{0}) == 2);
    CHECK(assets.imageRefCount(image) == 2);
    CHECK(streamer.stats().assetLeases == 3);

    REQUIRE(streamer.load(makeChunk("alpha", assets, 8)));
    CHECK(streamer.refCount("alpha") == 2);
    CHECK(assets.meshRefCount(MeshHandle{0}) == 2);
    CHECK(assets.materialRefCount(MaterialHandle{0}) == 2);
    CHECK(assets.imageRefCount(image) == 2);

    REQUIRE(streamer.release("alpha"));
    CHECK(assets.meshRefCount(MeshHandle{0}) == 2);
    CHECK(assets.materialRefCount(MaterialHandle{0}) == 2);
    CHECK(assets.imageRefCount(image) == 2);

    REQUIRE(streamer.release("alpha"));
    CHECK(assets.meshRefCount(MeshHandle{0}) == 1);
    CHECK(assets.materialRefCount(MaterialHandle{0}) == 1);
    CHECK(assets.imageRefCount(image) == 1);
    CHECK(streamer.stats().assetLeases == 0);
    CHECK(world.size() == 0);
}

TEST_CASE("SceneStreamer imports chunk LOD groups with per-instance ranges") {
    World world;
    AssetRegistry assets;
    asset::Mesh high = makeCube();
    high.name = "lod_high";
    asset::Mesh low = makeCube();
    low.name = "lod_low";
    const std::string highName = high.name;
    const std::string lowName = low.name;
    assets.addMesh(highName, std::move(high));
    assets.addMesh(lowName, std::move(low));
    asset::Material material;
    material.name = "lod_material";
    assets.addMaterial("lod_material", material);
    asset::Material lowMaterial;
    lowMaterial.name = "lod_low_material";
    assets.addMaterial("lod_low_material", lowMaterial);

    SceneChunk chunk;
    chunk.name = "lod";
    LODGroup lodGroup;
    lodGroup.name = "rock_lod";
    lodGroup.size = 2.0f;
    lodGroup.referencePoint = Vec3(1.0f, 0.0f, 0.0f);
    LODLevel highLevel;
    highLevel.mesh = "lod_high";
    highLevel.screenRelativeHeight = 0.5f;
    LODLevel lowLevel;
    lowLevel.mesh = "lod_low";
    lowLevel.material = "lod_low_material";
    lowLevel.screenRelativeHeight = 0.25f;
    lodGroup.levels.push_back(highLevel);
    lodGroup.levels.push_back(lowLevel);
    chunk.lodGroups.push_back(lodGroup);

    InstanceGroup group;
    group.name = "lod";
    group.mesh = "lod_high";
    group.material = "lod_material";
    group.count = 4;
    group.lodGroup = "rock_lod";
    chunk.instanceGroups.push_back(group);
    InstanceBlob blob;
    blob.count = group.count;
    for (std::uint32_t index = 0; index < group.count; ++index) {
        blob.transforms.push_back(translation(static_cast<float>(index)));
    }
    chunk.instanceBlobs.push_back(std::move(blob));

    SceneStreamer streamer(world, assets);
    std::string error;
    const bool loaded = streamer.load(std::move(chunk), &error);
    INFO(error);
    REQUIRE(loaded);
    CHECK(streamer.entityCount("lod") == 8);
    CHECK(streamer.stats().entities == 8);
    CHECK(streamer.stats().lodGroups == 1);
    CHECK(streamer.stats().assetLeases == 4);
    CHECK(world.size() == 9);
    CHECK(assets.meshRefCount(MeshHandle{0}) == 2);
    CHECK(assets.meshRefCount(MeshHandle{1}) == 2);
    CHECK(assets.materialRefCount(MaterialHandle{0}) == 2);
    CHECK(assets.materialRefCount(MaterialHandle{1}) == 2);

    const auto lodGroupEntities = world.registry().view<MeshLODGroupComponent>();
    REQUIRE(lodGroupEntities.size() == 1);
    const entt::entity lodGroupEntity = *lodGroupEntities.begin();
    const MeshLODGroupComponent& lodGroupComponent =
        world.registry().get<MeshLODGroupComponent>(lodGroupEntity);
    CHECK(lodGroupComponent.lodDistances0.x == doctest::Approx(4.0f));
    CHECK(lodGroupComponent.lodDistances0.y == doctest::Approx(8.0f));
    CHECK(lodGroupComponent.localReferencePoint.x == doctest::Approx(1.0f));

    std::size_t highCount = 0;
    std::size_t lowCount = 0;
    for (const entt::entity entity : world.registry().view<MeshLODComponent>()) {
        const MeshLODComponent& lod = world.registry().get<MeshLODComponent>(entity);
        CHECK(lod.group == lodGroupEntity);
        const LODRange& range = world.registry().get<LODRange>(entity);
        if (lod.lodMask == 1) {
            ++highCount;
            CHECK(range.minDist == doctest::Approx(0.0f));
            CHECK(range.maxDist == doctest::Approx(4.0f));
            CHECK(world.registry().get<MaterialMeshInfo>(entity).materialArrayIndex() == 0);
        } else {
            ++lowCount;
            CHECK(lod.lodMask == 2);
            CHECK(range.minDist == doctest::Approx(4.0f));
            CHECK(range.maxDist == doctest::Approx(8.0f));
            CHECK(world.registry().get<MaterialMeshInfo>(entity).materialArrayIndex() == 1);
        }
    }
    CHECK(highCount == 4);
    CHECK(lowCount == 4);

    RenderWorld renderWorld;
    renderWorld.reserve(8);
    extractAll(world.registry(), renderWorld);
    CHECK(renderWorld.liveCount() == 8);
    for (const std::uint16_t mask : renderWorld.lodMasks()) {
        CHECK(mask != 0);
    }

    REQUIRE(streamer.release("lod", &error));
    CHECK(world.size() == 0);
    CHECK(streamer.stats().entities == 0);
    CHECK(streamer.stats().lodGroups == 0);
    CHECK(assets.meshRefCount(MeshHandle{0}) == 1);
    CHECK(assets.meshRefCount(MeshHandle{1}) == 1);
    CHECK(assets.materialRefCount(MaterialHandle{0}) == 1);
    CHECK(assets.materialRefCount(MaterialHandle{1}) == 1);
}

TEST_CASE("SceneStreamer rejects missing chunk textures without changing references") {
    World world;
    AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    asset::Material material;
    material.name = "broken";
    material.baseColorTexture.imageIndex = 42;
    assets.addMaterial("broken", material);

    SceneStreamer streamer(world, assets);
    std::string error;
    CHECK_FALSE(streamer.load(makeChunk("bad", assets, 4), &error));
    CHECK(error.find("unknown image") != std::string::npos);
    CHECK(streamer.state("bad") == SceneChunkState::Failed);
    CHECK(streamer.entityCount("bad") == 0);
    CHECK(world.size() == 0);
    CHECK(assets.meshRefCount(MeshHandle{0}) == 1);
    CHECK(assets.materialRefCount(MaterialHandle{0}) == 1);
    CHECK(streamer.stats().assetLeases == 0);
}

TEST_CASE("SceneStreamer destructor releases chunk asset references") {
    World world;
    AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    assets.addMaterial("default", asset::Material{});
    {
        SceneStreamer streamer(world, assets);
        REQUIRE(streamer.load(makeChunk("alpha", assets, 4)));
        CHECK(assets.meshRefCount(MeshHandle{0}) == 2);
        CHECK(assets.materialRefCount(MaterialHandle{0}) == 2);
    }
    CHECK(assets.meshRefCount(MeshHandle{0}) == 1);
    CHECK(assets.materialRefCount(MaterialHandle{0}) == 1);
}

TEST_CASE("SceneStreamer loads chunk-owned glTF asset packs and caches their slots") {
    const std::filesystem::path directory = testDirectory();
    writeText(directory / "triangle.gltf", kTriangleGltf);
    writeInstanceBlob(directory / "pack.ecsinst", 4);
    writeText(directory / "pack.ecs.json", R"({
        "ecs": {
            "assetPacks": [{ "name": "rocks", "gltf": "triangle.gltf" }],
            "instanceGroups": [{
                "name": "pack",
                "mesh": "Triangle",
                "material": "Default",
                "count": 4,
                "transforms": "pack.ecsinst",
                "static": true
            }]
        }
    })");

    World world;
    AssetRegistry assets;
    SceneStreamer streamer(world, assets);
    SceneChunk chunk;
    std::string error;
    REQUIRE(loadSceneChunkFile(SceneChunkDesc{"pack", directory / "pack.ecs.json"}, chunk,
                               &error));
    REQUIRE(chunk.assetPacks.size() == 1);
    REQUIRE(chunk.assetPacks[0].scene.meshes.size() == 1);
    CHECK(chunk.assetPacks[0].scene.meshes[0].name == "Triangle");
    REQUIRE(streamer.load(std::move(chunk), &error));
    CHECK_FALSE(streamer.evictAssetPack("pack", &error));
    CHECK(error.find("while chunk is loaded") != std::string::npos);

    CHECK(assets.meshCount() == 1);
    CHECK(assets.materialCount() == 1);
    CHECK(streamer.stats().packAssets == 2);
    CHECK(streamer.stats().cachedAssetPacks == 1);
    CHECK(assets.meshRefCount(MeshHandle{0}) == 2);
    CHECK(assets.materialRefCount(MaterialHandle{0}) == 2);
    CHECK(world.size() == 4);
    for (const entt::entity entity : world.registry().view<MaterialMeshInfo>()) {
        const MaterialMeshInfo& info = world.registry().get<MaterialMeshInfo>(entity);
        CHECK(info.meshArrayIndex() == 0);
        CHECK(info.materialArrayIndex() == 0);
    }

    RenderWorld renderWorld;
    renderWorld.reserve(4);
    extractAll(world.registry(), renderWorld);
    EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets, nullptr, &error));
    REQUIRE(bridge.sync(assets, renderWorld, &error));
    CHECK(bridge.scene().materials.size() == 1);
    CHECK(bridge.scene().meshes.size() == 1);
    CHECK(bridge.scene().objects.size() == 4);
    const std::uint32_t packView = bridge.findMeshView(0, 0, 0);
    REQUIRE(packView != UINT32_MAX);
    const std::uint64_t packViewId = bridge.scene().meshIds[packView];
    const std::uint64_t packMaterialId = bridge.scene().materialIds[0];
    CHECK(packMaterialId == assets.materialAssetId(MaterialHandle{0}));
    const std::uint64_t populatedRevision = bridge.scene().assetRevision;

    REQUIRE(streamer.release("pack", &error));
    CHECK(world.size() == 0);
    CHECK(assets.meshRefCount(MeshHandle{0}) == 0);
    CHECK(assets.materialRefCount(MaterialHandle{0}) == 0);
    CHECK(streamer.stats().cachedAssetPacks == 1);

    RenderWorld drainedWorld;
    REQUIRE(bridge.sync(assets, drainedWorld, &error));
    CHECK(bridge.scene().materials.empty());
    CHECK(bridge.scene().meshes.empty());
    CHECK(bridge.scene().objects.empty());
    CHECK(bridge.scene().assetRevision > populatedRevision);

    SceneChunk reloaded;
    REQUIRE(loadSceneChunkFile(SceneChunkDesc{"pack", directory / "pack.ecs.json"}, reloaded,
                               &error));
    REQUIRE(streamer.load(std::move(reloaded), &error));
    CHECK(assets.meshCount() == 1);
    CHECK(assets.materialCount() == 1);
    CHECK(assets.meshRefCount(MeshHandle{0}) == 2);
    CHECK(world.size() == 4);
    RenderWorld reloadedWorld;
    reloadedWorld.reserve(4);
    extractAll(world.registry(), reloadedWorld);
    REQUIRE(bridge.sync(assets, reloadedWorld, &error));
    CHECK(bridge.scene().materials.size() == 1);
    CHECK(bridge.scene().meshes.size() == 1);
    CHECK(bridge.scene().objects.size() == 4);
    const std::uint32_t reloadedView = bridge.findMeshView(0, 0, 0);
    REQUIRE(reloadedView != UINT32_MAX);
    CHECK(bridge.scene().meshIds[reloadedView] == packViewId);
    CHECK(bridge.scene().materialIds[0] == packMaterialId);
    REQUIRE(streamer.release("pack", &error));

    REQUIRE(streamer.evictAssetPack("pack", &error));
    CHECK(streamer.stats().cachedAssetPacks == 0);
    CHECK(assets.meshRefCount(MeshHandle{0}) == 0);
    CHECK(assets.materialRefCount(MaterialHandle{0}) == 0);
    CHECK(assets.imageRefCount(TextureHandle{0}) == 0);
    CHECK_FALSE(assets.isMeshRegistered(MeshHandle{0}));
    CHECK_FALSE(assets.isMaterialRegistered(MaterialHandle{0}));
    CHECK_FALSE(assets.isImageRegistered(TextureHandle{0}));
    CHECK(assets.meshCount() == 1);
    CHECK(assets.materialCount() == 1);
    CHECK(assets.imageCount() == 0);
    CHECK(assets.stats().meshes == 0);
    CHECK(assets.stats().materials == 0);
    CHECK(assets.stats().images == 0);
    CHECK(assets.meshAssetId(MeshHandle{0}) == 0);
    CHECK(assets.materialAssetId(MaterialHandle{0}) == 0);
    CHECK(assets.imageAssetId(TextureHandle{0}) == 0);

    RenderWorld emptyRenderWorld;
    REQUIRE(bridge.sync(assets, emptyRenderWorld, &error));
    CHECK(bridge.scene().images.empty());
    CHECK(bridge.scene().materials.empty());
    CHECK(bridge.scene().meshes.empty());
    CHECK(bridge.scene().assetRevision > 1);
}

TEST_CASE("SceneStreamer invalidates cached pack assets when the source changes") {
    const std::filesystem::path directory = testDirectory();
    writeText(directory / "triangle.gltf", kTriangleGltf);
    writeText(directory / "triangle2.gltf", std::string(kTriangleGltf) + "\n");
    writeInstanceBlob(directory / "pack.ecsinst", 1);
    writeText(directory / "first.ecs.json", R"({
        "ecs": {
            "assetPacks": [{ "name": "rocks", "gltf": "triangle.gltf" }],
            "instanceGroups": [{
                "name": "pack",
                "mesh": "Triangle",
                "material": "Default",
                "count": 1,
                "transforms": "pack.ecsinst"
            }]
        }
    })");
    writeText(directory / "second.ecs.json", R"({
        "ecs": {
            "assetPacks": [{ "name": "rocks", "gltf": "triangle2.gltf" }],
            "instanceGroups": [{
                "name": "pack",
                "mesh": "Triangle",
                "material": "Default",
                "count": 1,
                "transforms": "pack.ecsinst"
            }]
        }
    })");

    World world;
    AssetRegistry assets;
    SceneStreamer streamer(world, assets);
    std::string error;
    SceneChunk first;
    REQUIRE(loadSceneChunkFile(SceneChunkDesc{"pack", directory / "first.ecs.json"}, first,
                               &error));
    REQUIRE(streamer.load(std::move(first), &error));
    REQUIRE(streamer.release("pack", &error));
    CHECK(assets.meshCount() == 1);
    CHECK(assets.meshRefCount(MeshHandle{0}) == 0);
    CHECK(streamer.stats().cachedAssetPacks == 1);

    writeText(directory / "triangle.gltf", std::string(kTriangleGltf) + "\n");
    SceneChunk versioned;
    REQUIRE(loadSceneChunkFile(SceneChunkDesc{"pack", directory / "first.ecs.json"}, versioned,
                               &error));
    REQUIRE(streamer.load(std::move(versioned), &error));
    CHECK(assets.meshCount() == 2);
    CHECK(assets.materialCount() == 2);
    CHECK(assets.meshRefCount(MeshHandle{0}) == 0);
    CHECK(assets.meshRefCount(MeshHandle{1}) == 2);
    CHECK(assets.materialRefCount(MaterialHandle{0}) == 0);
    CHECK(assets.materialRefCount(MaterialHandle{1}) == 2);
    CHECK_FALSE(assets.isMeshRegistered(MeshHandle{0}));
    CHECK_FALSE(assets.isMaterialRegistered(MaterialHandle{0}));
    CHECK(assets.isMeshRegistered(MeshHandle{1}));
    CHECK(assets.meshAssetId(MeshHandle{0}) == 0);
    CHECK(assets.meshAssetId(MeshHandle{1}) != 0);
    CHECK(streamer.stats().cachedAssetPacks == 1);
    REQUIRE(streamer.release("pack", &error));

    SceneChunk second;
    REQUIRE(loadSceneChunkFile(SceneChunkDesc{"pack", directory / "second.ecs.json"}, second,
                               &error));
    REQUIRE(streamer.load(std::move(second), &error));
    CHECK(assets.meshCount() == 3);
    CHECK(assets.materialCount() == 3);
    CHECK(assets.meshRefCount(MeshHandle{1}) == 0);
    CHECK(assets.meshRefCount(MeshHandle{2}) == 2);
    CHECK(assets.materialRefCount(MaterialHandle{1}) == 0);
    CHECK(assets.materialRefCount(MaterialHandle{2}) == 2);
    CHECK_FALSE(assets.isMeshRegistered(MeshHandle{1}));
    CHECK(assets.isMeshRegistered(MeshHandle{2}));
    CHECK(streamer.stats().cachedAssetPacks == 1);
    CHECK(world.size() == 1);

    REQUIRE(streamer.release("pack", &error));
    REQUIRE(streamer.evictAssetPack("pack", &error));
    CHECK(streamer.stats().cachedAssetPacks == 0);
    CHECK(assets.meshRefCount(MeshHandle{2}) == 0);
    CHECK(assets.materialRefCount(MaterialHandle{2}) == 0);
    CHECK_FALSE(assets.isMeshRegistered(MeshHandle{2}));
    CHECK_FALSE(assets.isMaterialRegistered(MaterialHandle{2}));
    CHECK(assets.stats().meshes == 0);
    CHECK(assets.stats().materials == 0);
}

TEST_CASE("SceneStreamer invalidates cached pack assets when an external dependency changes") {
    const std::filesystem::path directory = testDirectory();
    writeText(directory / "external.gltf", kExternalTriangleGltf);
    writeTriangleBin(directory / "triangle.bin");
    writeInstanceBlob(directory / "pack.ecsinst", 1);
    writeText(directory / "pack.ecs.json", R"({
        "ecs": {
            "assetPacks": [{ "name": "rocks", "gltf": "external.gltf" }],
            "instanceGroups": [{
                "name": "pack",
                "mesh": "Triangle",
                "material": "Default",
                "count": 1,
                "transforms": "pack.ecsinst"
            }]
        }
    })");

    World world;
    AssetRegistry assets;
    SceneStreamer streamer(world, assets);
    std::string error;
    SceneChunk first;
    REQUIRE(loadSceneChunkFile(SceneChunkDesc{"pack", directory / "pack.ecs.json"}, first,
                               &error));
    REQUIRE(streamer.load(std::move(first), &error));
    REQUIRE(streamer.release("pack", &error));
    CHECK(assets.meshCount() == 1);
    CHECK(assets.meshRefCount(MeshHandle{0}) == 0);
    CHECK(streamer.stats().cachedAssetPacks == 1);

    {
        std::ofstream dependency(directory / "triangle.bin", std::ios::binary | std::ios::app);
        dependency.put('\0');
    }
    SceneChunk changed;
    REQUIRE(loadSceneChunkFile(SceneChunkDesc{"pack", directory / "pack.ecs.json"}, changed,
                               &error));
    REQUIRE(streamer.load(std::move(changed), &error));
    CHECK(assets.meshCount() == 2);
    CHECK(assets.meshRefCount(MeshHandle{0}) == 0);
    CHECK(assets.meshRefCount(MeshHandle{1}) == 2);
    CHECK(streamer.stats().cachedAssetPacks == 1);

    REQUIRE(streamer.release("pack", &error));
    REQUIRE(streamer.evictAssetPack("pack", &error));
    CHECK(assets.meshRefCount(MeshHandle{1}) == 0);
}

TEST_CASE("SceneStreamer destructor releases cached pack owners") {
    const std::filesystem::path directory = testDirectory();
    writeText(directory / "triangle.gltf", kTriangleGltf);
    writeInstanceBlob(directory / "pack.ecsinst", 1);
    writeText(directory / "pack.ecs.json", R"({
        "ecs": {
            "assetPacks": [{ "name": "rocks", "gltf": "triangle.gltf" }],
            "instanceGroups": [{
                "name": "pack",
                "mesh": "Triangle",
                "material": "Default",
                "count": 1,
                "transforms": "pack.ecsinst"
            }]
        }
    })");

    World world;
    AssetRegistry assets;
    {
        SceneStreamer streamer(world, assets);
        SceneChunk chunk;
        std::string error;
        REQUIRE(loadSceneChunkFile(SceneChunkDesc{"pack", directory / "pack.ecs.json"}, chunk,
                                   &error));
        REQUIRE(streamer.load(std::move(chunk), &error));
        CHECK(assets.meshRefCount(MeshHandle{0}) == 2);
        CHECK(assets.materialRefCount(MaterialHandle{0}) == 2);
    }
    CHECK(world.size() == 0);
    CHECK(assets.meshRefCount(MeshHandle{0}) == 0);
    CHECK(assets.materialRefCount(MaterialHandle{0}) == 0);
    CHECK_FALSE(assets.isMeshRegistered(MeshHandle{0}));
    CHECK_FALSE(assets.isMaterialRegistered(MaterialHandle{0}));
    CHECK_FALSE(assets.isImageRegistered(TextureHandle{0}));
    CHECK(assets.stats().meshes == 0);
    CHECK(assets.stats().materials == 0);
    CHECK(assets.stats().images == 0);
    CHECK(assets.meshAssetId(MeshHandle{0}) == 0);
}

TEST_CASE("SceneStreamer prefers chunk-owned assets over scene assets with the same name") {
    const std::filesystem::path directory = testDirectory();
    writeText(directory / "triangle.gltf", kTriangleGltf);
    writeInstanceBlob(directory / "pack.ecsinst", 1);
    writeText(directory / "pack.ecs.json", R"({
        "ecs": {
            "assetPacks": [{ "name": "rocks", "gltf": "triangle.gltf" }],
            "instanceGroups": [{
                "name": "pack",
                "mesh": "Triangle",
                "material": "Default",
                "count": 1,
                "transforms": "pack.ecsinst"
            }]
        }
    })");

    World world;
    AssetRegistry assets;
    assets.addMesh("Triangle", makeCube());
    assets.addMaterial("Default", asset::Material{});
    SceneStreamer streamer(world, assets);
    SceneChunk chunk;
    std::string error;
    REQUIRE(loadSceneChunkFile(SceneChunkDesc{"pack", directory / "pack.ecs.json"}, chunk,
                               &error));
    REQUIRE(streamer.load(std::move(chunk), &error));

    CHECK(assets.meshCount() == 2);
    CHECK(assets.materialCount() == 2);
    for (const entt::entity entity : world.registry().view<MaterialMeshInfo>()) {
        const MaterialMeshInfo& info = world.registry().get<MaterialMeshInfo>(entity);
        CHECK(info.meshArrayIndex() == 1);
        CHECK(info.materialArrayIndex() == 1);
    }
    REQUIRE(streamer.release("pack", &error));
}

TEST_CASE("SceneStreamer refcounts chunks and recycles render and batch slots") {
    World world;
    AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    assets.addMaterial("default", asset::Material{});

    RenderWorld renderWorld;
    renderWorld.reserve(32);
    DirtyTracker dirty;
    DirtyObserver observer(world.registry(), renderWorld, dirty);

    SceneStreamer streamer(world, assets);
    REQUIRE(streamer.load(makeChunk("alpha", assets, 32)));
    CHECK(streamer.state("alpha") == SceneChunkState::Loaded);
    CHECK(streamer.entityCount("alpha") == 32);
    CHECK(world.size() == 32);

    REQUIRE(streamer.load(makeChunk("alpha", assets, 32)));
    CHECK(streamer.refCount("alpha") == 2);
    CHECK(streamer.entityCount("alpha") == 32);

    REQUIRE(streamer.release("alpha"));
    CHECK(streamer.refCount("alpha") == 1);
    CHECK(streamer.entityCount("alpha") == 32);

    extractDirty(world.registry(), renderWorld, dirty);
    REQUIRE(renderWorld.liveCount() == 32);

    BatchTable table;
    const BatchKey key = [] {
        BatchKey value;
        value.meshId = 0;
        value.materialId = 0;
        value.submesh = 0;
        value.filterIndex = 0;
        value.lodIndex = 0;
        value.propertyLayoutId = 0;
        value.pipelineState = 0;
        return value;
    }();
    for (const entt::entity entity : world.registry().view<LocalToWorld>()) {
        const std::uint32_t slot = renderWorld.find(entity);
        REQUIRE(slot != RenderWorld::kInvalidSlot);
        const BatchSlot batchSlot = table.acquire(key);
        REQUIRE(batchSlot.valid());
        REQUIRE(renderWorld.setBatch(slot, batchSlot.batch, batchSlot.slot));
    }
    CHECK(table.stats().liveInstances == 32);

    REQUIRE(streamer.release("alpha"));
    CHECK(streamer.state("alpha") == SceneChunkState::NotLoaded);
    CHECK(world.size() == 0);
    extractDirty(world.registry(), renderWorld, dirty);
    CHECK(renderWorld.liveCount() == 0);
    for (const RetiredBatchSlot& retired : renderWorld.retiredBatchSlots()) {
        CHECK(table.release(BatchSlot{retired.batch, retired.slot}));
    }
    renderWorld.clearRetiredBatchSlots();
    CHECK(table.stats().liveInstances == 0);

    REQUIRE(streamer.load(makeChunk("beta", assets, 32)));
    REQUIRE(streamer.load(makeChunk("beta", assets, 32)));
    extractDirty(world.registry(), renderWorld, dirty);
    CHECK(renderWorld.liveCount() == 32);
    for (const entt::entity entity : world.registry().view<LocalToWorld>()) {
        CHECK(renderWorld.find(entity) < 32);
    }
    REQUIRE(streamer.release("beta"));
    REQUIRE(streamer.release("beta"));
    extractDirty(world.registry(), renderWorld, dirty);
    CHECK(renderWorld.liveCount() == 0);
    CHECK(world.size() == 0);
}

TEST_CASE("SceneStreamer releases entities when destroyed") {
    World world;
    AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    assets.addMaterial("default", asset::Material{});
    {
        SceneStreamer streamer(world, assets);
        REQUIRE(streamer.load(makeChunk("alpha", assets, 4)));
        CHECK(world.size() == 4);
    }
    CHECK(world.size() == 0);
}

TEST_CASE("SceneStreamer async load commits valid chunks and rolls back failed groups") {
    const std::filesystem::path directory = testDirectory();
    writeInstanceBlob(directory / "alpha.ecsinst", 8);
    writeText(directory / "alpha.ecs.json", R"({
        "ecs": {
            "instanceGroups": [{
                "name": "alpha",
                "mesh": "cube",
                "material": "default",
                "count": 8,
                "transforms": "alpha.ecsinst",
                "static": true
            }]
        }
    })");

    World world;
    AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    assets.addMaterial("default", asset::Material{});
    SceneStreamer streamer(world, assets);
    std::string error;

    REQUIRE(streamer.requestLoad(SceneChunkDesc{"alpha", directory / "alpha.ecs.json"},
                                 &error));
    CHECK(streamer.state("alpha") == SceneChunkState::Loading);
    REQUIRE(waitForSettled(streamer, "alpha", &error));
    REQUIRE(streamer.state("alpha") == SceneChunkState::Loaded);
    CHECK(streamer.entityCount("alpha") == 8);
    CHECK(world.size() == 8);

    writeInstanceBlob(directory / "bad.ecsinst", 8);
    writeText(directory / "bad.ecs.json", R"({
        "ecs": {
            "instanceGroups": [
                {
                    "name": "good",
                    "mesh": "cube",
                    "material": "default",
                    "count": 8,
                    "transforms": "bad.ecsinst",
                    "static": true
                },
                {
                    "name": "missing",
                    "mesh": "missing_mesh",
                    "material": "default",
                    "count": 8,
                    "transforms": "bad.ecsinst",
                    "static": true
                }
            ]
        }
    })");
    REQUIRE(streamer.requestLoad(SceneChunkDesc{"bad", directory / "bad.ecs.json"},
                                 &error));
    REQUIRE(waitForSettled(streamer, "bad", &error));
    CHECK(streamer.state("bad") == SceneChunkState::Failed);
    CHECK(streamer.entityCount("bad") == 0);
    CHECK(world.size() == 8);

    writeText(directory / "bad.ecs.json", R"({
        "ecs": {
            "instanceGroups": [{
                "name": "alpha",
                "mesh": "cube",
                "material": "default",
                "count": 8,
                "transforms": "bad.ecsinst",
                "static": true
            }]
        }
    })");
    REQUIRE(streamer.requestLoad(SceneChunkDesc{"bad", directory / "bad.ecs.json"},
                                 &error));
    REQUIRE(waitForSettled(streamer, "bad", &error));
    CHECK(streamer.state("bad") == SceneChunkState::Loaded);
    CHECK(streamer.entityCount("bad") == 8);
    CHECK(world.size() == 16);

    REQUIRE(streamer.release("alpha"));
    REQUIRE(streamer.release("bad"));
    CHECK(world.size() == 0);
}

TEST_CASE("SceneStreamer prioritizes, cancels and restarts async loads") {
    const std::filesystem::path directory = testDirectory();
    writeInstanceBlob(directory / "alpha.ecsinst", 4);
    writeText(directory / "alpha.ecs.json", R"({
        "ecs": {
            "instanceGroups": [{
                "name": "alpha",
                "mesh": "cube",
                "material": "default",
                "count": 4,
                "transforms": "alpha.ecsinst",
                "static": true
            }]
        }
    })");

    World world;
    AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    assets.addMaterial("default", asset::Material{});
    SceneStreamer streamer(world, assets, SceneStreamerOptions{1});
    std::string error;

    const SceneChunkDesc alpha{"alpha", directory / "alpha.ecs.json"};
    REQUIRE(streamer.requestLoad(alpha, 1, &error));
    CHECK(streamer.state("alpha") == SceneChunkState::Loading);
    CHECK(streamer.setLoadPriority("alpha", 10, &error));
    CHECK(streamer.cancelLoad("alpha", &error));
    CHECK(streamer.state("alpha") == SceneChunkState::NotLoaded);
    CHECK(streamer.chunkNames().empty());
    CHECK(world.size() == 0);

    REQUIRE(streamer.requestLoad(alpha, 20, &error));
    REQUIRE(waitForSettled(streamer, "alpha", &error));
    CHECK(streamer.state("alpha") == SceneChunkState::Loaded);
    CHECK(streamer.entityCount("alpha") == 4);
    CHECK(streamer.stats().queuedLoads == 0);
    CHECK(streamer.stats().activeLoads == 0);
    CHECK(world.size() == 4);

    REQUIRE(streamer.release("alpha", &error));
    CHECK(world.size() == 0);
    REQUIRE(streamer.requestLoad(alpha, 30, &error));
    CHECK(streamer.state("alpha") == SceneChunkState::Loading);
    REQUIRE(streamer.release("alpha", &error));
    CHECK(streamer.state("alpha") == SceneChunkState::NotLoaded);
    CHECK(streamer.chunkNames().empty());
    CHECK(world.size() == 0);
}

TEST_CASE("loadSceneChunkFile loads chunk-owned lightmaps") {
    const std::filesystem::path directory = testDirectory();
    writeInstanceBlob(directory / "lightmapped.ecsinst", 1);
    writeTga(directory / "lm0.tga", 64, 96, 128, 255);
    writeText(directory / "lightmapped.ecs.json", R"({
        "ecs": {
            "lightmaps": [{ "name": "lm0", "file": "lm0.tga" }],
            "instanceGroups": [{
                "name": "lightmapped",
                "mesh": "cube",
                "material": "default",
                "count": 1,
                "transforms": "lightmapped.ecsinst",
                "static": true,
                "lightmap": { "index": 0, "st": [1, 1, 0, 0] }
            }]
        }
    })");

    SceneChunk chunk;
    std::string error;
    REQUIRE(loadSceneChunkFile(SceneChunkDesc{"lightmapped",
                                             directory / "lightmapped.ecs.json"},
                               chunk, &error));
    REQUIRE(chunk.lightmaps.colors.size() == 1);
    CHECK(chunk.lightmaps.colors[0].name == "lm0");
    CHECK(chunk.lightmaps.colors[0].width == 1);
    CHECK(chunk.lightmaps.colors[0].height == 1);
    REQUIRE(chunk.lightmaps.packed);
    CHECK(chunk.lightmaps.packed->valid);
    CHECK(chunk.lightmaps.packed->contentHash == chunk.lightmaps.contentHash);
    REQUIRE(chunk.instanceGroups.size() == 1);
    CHECK(chunk.instanceGroups[0].hasLightmap);
}

TEST_CASE("SceneStreamer async load prepacks chunk lightmaps") {
    const std::filesystem::path directory = testDirectory();
    writeInstanceBlob(directory / "async_lightmap.ecsinst", 1);
    writeTga(directory / "async_lm0.tga", 32, 64, 96, 255);
    writeText(directory / "async_lightmap.ecs.json", R"({
        "ecs": {
            "lightmaps": [{ "name": "async_lm0", "file": "async_lm0.tga" }],
            "instanceGroups": [{
                "name": "async_lightmap",
                "mesh": "cube",
                "material": "default",
                "count": 1,
                "transforms": "async_lightmap.ecsinst",
                "static": true,
                "lightmap": { "index": 0, "st": [1, 1, 0, 0] }
            }]
        }
    })");

    World world;
    AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    assets.addMaterial("default", asset::Material{});
    SceneStreamer streamer(world, assets);
    std::string error;
    REQUIRE(streamer.requestLoad(
        SceneChunkDesc{"async_lightmap", directory / "async_lightmap.ecs.json"},
        &error));
    REQUIRE(waitForSettled(streamer, "async_lightmap", &error));
    REQUIRE(streamer.state("async_lightmap") == SceneChunkState::Loaded);
    REQUIRE(streamer.lightmapSets().size() == 1);
    REQUIRE(streamer.lightmapSets()[0].packed);
    CHECK(streamer.lightmapSets()[0].packed->valid);
    CHECK(streamer.lightmapSets()[0].packed->contentHash ==
          streamer.lightmapSets()[0].contentHash);
}

TEST_CASE("SceneStreamer keeps chunk lightmaps as per-LightMaps arrays and remaps set indices") {
    World world;
    AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    assets.addMaterial("default", asset::Material{});
    SceneStreamer streamer(world, assets);
    std::string error;

    SceneChunk alpha = makeChunk("alpha", assets, 2);
    alpha.instanceGroups[0].hasLightmap = true;
    alpha.instanceGroups[0].lightmapIndex = 0;
    alpha.lightmaps.colors.push_back(makeLightmapLayer("alpha_lm", 4, 4));
    REQUIRE(streamer.load(std::move(alpha), &error));
REQUIRE(streamer.lightmapSets().size() == 1);
    CHECK(streamer.lightmapSets()[0].colors[0].name == "alpha_lm");
    CHECK(streamer.lightmapSets()[0].contentHashValid);
    CHECK(streamer.lightmapSets()[0].contentHash ==
          asset::computeLightmapSetContentHash(streamer.lightmapSets()[0]));
    REQUIRE(streamer.lightmapSets()[0].packed);
    CHECK(streamer.lightmapSets()[0].packed->valid);
    CHECK(streamer.lightmapSets()[0].packed->contentHash ==
          streamer.lightmapSets()[0].contentHash);
    CHECK(streamer.stats().lightmapChunks == 1);
    CHECK(streamer.stats().lightmapSets == 1);
    CHECK(streamer.stats().lightmapLayers == 1);
    CHECK(world.size() == 2);
    for (const entt::entity entity :
         world.registry().view<BuiltinMaterialPropertyUnity_LightmapIndex>()) {
        const auto& index =
            world.registry().get<BuiltinMaterialPropertyUnity_LightmapIndex>(entity);
        CHECK(index.value.x == doctest::Approx(0.0f));
        CHECK(index.value.y == doctest::Approx(0.0f));
    }

    SceneChunk beta = makeChunk("beta", assets, 3);
    beta.instanceGroups[0].hasLightmap = true;
    beta.instanceGroups[0].lightmapIndex = 0;
    beta.lightmaps.colors.push_back(makeLightmapLayer("beta_lm", 8, 4));
    REQUIRE(streamer.load(std::move(beta), &error));
    REQUIRE(streamer.lightmapSets().size() == 2);
    CHECK(streamer.lightmapSets()[0].colors[0].name == "alpha_lm");
    CHECK(streamer.lightmapSets()[1].colors[0].name == "beta_lm");
    CHECK(streamer.stats().lightmapChunks == 2);
    CHECK(streamer.stats().lightmapSets == 2);
    CHECK(streamer.stats().lightmapLayers == 2);
    CHECK(world.size() == 5);
    std::size_t alphaCount = 0;
    std::size_t betaCount = 0;
    for (const entt::entity entity :
         world.registry().view<BuiltinMaterialPropertyUnity_LightmapIndex>()) {
        const auto& index =
            world.registry().get<BuiltinMaterialPropertyUnity_LightmapIndex>(entity);
        CHECK(index.value.x == doctest::Approx(0.0f));
        if (index.value.y == doctest::Approx(0.0f)) {
            ++alphaCount;
        } else if (index.value.y == doctest::Approx(1.0f)) {
            ++betaCount;
        }
    }
    CHECK(alphaCount == 2);
    CHECK(betaCount == 3);

    EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets, nullptr, &error));
    REQUIRE(bridge.syncLightmaps(streamer, &error));
    REQUIRE(bridge.scene().lightmapSets.size() == 2);
CHECK(bridge.scene().lightmapSets[0].colors[0].name == "alpha_lm");
    CHECK(bridge.scene().lightmapSets[1].colors[0].name == "beta_lm");
    CHECK(bridge.scene().lightmapSets[0].contentHashValid);
    CHECK(bridge.scene().lightmapSets[1].contentHashValid);
    CHECK(bridge.scene().lightmapSets[0].packed ==
          streamer.lightmapSets()[0].packed);
    CHECK(bridge.scene().lightmapSets[1].packed ==
          streamer.lightmapSets()[1].packed);
    CHECK(bridge.scene().lightmapSets[0].packed->valid);
    CHECK(bridge.scene().lightmapSets[1].packed->valid);
    CHECK(bridge.scene().lightmaps.colors.empty());
    CHECK(bridge.scene().lightmapRevision == streamer.lightmapRevision());
    asset::LightmapSet incompatible;
    incompatible.colors.push_back(makeLightmapLayer("bad", 8, 4));
    incompatible.directions.push_back(makeLightmapLayer("bad.direction", 4, 4));
    CHECK_FALSE(bridge.setLightmaps(incompatible, 100, &error));
    CHECK(bridge.scene().lightmapRevision == streamer.lightmapRevision());

    REQUIRE(streamer.release("alpha", &error));
    REQUIRE(streamer.lightmapSets().size() == 1);
    CHECK(streamer.lightmapSets()[0].colors[0].name == "beta_lm");
    CHECK(streamer.stats().lightmapChunks == 1);
    CHECK(streamer.stats().lightmapSets == 1);
    CHECK(streamer.stats().lightmapLayers == 1);
    CHECK(world.size() == 3);
    for (const entt::entity entity :
         world.registry().view<BuiltinMaterialPropertyUnity_LightmapIndex>()) {
        const auto& index =
            world.registry().get<BuiltinMaterialPropertyUnity_LightmapIndex>(entity);
        CHECK(index.value.x == doctest::Approx(0.0f));
        CHECK(index.value.y == doctest::Approx(0.0f));
    }
    REQUIRE(bridge.syncLightmaps(streamer, &error));
    REQUIRE(bridge.scene().lightmapSets.size() == 1);
    CHECK(bridge.scene().lightmapSets[0].colors[0].name == "beta_lm");

    REQUIRE(streamer.release("beta", &error));
    CHECK(streamer.lightmapSets().empty());
    CHECK(streamer.stats().lightmapSets == 0);
    CHECK(streamer.lightmapRevision() > 0);
    CHECK(world.size() == 0);
    REQUIRE(bridge.syncLightmaps(streamer, &error));
    CHECK(bridge.scene().lightmapSets.empty());
}

TEST_CASE("SceneStreamer deduplicates identical chunk lightmaps by content") {
    World world;
    AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    assets.addMaterial("default", asset::Material{});
    SceneStreamer streamer(world, assets);
    std::string error;

    SceneChunk alpha = makeChunk("alpha", assets, 2);
    alpha.instanceGroups[0].hasLightmap = true;
    alpha.instanceGroups[0].lightmapIndex = 0;
    alpha.lightmaps.colors.push_back(makeLightmapLayer("alpha_lm", 4, 4, 7));
    REQUIRE(streamer.load(std::move(alpha), &error));
    REQUIRE(streamer.lightmapSets().size() == 1);
    const std::uint64_t initialRevision = streamer.lightmapRevision();

    SceneChunk beta = makeChunk("beta", assets, 3);
    beta.instanceGroups[0].hasLightmap = true;
    beta.instanceGroups[0].lightmapIndex = 0;
    beta.lightmaps.colors.push_back(makeLightmapLayer("beta_lm", 4, 4, 7));
    REQUIRE(streamer.load(std::move(beta), &error));
    REQUIRE(streamer.lightmapSets().size() == 1);
CHECK(streamer.lightmapRevision() == initialRevision);
    CHECK(streamer.lightmapSets()[0].colors[0].name == "alpha_lm");
    CHECK(streamer.lightmapSets()[0].contentHashValid);
    CHECK(streamer.stats().lightmapChunks == 2);
    CHECK(streamer.stats().lightmapSets == 1);
    CHECK(streamer.stats().lightmapLayers == 1);

    SceneChunk gamma = makeChunk("gamma", assets, 1);
    gamma.instanceGroups[0].hasLightmap = true;
    gamma.instanceGroups[0].lightmapIndex = 0;
    gamma.lightmaps.colors.push_back(makeLightmapLayer("gamma_lm", 4, 4, 9));
    REQUIRE(streamer.load(std::move(gamma), &error));
    REQUIRE(streamer.lightmapSets().size() == 2);
    CHECK(streamer.lightmapSets()[0].colors[0].name == "alpha_lm");
    CHECK(streamer.lightmapSets()[1].colors[0].name == "gamma_lm");
    CHECK(streamer.stats().lightmapChunks == 3);
    CHECK(streamer.stats().lightmapSets == 2);
    CHECK(streamer.stats().lightmapLayers == 2);

    EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets, nullptr, &error));
    REQUIRE(bridge.syncLightmaps(streamer, &error));
    REQUIRE(bridge.scene().lightmapSets.size() == 2);

    std::size_t sharedCount = 0;
    std::size_t gammaCount = 0;
    for (const entt::entity entity :
         world.registry().view<BuiltinMaterialPropertyUnity_LightmapIndex>()) {
        const auto& index =
            world.registry().get<BuiltinMaterialPropertyUnity_LightmapIndex>(entity);
        if (index.value.y == doctest::Approx(0.0f)) {
            ++sharedCount;
        } else if (index.value.y == doctest::Approx(1.0f)) {
            ++gammaCount;
        }
    }
    CHECK(sharedCount == 5);
    CHECK(gammaCount == 1);

    const std::uint64_t sharedRevision = streamer.lightmapRevision();
    REQUIRE(streamer.release("alpha", &error));
    CHECK(streamer.lightmapRevision() == sharedRevision);
    REQUIRE(streamer.lightmapSets().size() == 2);
    CHECK(streamer.stats().lightmapChunks == 2);
    CHECK(streamer.lightmapSets()[1].colors[0].name == "gamma_lm");

    REQUIRE(streamer.release("beta", &error));
    REQUIRE(streamer.lightmapSets().size() == 1);
    CHECK(streamer.lightmapSets()[0].colors[0].name == "gamma_lm");
    CHECK(streamer.stats().lightmapChunks == 1);
    CHECK(streamer.stats().lightmapSets == 1);
    CHECK(streamer.stats().lightmapLayers == 1);
    for (const entt::entity entity :
         world.registry().view<BuiltinMaterialPropertyUnity_LightmapIndex>()) {
        const auto& index =
            world.registry().get<BuiltinMaterialPropertyUnity_LightmapIndex>(entity);
        CHECK(index.value.x == doctest::Approx(0.0f));
        CHECK(index.value.y == doctest::Approx(0.0f));
    }
    REQUIRE(bridge.syncLightmaps(streamer, &error));
    REQUIRE(bridge.scene().lightmapSets.size() == 1);
    CHECK(bridge.scene().lightmapSets[0].colors[0].name == "gamma_lm");

    REQUIRE(streamer.release("gamma", &error));
    CHECK(streamer.lightmapSets().empty());
    CHECK(streamer.stats().lightmapSets == 0);
}

TEST_CASE("SceneStreamer accepts per-set chunk lightmap layouts") {
    World world;
    AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    assets.addMaterial("default", asset::Material{});
    SceneStreamer streamer(world, assets);
    std::string error;

    SceneChunk alpha = makeChunk("alpha", assets, 1);
    alpha.instanceGroups[0].hasLightmap = true;
    alpha.lightmaps.colors.push_back(makeLightmapLayer("alpha_lm", 4, 4));
    REQUIRE(streamer.load(std::move(alpha), &error));

    SceneChunk beta = makeChunk("beta", assets, 2);
    beta.instanceGroups[0].hasLightmap = true;
    beta.lightmaps.colors.push_back(makeLightmapLayer("beta_lm", 8, 4));
    beta.lightmaps.directions.push_back(makeLightmapLayer("beta_direction", 8, 4));
    beta.lightmaps.shadowMasks.push_back(makeLightmapLayer("beta_mask", 8, 4));
    REQUIRE(streamer.load(std::move(beta), &error));
    CHECK(streamer.state("beta") == SceneChunkState::Loaded);
    REQUIRE(streamer.lightmapSets().size() == 2);
    CHECK_FALSE(streamer.lightmapSets()[0].hasDirections());
    CHECK_FALSE(streamer.lightmapSets()[0].hasShadowMask());
    CHECK(streamer.lightmapSets()[1].colors[0].name == "beta_lm");
    CHECK(streamer.lightmapSets()[1].hasDirections());
    CHECK(streamer.lightmapSets()[1].hasShadowMask());
    CHECK(streamer.lightmapSets()[1].layerStride() == 3);
    CHECK(streamer.stats().lightmapChunks == 2);
    CHECK(streamer.stats().lightmapSets == 2);
    CHECK(streamer.stats().lightmapLayers == 2);
    CHECK(streamer.stats().lightmapDirectionLayers == 1);
    CHECK(streamer.stats().lightmapShadowMaskLayers == 1);
    CHECK(world.size() == 3);

    std::size_t alphaCount = 0;
    std::size_t betaCount = 0;
    for (const entt::entity entity :
         world.registry().view<BuiltinMaterialPropertyUnity_LightmapIndex>()) {
        const auto& index =
            world.registry().get<BuiltinMaterialPropertyUnity_LightmapIndex>(entity);
        if (index.value.y == doctest::Approx(0.0f)) {
            ++alphaCount;
        } else if (index.value.y == doctest::Approx(1.0f)) {
            ++betaCount;
        }
    }
    CHECK(alphaCount == 1);
    CHECK(betaCount == 2);

    EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets, nullptr, &error));
    REQUIRE(bridge.syncLightmaps(streamer, &error));
    REQUIRE(bridge.scene().lightmapSets.size() == 2);
    CHECK_FALSE(bridge.scene().lightmapSets[0].hasDirections());
    CHECK(bridge.scene().lightmapSets[1].hasDirections());
    CHECK(bridge.scene().lightmapSets[1].hasShadowMask());

    REQUIRE(streamer.release("alpha", &error));
    REQUIRE(streamer.lightmapSets().size() == 1);
    CHECK(streamer.lightmapSets()[0].colors[0].name == "beta_lm");
    CHECK(streamer.lightmapSets()[0].hasDirections());
    CHECK(streamer.lightmapSets()[0].layerStride() == 3);
    CHECK(streamer.stats().lightmapChunks == 1);
    CHECK(streamer.stats().lightmapSets == 1);
    CHECK(streamer.stats().lightmapDirectionLayers == 1);
    CHECK(streamer.stats().lightmapShadowMaskLayers == 1);
    CHECK(world.size() == 2);
    for (const entt::entity entity :
         world.registry().view<BuiltinMaterialPropertyUnity_LightmapIndex>()) {
        const auto& index =
            world.registry().get<BuiltinMaterialPropertyUnity_LightmapIndex>(entity);
        CHECK(index.value.y == doctest::Approx(0.0f));
    }

    REQUIRE(bridge.syncLightmaps(streamer, &error));
    REQUIRE(bridge.scene().lightmapSets.size() == 1);
    CHECK(bridge.scene().lightmapSets[0].colors[0].name == "beta_lm");
    CHECK(bridge.scene().lightmapSets[0].hasDirections());
}

TEST_CASE("SceneStreamer supports more than eight active chunk lightmap sets") {
    World world;
    AssetRegistry assets;
    assets.addMesh("cube", makeCube());
    assets.addMaterial("default", asset::Material{});
    SceneStreamer streamer(world, assets);
    std::string error;

    constexpr std::size_t kSetCount = 10;
    for (std::size_t index = 0; index < kSetCount; ++index) {
        SceneChunk chunk = makeChunk("chunk" + std::to_string(index), assets, 1);
        chunk.instanceGroups[0].hasLightmap = true;
        chunk.lightmaps.colors.push_back(makeLightmapLayer(
            "chunk_lm" + std::to_string(index), 4, 4,
            static_cast<std::uint8_t>(index + 1)));
        REQUIRE(streamer.load(std::move(chunk), &error));
    }
    REQUIRE(streamer.lightmapSets().size() == kSetCount);
    CHECK(streamer.stats().lightmapSets == kSetCount);
    CHECK(streamer.stats().lightmapChunks == kSetCount);

    EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets, nullptr, &error));
    REQUIRE(bridge.syncLightmaps(streamer, &error));
    REQUIRE(bridge.scene().lightmapSets.size() == kSetCount);

    REQUIRE(streamer.release("chunk0", &error));
    REQUIRE(streamer.lightmapSets().size() == kSetCount - 1);
    CHECK(streamer.lightmapSets()[0].colors[0].name == "chunk_lm1");
    CHECK(streamer.stats().lightmapSets == kSetCount - 1);
    CHECK(streamer.stats().lightmapChunks == kSetCount - 1);

    std::size_t remapped = 0;
    for (const entt::entity entity :
         world.registry().view<BuiltinMaterialPropertyUnity_LightmapIndex>()) {
        const auto& index =
            world.registry().get<BuiltinMaterialPropertyUnity_LightmapIndex>(entity);
        CHECK(index.value.y >= -0.5f);
        CHECK(index.value.y <= static_cast<float>(kSetCount - 2) + 0.5f);
        ++remapped;
    }
    CHECK(remapped == kSetCount - 1);
    REQUIRE(bridge.syncLightmaps(streamer, &error));
    REQUIRE(bridge.scene().lightmapSets.size() == kSetCount - 1);
}
TEST_CASE("EcsRenderSceneBridge compacts released pack assets and remaps live materials") {
    const std::filesystem::path directory = testDirectory();
    writeText(directory / "triangle.gltf", kTriangleGltf);
    writeInstanceBlob(directory / "pack.ecsinst", 1);
    writeText(directory / "pack.ecs.json", R"({
        "ecs": {
            "assetPacks": [{ "name": "rocks", "gltf": "triangle.gltf" }],
            "instanceGroups": [{
                "name": "pack",
                "mesh": "Triangle",
                "material": "Default",
                "count": 1,
                "transforms": "pack.ecsinst",
                "static": true
            }]
        }
    })");

    World world;
    AssetRegistry assets;
    SceneStreamer streamer(world, assets);
    SceneChunk packed;
    std::string error;
    REQUIRE(loadSceneChunkFile(SceneChunkDesc{"pack", directory / "pack.ecs.json"}, packed,
                               &error));
    REQUIRE(streamer.load(std::move(packed), &error));

    const MeshHandle sceneMesh = assets.addMesh("scene_cube", makeCube());
    asset::Material sceneMaterialAsset;
    sceneMaterialAsset.name = "scene_material";
    const MaterialHandle sceneMaterial =
        assets.addMaterial("scene_material", sceneMaterialAsset);

    InstanceGroup sceneGroup;
    sceneGroup.name = "scene";
    sceneGroup.mesh = "scene_cube";
    sceneGroup.material = "scene_material";
    sceneGroup.count = 1;
    sceneGroup.isStatic = true;
    InstanceBlob sceneBlob;
    sceneBlob.count = 1;
    sceneBlob.transforms.push_back(translation(2.0f));
    REQUIRE(importInstanceGroup(world, assets, sceneGroup, sceneBlob, sceneMesh, sceneMaterial,
                                &error));

    RenderWorld renderWorld;
    renderWorld.reserve(2);
    extractAll(world.registry(), renderWorld);
    EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets, nullptr, &error));
    REQUIRE(bridge.sync(assets, renderWorld, &error));
    REQUIRE(bridge.scene().materials.size() == 2);
    REQUIRE(bridge.scene().meshes.size() == 2);
    const std::uint32_t sceneView =
        bridge.findMeshView(sceneMesh.value, sceneMaterial.value, 0);
    REQUIRE(sceneView != UINT32_MAX);
    REQUIRE(bridge.scene().meshes[sceneView].submeshes.size() == 1);
    CHECK(bridge.scene().meshes[sceneView].submeshes[0].materialIndex == 1);
    const std::uint64_t sceneViewId = bridge.scene().meshIds[sceneView];
    const std::uint64_t sceneMaterialId = bridge.scene().materialIds[1];

    REQUIRE(streamer.release("pack", &error));
    REQUIRE(streamer.evictAssetPack("pack", &error));
    CHECK(assets.meshRefCount(MeshHandle{0}) == 0);
    CHECK(assets.materialRefCount(MaterialHandle{0}) == 0);
    CHECK(assets.meshRefCount(sceneMesh) == 1);
    CHECK(assets.materialRefCount(sceneMaterial) == 1);

    RenderWorld sceneOnly;
    sceneOnly.reserve(1);
    extractAll(world.registry(), sceneOnly);
    REQUIRE(bridge.sync(assets, sceneOnly, &error));
    REQUIRE(bridge.scene().materials.size() == 1);
    CHECK(bridge.scene().materials[0].name == "scene_material");
    REQUIRE(bridge.scene().meshes.size() == 1);
    REQUIRE(bridge.scene().objects.size() == 1);
    const std::uint32_t compactedView =
        bridge.findMeshView(sceneMesh.value, sceneMaterial.value, 0);
    REQUIRE(compactedView != UINT32_MAX);
    CHECK(bridge.scene().objects[0].meshIndex == compactedView);
    REQUIRE(bridge.scene().meshes[compactedView].submeshes.size() == 1);
    CHECK(bridge.scene().meshes[compactedView].submeshes[0].materialIndex == 0);
    CHECK(bridge.scene().meshIds[compactedView] == sceneViewId);
    CHECK(bridge.scene().materialIds[0] == sceneMaterialId);
    CHECK(bridge.findMeshView(0, 0, 0) == UINT32_MAX);
}
