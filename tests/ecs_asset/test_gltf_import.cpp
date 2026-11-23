#include "asset/gltf_loader.h"
#include "ecs/world.h"
#include "ecs_asset/ecs_render_scene.h"
#include "ecs_asset/scene_importer.h"
#include "ecs_render/extraction.h"
#include "ecs_render/render_world.h"

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

using namespace hbg;
using namespace hbg::ecs;
using namespace hbg::ecs_asset;

namespace {

const char* kTriangleGltf = R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "nodes": [ 0 ] } ],
  "nodes": [ { "mesh": 0, "translation": [ 1.0, 2.0, 3.0 ] } ],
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

std::filesystem::path writeTriangleGltf() {
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "ecs_graphics_triangle_test.gltf";
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << kTriangleGltf;
    return path;
}

const char* kMorphGltf = R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "nodes": [ 0 ] } ],
  "nodes": [ { "mesh": 0 } ],
  "meshes": [ {
    "name": "MorphTriangle",
    "weights": [ 0.25, 0.75 ],
    "extras": { "targetNames": [ "Smile", "Frown" ] },
    "primitives": [ {
      "attributes": { "POSITION": 0 },
      "targets": [
        { "POSITION": 1 },
        { "POSITION": 2 }
      ]
    } ]
  } ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3" },
    { "bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3" },
    { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC3" }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 72, "byteLength": 36 }
  ],
  "buffers": [ { "byteLength": 108, "uri": "morph.bin" } ]
})";

std::filesystem::path writeMorphGltf() {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ecs_graphics_morph_test";
    std::filesystem::create_directories(directory);

    std::vector<std::uint8_t> bytes;
    const auto append = [&bytes](const void* data, const std::size_t size) {
        const std::size_t offset = bytes.size();
        bytes.resize(offset + size);
        std::memcpy(bytes.data() + offset, data, size);
    };
    const std::array<float, 9> positions = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    const std::array<float, 9> smile = {1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
    const std::array<float, 9> frown = {0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    append(positions.data(), positions.size() * sizeof(float));
    append(smile.data(), smile.size() * sizeof(float));
    append(frown.data(), frown.size() * sizeof(float));

    std::ofstream binFile(directory / "morph.bin", std::ios::binary | std::ios::trunc);
    binFile.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    binFile.close();

    const std::filesystem::path path = directory / "morph.gltf";
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << kMorphGltf;
    return path;
}

const char* kSkinGltf = R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "nodes": [ 0, 1 ] } ],
  "nodes": [
    { "name": "SkinnedMesh", "mesh": 0, "skin": 0 },
    { "name": "RootJoint", "children": [ 2 ] },
    { "name": "ChildJoint", "translation": [ 1.0, 0.0, 0.0 ] }
  ],
  "skins": [ {
    "joints": [ 1, 2 ],
    "inverseBindMatrices": 3
  } ],
  "meshes": [ {
    "name": "SkinnedTriangle",
    "primitives": [ {
      "attributes": {
        "POSITION": 0,
        "JOINTS_0": 1,
        "WEIGHTS_0": 2
      }
    } ]
  } ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
      "min": [ 0.0, 0.0, 0.0 ], "max": [ 1.0, 1.0, 0.0 ] },
    { "bufferView": 1, "componentType": 5123, "count": 3, "type": "VEC4" },
    { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4" },
    { "bufferView": 3, "componentType": 5126, "count": 2, "type": "MAT4" }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 24 },
    { "buffer": 0, "byteOffset": 60, "byteLength": 48 },
    { "buffer": 0, "byteOffset": 108, "byteLength": 128 }
  ],
  "buffers": [ { "byteLength": 236, "uri": "skin.bin" } ]
})";

const char* kSparseSkinGltf = R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "nodes": [ 0, 1 ] } ],
  "nodes": [
    { "name": "SparseSkinnedMesh", "mesh": 0, "skin": 0 },
    { "name": "RootJoint", "children": [ 2 ] },
    { "name": "ChildJoint", "translation": [ 1.0, 0.0, 0.0 ] }
  ],
  "skins": [ {
    "joints": [ 1, 2 ],
    "inverseBindMatrices": 3
  } ],
  "meshes": [ {
    "name": "SparseSkinnedTriangle",
    "primitives": [ {
      "attributes": {
        "POSITION": 0,
        "JOINTS_0": 1,
        "WEIGHTS_0": 2,
        "JOINTS_1": 4,
        "WEIGHTS_1": 5
      }
    } ]
  } ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
      "min": [ 0.0, 0.0, 0.0 ], "max": [ 1.0, 1.0, 0.0 ] },
    { "bufferView": 1, "componentType": 5123, "count": 3, "type": "VEC4" },
    { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4" },
    { "bufferView": 5, "componentType": 5126, "count": 2, "type": "MAT4" },
    { "bufferView": 3, "componentType": 5123, "count": 3, "type": "VEC4" },
    { "bufferView": 4, "componentType": 5126, "count": 3, "type": "VEC4" }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 24 },
    { "buffer": 0, "byteOffset": 60, "byteLength": 48 },
    { "buffer": 0, "byteOffset": 108, "byteLength": 24 },
    { "buffer": 0, "byteOffset": 132, "byteLength": 48 },
    { "buffer": 0, "byteOffset": 180, "byteLength": 128 }
  ],
  "buffers": [ { "byteLength": 308, "uri": "sparse-skin.bin" } ]
})";

std::filesystem::path writeSparseSkinGltf() {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ecs_graphics_sparse_skin_test";
    std::filesystem::create_directories(directory);

    std::vector<std::uint8_t> bytes;
    const auto append = [&bytes](const void* data, const std::size_t size) {
        const std::size_t offset = bytes.size();
        bytes.resize(offset + size);
        std::memcpy(bytes.data() + offset, data, size);
    };
    const std::array<float, 9> positions = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    const std::array<std::uint16_t, 12> joints = {0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0};
    const std::array<float, 12> weights = {0.125f, 0.125f, 0.125f, 0.125f,
                                           0.125f, 0.125f, 0.125f, 0.125f,
                                           0.125f, 0.125f, 0.125f, 0.125f};
    const std::array<std::uint16_t, 12> extraJoints = {0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0};
    const std::array<float, 12> extraWeights = weights;
    Mat4 inverseBind = Mat4::identity();
    Mat4 childBind = Mat4::identity();
    append(positions.data(), positions.size() * sizeof(float));
    append(joints.data(), joints.size() * sizeof(std::uint16_t));
    append(weights.data(), weights.size() * sizeof(float));
    append(extraJoints.data(), extraJoints.size() * sizeof(std::uint16_t));
    append(extraWeights.data(), extraWeights.size() * sizeof(float));
    append(inverseBind.data(), 16 * sizeof(float));
    append(childBind.data(), 16 * sizeof(float));

    const std::filesystem::path binPath = directory / "sparse-skin.bin";
    std::ofstream binFile(binPath, std::ios::binary | std::ios::trunc);
    binFile.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    binFile.close();

    const std::filesystem::path path = directory / "sparse-skin.gltf";
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << kSparseSkinGltf;
    return path;
}

const char* kUnlimitedSkinGltf = R"({
  "asset": { "version": "2.0" },
  "scene": 0,
  "scenes": [ { "nodes": [ 0, 1 ] } ],
  "nodes": [
    { "name": "UnlimitedSkinnedMesh", "mesh": 0, "skin": 0 },
    { "name": "RootJoint", "children": [ 2 ] },
    { "name": "ChildJoint", "translation": [ 1.0, 0.0, 0.0 ] }
  ],
  "skins": [ {
    "joints": [ 1, 2 ],
    "inverseBindMatrices": 7
  } ],
  "meshes": [ {
    "name": "UnlimitedSkinnedTriangle",
    "primitives": [ {
      "attributes": {
        "POSITION": 0,
        "JOINTS_0": 1,
        "WEIGHTS_0": 2,
        "JOINTS_1": 3,
        "WEIGHTS_1": 4,
        "JOINTS_2": 5,
        "WEIGHTS_2": 6
      }
    } ]
  } ],
  "accessors": [
    { "bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
      "min": [ 0.0, 0.0, 0.0 ], "max": [ 1.0, 1.0, 0.0 ] },
    { "bufferView": 1, "componentType": 5123, "count": 3, "type": "VEC4" },
    { "bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC4" },
    { "bufferView": 3, "componentType": 5123, "count": 3, "type": "VEC4" },
    { "bufferView": 4, "componentType": 5126, "count": 3, "type": "VEC4" },
    { "bufferView": 5, "componentType": 5123, "count": 3, "type": "VEC4" },
    { "bufferView": 6, "componentType": 5126, "count": 3, "type": "VEC4" },
    { "bufferView": 7, "componentType": 5126, "count": 2, "type": "MAT4" }
  ],
  "bufferViews": [
    { "buffer": 0, "byteOffset": 0, "byteLength": 36 },
    { "buffer": 0, "byteOffset": 36, "byteLength": 24 },
    { "buffer": 0, "byteOffset": 60, "byteLength": 48 },
    { "buffer": 0, "byteOffset": 108, "byteLength": 24 },
    { "buffer": 0, "byteOffset": 132, "byteLength": 48 },
    { "buffer": 0, "byteOffset": 180, "byteLength": 24 },
    { "buffer": 0, "byteOffset": 204, "byteLength": 48 },
    { "buffer": 0, "byteOffset": 252, "byteLength": 128 }
  ],
  "buffers": [ { "byteLength": 380, "uri": "unlimited-skin.bin" } ]
})";

std::filesystem::path writeUnlimitedSkinGltf() {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ecs_graphics_unlimited_skin_test";
    std::filesystem::create_directories(directory);

    std::vector<std::uint8_t> bytes;
    const auto append = [&bytes](const void* data, const std::size_t size) {
        const std::size_t offset = bytes.size();
        bytes.resize(offset + size);
        std::memcpy(bytes.data() + offset, data, size);
    };
    const std::array<float, 9> positions = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    std::array<std::uint16_t, 36> joints{};
    std::array<float, 36> weights{};
    for (std::size_t index = 0; index < joints.size(); ++index) {
        joints[index] = static_cast<std::uint16_t>(index % 2);
        weights[index] = 1.0f / 12.0f;
    }
    Mat4 inverseBind = Mat4::identity();
    Mat4 childBind = Mat4::identity();
    append(positions.data(), positions.size() * sizeof(float));
    append(joints.data(), 12 * sizeof(std::uint16_t));
    append(weights.data(), 12 * sizeof(float));
    append(joints.data() + 12, 12 * sizeof(std::uint16_t));
    append(weights.data() + 12, 12 * sizeof(float));
    append(joints.data() + 24, 12 * sizeof(std::uint16_t));
    append(weights.data() + 24, 12 * sizeof(float));
    append(inverseBind.data(), 16 * sizeof(float));
    append(childBind.data(), 16 * sizeof(float));

    std::ofstream binFile(directory / "unlimited-skin.bin", std::ios::binary | std::ios::trunc);
    binFile.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    binFile.close();

    const std::filesystem::path path = directory / "unlimited-skin.gltf";
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << kUnlimitedSkinGltf;
    return path;
}

std::filesystem::path writeSkinGltf() {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ecs_graphics_skin_test";
    std::filesystem::create_directories(directory);

    std::vector<std::uint8_t> bytes;
    const auto append = [&bytes](const void* data, const std::size_t size) {
        const std::size_t offset = bytes.size();
        bytes.resize(offset + size);
        std::memcpy(bytes.data() + offset, data, size);
    };
    const std::array<float, 9> positions = {0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    const std::array<std::uint16_t, 12> joints = {0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0};
    const std::array<float, 12> weights = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f,
                                           0.0f, 0.0f, 0.5f, 0.5f, 0.0f, 0.0f};
    Mat4 inverseBind = Mat4::identity();
    Mat4 childBind = Mat4::identity();
    append(positions.data(), positions.size() * sizeof(float));
    append(joints.data(), joints.size() * sizeof(std::uint16_t));
    append(weights.data(), weights.size() * sizeof(float));
    append(inverseBind.data(), 16 * sizeof(float));
    append(childBind.data(), 16 * sizeof(float));

    const std::filesystem::path binPath = directory / "skin.bin";
    std::ofstream binFile(binPath, std::ios::binary | std::ios::trunc);
    binFile.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    binFile.close();

    const std::filesystem::path path = directory / "skin.gltf";
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << kSkinGltf;
    return path;
}

} // namespace

TEST_CASE("glTF loads through the asset and entity importers") {
    const std::filesystem::path path = writeTriangleGltf();

    asset::GltfLoadResult loaded = asset::GltfLoader::load(path);
    REQUIRE(loaded.ok());
    REQUIRE(loaded.scene->meshes.size() == 1);
    REQUIRE(loaded.scene->materials.size() == 1);
    REQUIRE(loaded.scene->objects.size() == 1);
    CHECK(loaded.scene->meshes[0].name == "Triangle");
    CHECK(loaded.scene->meshes[0].submeshes.size() == 1);

    ecs::World world;
    AssetRegistry assets;
    SceneImportStats stats;
    std::string error;
    REQUIRE(importRenderScene(world, assets, *loaded.scene, SceneImportOptions{true}, &stats, &error));
    CHECK(error.empty());
    CHECK(stats.objects == 1);
    CHECK(stats.entities == 1);
    CHECK(assets.meshCount() == 1);
    CHECK(assets.materialCount() == 1);
    CHECK(assets.findMesh("Triangle").valid());
    CHECK(assets.findMaterial("Default").valid());

    auto view = world.registry().view<LocalToWorld, MaterialMeshInfo>();
    std::size_t count = 0;
    view.each([&count, &world](const entt::entity entity, const LocalToWorld& localToWorld,
                               const MaterialMeshInfo& info) {
        ++count;
        CHECK(localToWorld.value.values[12] == doctest::Approx(1.0f));
        CHECK(localToWorld.value.values[13] == doctest::Approx(2.0f));
        CHECK(localToWorld.value.values[14] == doctest::Approx(3.0f));
        CHECK(info.meshArrayIndex() == 0);
        CHECK(info.materialArrayIndex() == 0);
        CHECK(info.submesh == 0);
        CHECK(world.registry().all_of<StaticTag>(entity));
    });
    CHECK(count == 1);

    std::error_code removeError;
    std::filesystem::remove(path, removeError);
}

TEST_CASE("glTF imports dense skin weights and bind-pose matrices") {
    const std::filesystem::path path = writeSkinGltf();
    asset::GltfLoadResult loaded = asset::GltfLoader::load(path);
    REQUIRE(loaded.ok());
    REQUIRE(loaded.scene->meshes.size() == 1);
    REQUIRE(loaded.scene->objects.size() == 1);

    const asset::Mesh& mesh = loaded.scene->meshes[0];
    REQUIRE(mesh.hasSkin);
    REQUIRE(mesh.boneWeights.size() == 3);
    CHECK(mesh.boneWeights[0].joints[0] == 0);
    CHECK(mesh.boneWeights[0].weights.x == doctest::Approx(1.0f));
    CHECK(mesh.boneWeights[1].joints[0] == 1);
    CHECK(mesh.boneWeights[1].weights.y == doctest::Approx(1.0f));
    CHECK(mesh.boneWeights[2].joints[0] == 0);
    CHECK(mesh.boneWeights[2].joints[1] == 1);
    CHECK(mesh.boneWeights[2].weights.x == doctest::Approx(0.5f));
    CHECK(mesh.boneWeights[2].weights.y == doctest::Approx(0.5f));

    const render::RenderObject& object = loaded.scene->objects[0];
    REQUIRE(object.skin.valid());
    CHECK(object.skin.boneCount == 2);
    CHECK(object.skin.matrices.size() == 2);
    CHECK(object.skin.matrices[0].values[0] == doctest::Approx(1.0f));
    CHECK(object.skin.matrices[1].values[12] == doctest::Approx(1.0f));

    ecs::World world;
    AssetRegistry assets;
    SceneImportStats stats;
    std::string error;
    REQUIRE(importRenderScene(world, assets, *loaded.scene, SceneImportOptions{}, &stats, &error));
    CHECK(error.empty());
    CHECK(stats.skinnedEntities == 1);

    CHECK(assets.skinCount() == 1);
    auto view = world.registry().view<SkinAssetHandle>();
    std::size_t count = 0;
    view.each([&count, &assets](const SkinAssetHandle& handle) {
        ++count;
        REQUIRE(handle.value < assets.skinCount());
        const asset::Skin& skin = assets.skin(SkinHandle{handle.value});
        REQUIRE(skin.matrices.size() == 2);
        CHECK(skin.matrices[1].values[12] == doctest::Approx(1.0f));
    });
    CHECK(count == 1);

    ecs_render::RenderWorld renderWorld;
    renderWorld.reserve(1);
    ecs_render::extractAll(world.registry(), renderWorld);
    EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets, nullptr, &error));
    REQUIRE(bridge.sync(assets, renderWorld, &error, true));
    REQUIRE(bridge.scene().objects.size() == 1);
    REQUIRE(bridge.scene().objects[0].skin.valid());
    CHECK(bridge.scene().objects[0].skin.matrices[1].values[12] == doctest::Approx(1.0f));

    std::error_code removeError;
    std::filesystem::remove(path, removeError);
    std::filesystem::remove(path.parent_path() / "skin.bin", removeError);
}

TEST_CASE("glTF imports sparse JOINTS_1 and WEIGHTS_1 influences") {
    const std::filesystem::path path = writeSparseSkinGltf();
    asset::GltfLoadResult loaded = asset::GltfLoader::load(path);
    REQUIRE(loaded.ok());
    REQUIRE(loaded.scene->meshes.size() == 1);
    REQUIRE(loaded.scene->objects.size() == 1);

    const asset::Mesh& mesh = loaded.scene->meshes[0];
    REQUIRE(mesh.hasSkin);
    REQUIRE(mesh.boneWeights.size() == 3);
    CHECK(mesh.hasVariableSkinInfluences());
    REQUIRE(mesh.skinInfluenceRanges.size() == 3);
    CHECK(mesh.skinInfluenceRanges[0].count == 8);
    CHECK(mesh.skinInfluences.size() == 24);
    CHECK(mesh.boneWeights[0].weights.x == doctest::Approx(0.125f));
    CHECK(mesh.boneWeights[0].extraWeights.x == doctest::Approx(0.125f));
    CHECK(mesh.vertices[0].skinWeights.x == doctest::Approx(0.25f));
    CHECK(mesh.boneWeights[0].joints[0] == 0);
    CHECK(mesh.boneWeights[0].extraJoints[0] == 0);
    CHECK(mesh.boneWeights[0].extraJoints[1] == 1);
    CHECK(mesh.boneWeights[1].joints[0] == 1);
    CHECK(mesh.boneWeights[1].extraJoints[0] == 0);
    CHECK(mesh.boneWeights[1].extraJoints[1] == 1);

    const render::RenderObject& object = loaded.scene->objects[0];
    REQUIRE(object.skin.valid());
    CHECK(object.skin.boneCount == 2);

    std::error_code removeError;
    std::filesystem::remove(path, removeError);
    std::filesystem::remove(path.parent_path() / "sparse-skin.bin", removeError);
}

TEST_CASE("glTF imports more than eight skin influences") {
    const std::filesystem::path path = writeUnlimitedSkinGltf();
    asset::GltfLoadResult loaded = asset::GltfLoader::load(path);
    REQUIRE(loaded.ok());
    REQUIRE(loaded.scene->meshes.size() == 1);
    REQUIRE(loaded.scene->objects.size() == 1);

    const asset::Mesh& mesh = loaded.scene->meshes[0];
    REQUIRE(mesh.hasSkin);
    CHECK(mesh.hasVariableSkinInfluences());
    REQUIRE(mesh.skinInfluenceRanges.size() == 3);
    CHECK(mesh.skinInfluenceRanges[0].count == 12);
    CHECK(mesh.skinInfluenceRanges[1].first == 12);
    CHECK(mesh.skinInfluences.size() == 36);
    CHECK(mesh.skinInfluences[0].joint == 0);
    CHECK(mesh.skinInfluences[1].joint == 1);
    CHECK(mesh.skinInfluences[0].weight == doctest::Approx(1.0f / 12.0f));
    CHECK(mesh.boneWeights[0].weights.x == doctest::Approx(1.0f / 12.0f));
    CHECK(mesh.vertices[0].skinWeights.x == doctest::Approx(0.25f));

    const render::RenderObject& object = loaded.scene->objects[0];
    REQUIRE(object.skin.valid());
    CHECK(object.skin.boneCount == 2);

    std::error_code removeError;
    std::filesystem::remove(path, removeError);
    std::filesystem::remove(path.parent_path() / "unlimited-skin.bin", removeError);
}

TEST_CASE("glTF imports morph target position deltas and default weights") {
    const std::filesystem::path path = writeMorphGltf();
    asset::GltfLoadResult loaded = asset::GltfLoader::load(path);
    REQUIRE(loaded.ok());
    REQUIRE(loaded.scene->meshes.size() == 1);

    const asset::Mesh& mesh = loaded.scene->meshes[0];
    REQUIRE(mesh.morphTargets.size() == 2);
    REQUIRE(mesh.morphWeights.size() == 2);
    CHECK(mesh.morphWeights[0] == doctest::Approx(0.25f));
    CHECK(mesh.morphWeights[1] == doctest::Approx(0.75f));
    CHECK(mesh.morphTargets[0].name == "Smile");
    CHECK(mesh.morphTargets[1].name == "Frown");
    REQUIRE(mesh.morphTargets[0].positionDeltas.size() == mesh.vertices.size());
    REQUIRE(mesh.morphTargets[1].positionDeltas.size() == mesh.vertices.size());
    CHECK(mesh.morphTargets[0].positionDeltas[0].x == doctest::Approx(1.0f));
    CHECK(mesh.morphTargets[0].positionDeltas[2].x == doctest::Approx(1.0f));
    CHECK(mesh.morphTargets[1].positionDeltas[0].y == doctest::Approx(1.0f));
    CHECK(mesh.morphTargets[1].positionDeltas[2].y == doctest::Approx(1.0f));
    CHECK(mesh.morphTargets[0].normalDeltas.size() == mesh.vertices.size());

    std::error_code removeError;
    std::filesystem::remove(path, removeError);
    std::filesystem::remove(path.parent_path() / "morph.bin", removeError);
}




