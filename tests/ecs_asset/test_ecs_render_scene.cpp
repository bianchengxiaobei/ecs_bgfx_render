#include "ecs_asset/ecs_render_scene.h"

#include "ecs/components.h"
#include "ecs/world.h"
#include "ecs_asset/scene_importer.h"
#include "ecs_lighting/apv.h"
#include "ecs_render/extraction.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>
#include <thread>
#include <utility>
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

ecs_lighting::ApvVolume makeBridgeApvVolume() {
    ecs_lighting::ApvVolume volume;
    volume.name = "bridge";
    volume.header.shBands = 1;
    volume.header.simplificationLevels = 2;
    volume.header.minDistanceBetweenProbes = 1.0f;
    volume.header.cellCounts[0] = 2;
    volume.header.cellCount = 2;
    volume.header.brickCount = 2;
    volume.header.probeCount = 2 * ecs_lighting::kApvProbesPerBrick;
    for (std::uint32_t index = 0; index < 2; ++index) {
        ecs_lighting::ApvCellDesc cell;
        cell.coord[0] = static_cast<std::int32_t>(index);
        cell.brickStart = index;
        cell.brickCount = 1;
        volume.cells.push_back(cell);
        ecs_lighting::ApvBrick brick;
        brick.position[0] = 0;
        brick.position[1] = 0;
        brick.position[2] = 0;
        brick.subdivisionLevel = 2;
        volume.bricks.push_back(brick);
    }
    const Vec3 colors[2] = {Vec3(0.2f, 0.4f, 0.6f), Vec3(0.8f, 0.6f, 0.4f)};
    for (std::uint32_t brick = 0; brick < 2; ++brick) {
        for (std::uint32_t probe = 0; probe < ecs_lighting::kApvProbesPerBrick;
             ++probe) {
            volume.probes.push_back(ecs_lighting::makeConstantSH(colors[brick]));
            volume.validity.push_back(255);
        }
    }
    return volume;
}

bool waitForLoadedCell(ecs_lighting::ApvCellStreamer& streamer,
                       std::uint32_t volumeIndex, std::uint32_t cellIndex) {
    for (int attempt = 0; attempt < 2000; ++attempt) {
        std::string error;
        streamer.poll(&error);
        if (streamer.cellState(volumeIndex, cellIndex) ==
            ecs_lighting::ApvCellState::Loaded) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

asset::Mesh makeBridgeMesh(std::size_t submeshCount) {
    asset::Mesh mesh;
    mesh.name = "bridge_mesh";
    mesh.vertices.resize(3);
    mesh.indices = {0, 1, 2};
    mesh.bounds.min = Vec3(-1.0f, -1.0f, -1.0f);
    mesh.bounds.max = Vec3(1.0f, 1.0f, 1.0f);

    if (submeshCount == 0) {
        return mesh;
    }
    for (std::size_t index = 0; index < submeshCount; ++index) {
        asset::SubMesh submesh;
        submesh.indexCount = 3;
        submesh.materialIndex = static_cast<std::uint32_t>(index);
        submesh.bounds = mesh.bounds;
        mesh.submeshes.push_back(submesh);
    }
    return mesh;
}

} // namespace

TEST_CASE("EcsRenderSceneBridge converts render entities to a RenderScene") {
    ecs::World world;
    AssetRegistry assets;
    render::RenderScene source;
    source.images.push_back(asset::ImageAsset{});
    source.materials.resize(2);
    source.materials[0].name = "m0";
    source.materials[1].name = "m1";
    source.meshes.push_back(makeBridgeMesh(2));

    render::RenderObject object;
    object.name = "object";
    object.meshIndex = 0;
    object.world = translation(2.0f, 0.0f, 0.0f);
    object.prevWorld = translation(1.0f, 0.0f, 0.0f);
    source.objects.push_back(object);

    render::Camera camera;
    camera.world = translation(0.0f, 1.0f, 6.0f);
    source.cameras.push_back(camera);
    render::Light light;
    light.type = render::LightType::Directional;
    source.lights.push_back(light);

    std::string error;
    REQUIRE(importRenderScene(world, assets, source, SceneImportOptions{true}, nullptr, &error));

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets, &source, &error));
    CHECK(error.empty());
    CHECK(bridge.scene().cameras.size() == 1);
    CHECK(bridge.scene().lights.size() == 1);
    CHECK(bridge.scene().materials.size() == 2);

    REQUIRE(bridge.sync(assets, renderWorld, &error));
    CHECK(error.empty());
    CHECK(bridge.scene().objects.size() == 2);
    CHECK(bridge.scene().meshes.size() == 2);
    CHECK(bridge.scene().bounds.valid());

    std::vector<std::uint32_t> materials;
    for (const render::RenderObject& renderObject : bridge.scene().objects) {
        REQUIRE(renderObject.meshIndex < bridge.scene().meshes.size());
        const asset::Mesh& mesh = bridge.scene().meshes[renderObject.meshIndex];
        REQUIRE(mesh.submeshes.size() == 1);
        materials.push_back(mesh.submeshes[0].materialIndex);
        CHECK(mesh.indices.size() == 3);
        CHECK(renderObject.world.values[12] == doctest::Approx(2.0f));
        CHECK(renderObject.worldBounds.valid());
    }
    std::sort(materials.begin(), materials.end());
    CHECK(materials[0] == 0);
    CHECK(materials[1] == 1);
}

TEST_CASE("EcsRenderSceneBridge sync without objects keeps mesh views") {
    ecs::World world;
    AssetRegistry assets;
    assets.addMesh("mesh", makeBridgeMesh(1));
    assets.addMaterial("material", asset::Material{});

    InstanceGroup group;
    group.mesh = "mesh";
    group.material = "material";
    group.count = 1;
    group.isStatic = true;

    InstanceBlob blob;
    blob.count = 1;
    blob.transforms.push_back(translation(1.0f, 2.0f, 3.0f));

    std::string error;
    REQUIRE(importInstanceGroup(world, assets, group, blob, &error));
    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets, nullptr, &error));
    REQUIRE(bridge.sync(assets, renderWorld, &error, false));
    CHECK(bridge.scene().objects.empty());
    REQUIRE(bridge.scene().meshes.size() == 1);
    CHECK(bridge.findMeshView(0, 0, 0) != UINT32_MAX);
}

TEST_CASE("EcsRenderSceneBridge handles meshes without submeshes") {
    ecs::World world;
    AssetRegistry assets;
    assets.addMesh("mesh", makeBridgeMesh(0));
    assets.addMaterial("material", asset::Material{});

    InstanceGroup group;
    group.mesh = "mesh";
    group.material = "material";
    group.count = 1;
    group.isStatic = true;

    InstanceBlob blob;
    blob.count = 1;
    blob.transforms.push_back(translation(1.0f, 2.0f, 3.0f));

    std::string error;
    REQUIRE(importInstanceGroup(world, assets, group, blob, &error));
    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets, nullptr, &error));
    REQUIRE(bridge.sync(assets, renderWorld, &error));
    REQUIRE(bridge.scene().objects.size() == 1);
    const render::RenderObject& object = bridge.scene().objects[0];
    REQUIRE(object.meshIndex < bridge.scene().meshes.size());
    REQUIRE(bridge.scene().meshes[object.meshIndex].submeshes.size() == 1);
    CHECK(bridge.scene().meshes[object.meshIndex].submeshes[0].materialIndex == 0);
    CHECK(object.world.values[12] == doctest::Approx(1.0f));
    CHECK(object.world.values[13] == doctest::Approx(2.0f));
    CHECK(object.world.values[14] == doctest::Approx(3.0f));
}

TEST_CASE("EcsRenderSceneBridge generates lightmap UV1 when the mesh has none") {
    ecs::World world;
    AssetRegistry assets;
    asset::Mesh mesh = makeBridgeMesh(1);
    mesh.vertices[0].position = Vec3(-2.0f, -1.0f, 0.0f);
    mesh.vertices[1].position = Vec3(2.0f, -1.0f, 0.0f);
    mesh.vertices[2].position = Vec3(0.0f, 1.0f, 0.0f);
    mesh.bounds.min = Vec3(-2.0f, -1.0f, 0.0f);
    mesh.bounds.max = Vec3(2.0f, 1.0f, 0.0f);
    assets.addMesh("mesh", std::move(mesh));
    assets.addMaterial("material", asset::Material{});

    InstanceGroup group;
    group.mesh = "mesh";
    group.material = "material";
    group.count = 1;
    group.isStatic = true;

    InstanceBlob blob;
    blob.count = 1;
    blob.transforms.push_back(translation(0.0f, 0.0f, 0.0f));

    std::string error;
    REQUIRE(importInstanceGroup(world, assets, group, blob, &error));
    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets, nullptr, &error));
    REQUIRE(bridge.sync(assets, renderWorld, &error, false));
    REQUIRE(bridge.scene().meshes.size() == 1);
    const asset::Mesh& view = bridge.scene().meshes[0];
    REQUIRE(view.hasUv1);
    CHECK(view.vertices[0].texcoord1 == Vec2(0.0f, 0.0f));
    CHECK(view.vertices[1].texcoord1 == Vec2(1.0f, 0.0f));
    CHECK(view.vertices[2].texcoord1.x == doctest::Approx(0.5f));
    CHECK(view.vertices[2].texcoord1.y == doctest::Approx(1.0f));
}

TEST_CASE("Mesh::generateLightmapUVs unwraps multi-face meshes without skin") {
    asset::Mesh mesh;
    mesh.vertices.resize(8);
    mesh.vertices[0].position = Vec3(-1.0f, -1.0f, -1.0f);
    mesh.vertices[1].position = Vec3(1.0f, -1.0f, -1.0f);
    mesh.vertices[2].position = Vec3(1.0f, 1.0f, -1.0f);
    mesh.vertices[3].position = Vec3(-1.0f, 1.0f, -1.0f);
    mesh.vertices[4].position = Vec3(-1.0f, -1.0f, 1.0f);
    mesh.vertices[5].position = Vec3(1.0f, -1.0f, 1.0f);
    mesh.vertices[6].position = Vec3(1.0f, 1.0f, 1.0f);
    mesh.vertices[7].position = Vec3(-1.0f, 1.0f, 1.0f);
    mesh.indices = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 4, 5, 0, 5, 1,
                    3, 2, 6, 3, 6, 7, 0, 3, 7, 0, 7, 4, 1, 5, 6, 1, 6, 2};
    mesh.bounds.min = Vec3(-1.0f, -1.0f, -1.0f);
    mesh.bounds.max = Vec3(1.0f, 1.0f, 1.0f);

    mesh.generateLightmapUVs();
    REQUIRE(mesh.hasUv1);
    REQUIRE(mesh.vertices.size() == 36);
    REQUIRE(mesh.indices.size() == 36);
    CHECK(mesh.vertices[0].texcoord1.x >= 0.0f);
    CHECK(mesh.vertices[0].texcoord1.y >= 0.0f);
    CHECK(mesh.vertices[0].texcoord1.x <= 0.25f);
    CHECK(mesh.vertices[0].texcoord1.y <= 1.0f / 3.0f);
    CHECK(mesh.vertices[3].texcoord1.x >= 0.25f);
    CHECK(mesh.vertices[3].texcoord1.x <= 0.5f);
}

TEST_CASE("Mesh::generateLightmapUVs duplicates skin and morph streams") {
    asset::Mesh mesh;
    mesh.vertices.resize(8);
    mesh.vertices[0].position = Vec3(-1.0f, -1.0f, -1.0f);
    mesh.vertices[1].position = Vec3(1.0f, -1.0f, -1.0f);
    mesh.vertices[2].position = Vec3(1.0f, 1.0f, -1.0f);
    mesh.vertices[3].position = Vec3(-1.0f, 1.0f, -1.0f);
    mesh.vertices[4].position = Vec3(-1.0f, -1.0f, 1.0f);
    mesh.vertices[5].position = Vec3(1.0f, -1.0f, 1.0f);
    mesh.vertices[6].position = Vec3(1.0f, 1.0f, 1.0f);
    mesh.vertices[7].position = Vec3(-1.0f, 1.0f, 1.0f);
    mesh.indices = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 4, 5, 0, 5, 1,
                    3, 2, 6, 3, 6, 7, 0, 3, 7, 0, 7, 4, 1, 5, 6, 1, 6, 2};
    mesh.bounds.min = Vec3(-1.0f, -1.0f, -1.0f);
    mesh.bounds.max = Vec3(1.0f, 1.0f, 1.0f);
    mesh.hasSkin = true;
    mesh.boneWeights.resize(mesh.vertices.size());
    mesh.skinInfluenceRanges.resize(mesh.vertices.size());
    for (std::uint32_t index = 0; index < mesh.vertices.size(); ++index) {
        mesh.boneWeights[index].weights = Vec4(static_cast<float>(index), 0.0f, 0.0f, 0.0f);
        const std::uint32_t first = static_cast<std::uint32_t>(mesh.skinInfluences.size());
        mesh.skinInfluences.push_back(asset::SkinInfluence{1.0f, index});
        mesh.skinInfluenceRanges[index] = asset::SkinInfluenceRange{first, 1};
    }
    mesh.morphTargets.resize(1);
    mesh.morphTargets[0].positionDeltas.resize(mesh.vertices.size());
    for (std::uint32_t index = 0; index < mesh.vertices.size(); ++index) {
        mesh.morphTargets[0].positionDeltas[index] = Vec3(static_cast<float>(index), 0.0f, 0.0f);
    }

    mesh.generateLightmapUVs();
    REQUIRE(mesh.hasUv1);
    REQUIRE(mesh.vertices.size() == 36);
    REQUIRE(mesh.boneWeights.size() == 36);
    REQUIRE(mesh.skinInfluenceRanges.size() == 36);
    REQUIRE(mesh.skinInfluences.size() == 36);
    REQUIRE(mesh.morphTargets[0].positionDeltas.size() == 36);
    CHECK(mesh.boneWeights[4].weights.x == 2.0f);
    CHECK(mesh.morphTargets[0].positionDeltas[4].x == 2.0f);
    CHECK(mesh.skinInfluences[mesh.skinInfluenceRanges[4].first].joint == 2);
}

TEST_CASE("EcsRenderSceneBridge appends assets registered after initialization") {
    ecs::World world;
    AssetRegistry assets;
    assets.addMesh("base", makeBridgeMesh(1));
    assets.addMaterial("base", asset::Material{});

    std::string error;
    EcsRenderSceneBridge bridge;
    REQUIRE(bridge.init(assets, nullptr, &error));
    REQUIRE(bridge.scene().materials.size() == 1);
    CHECK(bridge.scene().images.empty());

    asset::ImageAsset lateImage;
    lateImage.name = "late_image";
    assets.addImage("late_image", lateImage);
    asset::Material lateMaterial;
    lateMaterial.name = "late_material";
    lateMaterial.baseColorTexture.imageIndex = 0;
    const MaterialHandle lateMaterialHandle = assets.addMaterial("late_material", lateMaterial);
    const MeshHandle lateMeshHandle = assets.addMesh("late_mesh", makeBridgeMesh(1));

    InstanceGroup group;
    group.mesh = "late_mesh";
    group.material = "late_material";
    group.count = 1;
    group.isStatic = true;

    InstanceBlob blob;
    blob.count = 1;
    blob.transforms.push_back(translation(1.0f, 2.0f, 3.0f));
    REQUIRE(importInstanceGroup(world, assets, group, blob, lateMeshHandle, lateMaterialHandle,
                                &error));

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);
    REQUIRE(bridge.sync(assets, renderWorld, &error));
    CHECK(error.empty());
    CHECK(bridge.scene().images.size() == 1);
    REQUIRE(bridge.scene().materials.size() == 2);
    CHECK(bridge.scene().materials[1].name == "late_material");
    REQUIRE(bridge.scene().objects.size() == 1);
    const std::uint32_t meshView = bridge.findMeshView(
        lateMeshHandle.value, lateMaterialHandle.value, 0);
    REQUIRE(meshView != UINT32_MAX);
    CHECK(bridge.scene().objects[0].meshIndex == meshView);
    REQUIRE(bridge.scene().meshes[meshView].submeshes.size() == 1);
    CHECK(bridge.scene().meshes[meshView].submeshes[0].materialIndex ==
          lateMaterialHandle.value);
}

TEST_CASE("EcsRenderSceneBridge uploads APV L2 coefficients") {
    std::string error;
    ecs_lighting::ApvVolume volume = makeBridgeApvVolume();
    volume.header.shBands = 2;
    volume.header.flags = ecs_lighting::ApvFlagHasL2;
    for (ecs::SHCoefficients& sh : volume.probes) {
        sh.sh[3] = Vec4(0.11f, 0.12f, 0.13f, 0.14f);
        sh.sh[4] = Vec4(0.21f, 0.22f, 0.23f, 0.24f);
        sh.sh[5] = Vec4(0.31f, 0.32f, 0.33f, 0.34f);
        sh.sh[6] = Vec4(0.41f, 0.42f, 0.43f, 1.0f);
    }

    EcsRenderSceneBridge bridge;
    AssetRegistry assets;
    REQUIRE(bridge.init(assets, nullptr, &error));
    REQUIRE(bridge.setApvVolumes(std::vector<ecs_lighting::ApvVolume>{volume}, 1, &error));
    const render::RenderScene& scene = bridge.scene();
    REQUIRE(scene.apvVolumes.size() == 1);
    const render::ApvGpuVolume& gpu = scene.apvVolumes[0];
    CHECK(gpu.shBands == 2);
    REQUIRE(gpu.probes.size() == volume.probes.size());
    CHECK(gpu.probes[0][3].x == doctest::Approx(0.11f));
    CHECK(gpu.probes[0][4].w == doctest::Approx(0.24f));
    CHECK(gpu.probes[0][5].z == doctest::Approx(0.33f));
    CHECK(gpu.probes[0][6].y == doctest::Approx(0.42f));
}

TEST_CASE("EcsRenderSceneBridge uploads APV probe occlusion") {
    std::string error;
    ecs_lighting::ApvVolume volume = makeBridgeApvVolume();
    volume.header.flags |= ecs_lighting::ApvFlagHasProbeOcclusion;
    volume.probeOcclusion.assign(volume.probes.size(),
                                 Vec4(1.0f, 0.25f, 0.5f, 0.75f));

    EcsRenderSceneBridge bridge;
    AssetRegistry assets;
    REQUIRE(bridge.init(assets, nullptr, &error));
    REQUIRE(bridge.setApvVolumes(std::vector<ecs_lighting::ApvVolume>{volume}, 1,
                                 &error));
    const render::RenderScene& scene = bridge.scene();
    REQUIRE(scene.apvVolumes.size() == 1);
    const render::ApvGpuVolume& gpu = scene.apvVolumes[0];
    CHECK(gpu.probeOcclusion);
    REQUIRE(gpu.probeOcclusionValues.size() == volume.probes.size());
    CHECK(gpu.probeOcclusionValues[0].y == doctest::Approx(0.25f));
    CHECK(gpu.probeOcclusionValues[0].z == doctest::Approx(0.5f));
}

TEST_CASE("EcsRenderSceneBridge uploads streamed APV cell residency") {
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "ecs_graphics_bridge_apv.apv";
    std::string error;
    REQUIRE(ecs_lighting::writeApvVolume(path, makeBridgeApvVolume(), &error));

    ecs_lighting::ApvCellStreamer streamer(1);
    std::uint32_t volumeIndex = 0;
    REQUIRE(streamer.openVolume(
        ecs_lighting::ApvStreamingVolumeDesc{"bridge", path}, volumeIndex, &error));
    REQUIRE(streamer.requestCell(volumeIndex, 0, 1, &error));
    REQUIRE(waitForLoadedCell(streamer, volumeIndex, 0));

    EcsRenderSceneBridge bridge;
    AssetRegistry assets;
    REQUIRE(bridge.init(assets, nullptr, &error));
    REQUIRE(bridge.setApvStreamingVolumes(streamer, 1, &error));
    const render::RenderScene& scene = bridge.scene();
    REQUIRE(scene.apvVolumes.size() == 1);
    REQUIRE(scene.apvRevision == 1);
    const render::ApvGpuVolume& gpu = scene.apvVolumes[0];
    REQUIRE(gpu.cellResident.size() == 2);
    CHECK(gpu.cellResident[0] == 1);
    CHECK(gpu.cellResident[1] == 0);
    REQUIRE(gpu.probes.size() == 2 * ecs_lighting::kApvProbesPerBrick);
    CHECK(gpu.probes[0][0].w == doctest::Approx(0.2f));
    CHECK(gpu.probes[ecs_lighting::kApvProbesPerBrick][0].w == doctest::Approx(0.0f));
    CHECK(gpu.validity[0] == 255);
    CHECK(gpu.validity[ecs_lighting::kApvProbesPerBrick] == 0);

    REQUIRE(streamer.releaseCell(volumeIndex, 0, &error));
    REQUIRE(bridge.setApvStreamingVolumes(streamer, 2, &error));
    REQUIRE(scene.apvVolumes.size() == 1);
    CHECK(scene.apvVolumes[0].cellResident[0] == 0);
    CHECK(scene.apvVolumes[0].validity[0] == 0);
}
