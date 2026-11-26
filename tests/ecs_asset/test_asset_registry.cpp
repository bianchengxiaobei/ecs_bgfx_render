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


TEST_CASE("AssetRegistry exposes stable nonzero asset IDs") {
    AssetRegistry registry;
    const MeshHandle mesh = registry.addMesh("mesh", makeTriangleMesh("mesh"));
    const MaterialHandle material = registry.addMaterial("material", asset::Material{});
    const TextureHandle image = registry.addImage("image", asset::ImageAsset{});
    const SkinHandle skin = registry.addSkin("skin", asset::Skin{});

    CHECK(registry.meshAssetId(mesh) != 0);
    CHECK(registry.materialAssetId(material) != 0);
    CHECK(registry.imageAssetId(image) != 0);
    CHECK(registry.skinAssetId(skin) != 0);
    CHECK(registry.meshAssetId(mesh) == registry.meshAssetId(mesh));
    CHECK(registry.meshAssetId(MeshHandle{}) == 0);
    CHECK(registry.meshAssetId(MeshHandle{99}) == 0);

    const MeshHandle second = registry.addMesh("second", makeTriangleMesh("second"));
    CHECK(registry.meshAssetId(second) != registry.meshAssetId(mesh));
}

TEST_CASE("AssetRegistry tracks asset references and lease counts") {
    AssetRegistry registry;
    const MeshHandle mesh = registry.addMesh("mesh", makeTriangleMesh("mesh"));
    const MaterialHandle material = registry.addMaterial("material", asset::Material{});
    const TextureHandle image = registry.addImage("image", asset::ImageAsset{});
    const SkinHandle skin = registry.addSkin("skin", asset::Skin{});

    CHECK(registry.meshRefCount(mesh) == 1);
    CHECK(registry.materialRefCount(material) == 1);
    CHECK(registry.imageRefCount(image) == 1);
    CHECK(registry.skinRefCount(skin) == 1);
    AssetRegistryStats stats = registry.stats();
    CHECK(stats.references() == 4);
    CHECK(stats.leasedAssets() == 0);

    CHECK(registry.acquire(mesh));
    CHECK(registry.acquire(material));
    CHECK(registry.acquire(material));
    CHECK(registry.acquire(image));
    CHECK(registry.acquire(skin));
    CHECK(registry.meshRefCount(mesh) == 2);
    CHECK(registry.materialRefCount(material) == 3);
    stats = registry.stats();
    CHECK(stats.references() == 9);
    CHECK(stats.leasedAssets() == 4);
    CHECK_FALSE(registry.acquire(MeshHandle{}));

    CHECK(registry.release(mesh));
    CHECK(registry.release(material));
    CHECK(registry.release(material));
    CHECK(registry.release(image));
    CHECK(registry.release(skin));
    CHECK(registry.meshRefCount(mesh) == 1);
    CHECK(registry.materialRefCount(material) == 1);
    CHECK_FALSE(registry.release(SkinHandle{}));
    CHECK_FALSE(registry.release(MaterialHandle{99}));
    CHECK(registry.stats().references() == 4);
    CHECK(registry.stats().leasedAssets() == 0);

    registry.clear();
    CHECK(registry.stats().references() == 0);
}

TEST_CASE("AssetRegistry unregisters refcount-zero handles without reusing slots") {
    AssetRegistry registry;
    const MeshHandle mesh = registry.addMesh("mesh", makeTriangleMesh("mesh"));
    const MaterialHandle material = registry.addMaterial("material", asset::Material{});
    const TextureHandle image = registry.addImage("image", asset::ImageAsset{});
    const SkinHandle skin = registry.addSkin("skin", asset::Skin{});

    CHECK_FALSE(registry.unregister(mesh));
    CHECK_FALSE(registry.unregister(material));
    CHECK_FALSE(registry.unregister(image));
    CHECK_FALSE(registry.unregister(skin));
    CHECK(registry.isMeshRegistered(mesh));
    CHECK(registry.isMaterialRegistered(material));
    CHECK(registry.isImageRegistered(image));
    CHECK(registry.isSkinRegistered(skin));

    REQUIRE(registry.release(mesh));
    REQUIRE(registry.release(material));
    REQUIRE(registry.release(image));
    REQUIRE(registry.release(skin));
    REQUIRE(registry.unregister(mesh));
    REQUIRE(registry.unregister(material));
    REQUIRE(registry.unregister(image));
    REQUIRE(registry.unregister(skin));

    CHECK_FALSE(registry.isMeshRegistered(mesh));
    CHECK_FALSE(registry.isMaterialRegistered(material));
    CHECK_FALSE(registry.isImageRegistered(image));
    CHECK_FALSE(registry.isSkinRegistered(skin));
    CHECK(registry.meshCount() == 1);
    CHECK(registry.materialCount() == 1);
    CHECK(registry.imageCount() == 1);
    CHECK(registry.skinCount() == 1);
    CHECK(registry.stats().meshes == 0);
    CHECK(registry.stats().materials == 0);
    CHECK(registry.stats().images == 0);
    CHECK(registry.stats().skins == 0);
    CHECK(registry.stats().references() == 0);
    CHECK(registry.meshAssetId(mesh) == 0);
    CHECK(registry.materialAssetId(material) == 0);
    CHECK(registry.imageAssetId(image) == 0);
    CHECK(registry.skinAssetId(skin) == 0);
    CHECK_FALSE(registry.findMesh("mesh").valid());
    CHECK_FALSE(registry.findMaterial("material").valid());
    CHECK_FALSE(registry.findImage("image").valid());
    CHECK_FALSE(registry.findSkin("skin").valid());
    CHECK_FALSE(registry.acquire(mesh));
    CHECK(registry.meshRefCount(mesh) == 0);
    CHECK_FALSE(registry.unregister(mesh));

    const MeshHandle replacement = registry.addMesh("mesh", makeTriangleMesh("mesh"));
    CHECK(replacement != mesh);
    CHECK(replacement.value == 1);
    CHECK(registry.meshCount() == 2);
    CHECK(registry.stats().meshes == 1);
    CHECK(registry.meshAssetId(replacement) == 2);
    CHECK(registry.findMesh("mesh") == replacement);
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
