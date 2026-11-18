#include "ecs_asset/asset_registry.h"

#include <doctest/doctest.h>

using namespace hbg;
using namespace hbg::ecs_asset;

namespace {

asset::Mesh makeTriangleMesh(std::string name) {
    asset::Mesh mesh;
    mesh.name = std::move(name);
    mesh.vertices.resize(3);
    mesh.indices = {0, 1, 2};
    mesh.bounds.min = Vec3(0.0f, 0.0f, 0.0f);
    mesh.bounds.max = Vec3(1.0f, 1.0f, 0.0f);
    return mesh;
}

} // namespace

TEST_CASE("AssetRegistry adds and finds meshes") {
    AssetRegistry registry;
    CHECK(registry.meshCount() == 0);

    const MeshHandle handle = registry.addMesh("triangle", makeTriangleMesh("triangle"));
    REQUIRE(handle.valid());
    CHECK(registry.meshCount() == 1);
    CHECK(registry.findMesh("triangle") == handle);
    CHECK_FALSE(registry.findMesh("missing").valid());
    CHECK(registry.mesh(handle).indices.size() == 3);
    CHECK(registry.meshName(handle) == "triangle");
}

TEST_CASE("AssetRegistry adds and finds materials") {
    AssetRegistry registry;
    asset::Material material;
    material.name = "mat";
    material.baseColorFactor = Vec4(1.0f, 0.0f, 0.0f, 1.0f);

    const MaterialHandle handle = registry.addMaterial("mat", material);
    REQUIRE(handle.valid());
    CHECK(registry.materialCount() == 1);
    CHECK(registry.findMaterial("mat") == handle);
    CHECK(registry.material(handle).baseColorFactor.x == doctest::Approx(1.0f));
    CHECK(registry.materialName(handle) == "mat");
}

TEST_CASE("AssetRegistry clear resets handles") {
    AssetRegistry registry;
    const MeshHandle mesh = registry.addMesh("mesh", makeTriangleMesh("mesh"));
    const MaterialHandle material = registry.addMaterial("material", asset::Material{});

    registry.clear();

    CHECK(registry.meshCount() == 0);
    CHECK(registry.materialCount() == 0);
    CHECK_FALSE(registry.findMesh("mesh").valid());
    CHECK_FALSE(registry.findMaterial("material").valid());
    CHECK(mesh.valid());
    CHECK(material.valid());
}
