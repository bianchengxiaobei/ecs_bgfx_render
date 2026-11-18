#include "asset/gltf_loader.h"
#include "ecs/world.h"
#include "ecs_asset/scene_importer.h"

#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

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




