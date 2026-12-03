#include "ecs_asset/apv_bake_input.h"
#include "ecs_lighting/apv.h"
#include "ecs_lighting/apv_bake.h"
#include "ecs_lighting/probes.h"

#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

using namespace hbg;
using namespace hbg::ecs_asset;
using namespace hbg::ecs_lighting;

namespace {

constexpr std::uint32_t kExpectedCubeTriangles = 12;

Mat4 translationMatrix(const float x, const float y, const float z) {
    Mat4 matrix = Mat4::identity();
    matrix.values[12] = x;
    matrix.values[13] = y;
    matrix.values[14] = z;
    return matrix;
}

std::filesystem::path testDirectory(const std::string& name) {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ecs_graphics_apv_bake_tests" / name;
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    return directory;
}

asset::Mesh makeCubeMesh() {
    asset::Mesh mesh;
    mesh.name = "cube";
    mesh.vertices.resize(8);
    mesh.vertices[0].position = Vec3(-1.0f, -1.0f, -1.0f);
    mesh.vertices[1].position = Vec3(1.0f, -1.0f, -1.0f);
    mesh.vertices[2].position = Vec3(1.0f, 1.0f, -1.0f);
    mesh.vertices[3].position = Vec3(-1.0f, 1.0f, -1.0f);
    mesh.vertices[4].position = Vec3(-1.0f, -1.0f, 1.0f);
    mesh.vertices[5].position = Vec3(1.0f, -1.0f, 1.0f);
    mesh.vertices[6].position = Vec3(1.0f, 1.0f, 1.0f);
    mesh.vertices[7].position = Vec3(-1.0f, 1.0f, 1.0f);
    mesh.indices = {0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5,
                    0, 5, 4, 3, 7, 6, 3, 6, 2, 0, 4, 7, 0, 7, 3,
                    1, 2, 6, 1, 6, 5};
    mesh.bounds.min = Vec3(-1.0f, -1.0f, -1.0f);
    mesh.bounds.max = Vec3(1.0f, 1.0f, 1.0f);
    return mesh;
}

asset::Mesh makePlaneMesh() {
    asset::Mesh mesh;
    mesh.name = "plane";
    mesh.vertices.resize(4);
    mesh.vertices[0].position = Vec3(-4.0f, 0.0f, -4.0f);
    mesh.vertices[1].position = Vec3(4.0f, 0.0f, -4.0f);
    mesh.vertices[2].position = Vec3(4.0f, 0.0f, 4.0f);
    mesh.vertices[3].position = Vec3(-4.0f, 0.0f, 4.0f);
    mesh.indices = {0, 1, 2, 0, 2, 3};
    mesh.bounds.min = Vec3(-4.0f, 0.0f, -4.0f);
    mesh.bounds.max = Vec3(4.0f, 0.0f, 4.0f);
    return mesh;
}

std::vector<ApvBakeTriangle> makeTriangles(const asset::Mesh& mesh, const Mat4& transform,
                                           const bool solid) {
    return makeApvMeshTriangles(mesh, transform, solid);
}

ApvBakeTriangle makeTriangle(const Vec3& a, const Vec3& b, const Vec3& c,
                             const bool solid = false) {
    ApvBakeTriangle triangle;
    triangle.a = a;
    triangle.b = b;
    triangle.c = c;
    triangle.solid = solid;
    return triangle;
}

ApvVolumeDesc makeDesc(const Vec3& min, const Vec3& max, const float minDistance,
                       const std::uint32_t levels) {
    ApvVolumeDesc desc;
    desc.name = "test";
    desc.min = min;
    desc.max = max;
    desc.minDistanceBetweenProbes = minDistance;
    desc.simplificationLevels = levels;
    desc.shBands = 1;
    desc.sky = ApvSkyMode::Baked;
    desc.bake.dilationDistance = 0.0f;
    desc.bake.virtualOffsetDistance = 0.0f;
    desc.bake.maxProbes = 500000;
    desc.bake.splitTriangleThreshold = 1;
    return desc;
}

std::array<std::int64_t, 3> probeKey(const Vec3& position, const float epsilon) {
    return {static_cast<std::int64_t>(std::llround(position.x / epsilon)),
            static_cast<std::int64_t>(std::llround(position.y / epsilon)),
            static_cast<std::int64_t>(std::llround(position.z / epsilon))};
}

Vec3 brickMinPosition(const ApvVolume& volume, const ApvCellDesc& cell,
                      const ApvBrick& brick) {
    const float brickSize0 = 3.0f * volume.header.minDistanceBetweenProbes;
    const float cellSize =
        brickSize0 * static_cast<float>(std::pow(3.0f, volume.header.simplificationLevels));
    return Vec3(volume.header.min.x + static_cast<float>(cell.coord[0]) * cellSize +
                    static_cast<float>(brick.position[0]) * brickSize0,
                volume.header.min.y + static_cast<float>(cell.coord[1]) * cellSize +
                    static_cast<float>(brick.position[1]) * brickSize0,
                volume.header.min.z + static_cast<float>(cell.coord[2]) * cellSize +
                    static_cast<float>(brick.position[2]) * brickSize0);
}

struct UniqueProbeSample {
    Vec3 position;
    ecs::SHCoefficients sh;
    std::uint8_t validity = 0;
};

std::vector<UniqueProbeSample> uniqueProbeSamples(const ApvVolume& volume) {
    std::map<std::array<std::int64_t, 3>, std::size_t> seen;
    std::vector<UniqueProbeSample> samples;
    for (const ApvCellDesc& cell : volume.cells) {
        for (std::uint32_t localBrick = 0; localBrick < cell.brickCount; ++localBrick) {
            const std::uint32_t brickIndex = cell.brickStart + localBrick;
            const ApvBrick& brick = volume.bricks[brickIndex];
            const float span = 3.0f * volume.header.minDistanceBetweenProbes *
                               static_cast<float>(std::pow(
                                   3.0f, static_cast<float>(brick.subdivisionLevel)));
            const float spacing = span / 3.0f;
            const Vec3 origin = brickMinPosition(volume, cell, brick);
            for (std::uint32_t z = 0; z < kApvProbesPerBrickAxis; ++z) {
                for (std::uint32_t y = 0; y < kApvProbesPerBrickAxis; ++y) {
                    for (std::uint32_t x = 0; x < kApvProbesPerBrickAxis; ++x) {
                        const Vec3 position(
                            origin.x + static_cast<float>(x) * spacing,
                            origin.y + static_cast<float>(y) * spacing,
                            origin.z + static_cast<float>(z) * spacing);
                        const auto key = probeKey(position, 1.0e-3f);
                        if (seen.find(key) != seen.end()) {
                            continue;
                        }
                        const std::uint32_t probeIndex =
                            brickIndex * kApvProbesPerBrick +
                            x + kApvProbesPerBrickAxis *
                                    (y + kApvProbesPerBrickAxis * z);
                        seen.emplace(key, samples.size());
                        samples.push_back(UniqueProbeSample{
                            position, volume.probes[probeIndex],
                            volume.validity[probeIndex]});
                    }
                }
            }
        }
    }
    return samples;
}

float probeVariation(const std::vector<UniqueProbeSample>& samples,
                     const float maxDistance) {
    float total = 0.0f;
    const Vec3 normal(0.0f, 1.0f, 0.0f);
    for (std::size_t first = 0; first < samples.size(); ++first) {
        if (samples[first].validity == 0) {
            continue;
        }
        const Vec3 a = evaluateSH9(samples[first].sh, normal);
        for (std::size_t second = first + 1; second < samples.size(); ++second) {
            if (samples[second].validity == 0 ||
                length(samples[second].position - samples[first].position) >
                    maxDistance) {
                continue;
            }
            const Vec3 b = evaluateSH9(samples[second].sh, normal);
            total += std::fabs(a.x - b.x) + std::fabs(a.y - b.y) +
                     std::fabs(a.z - b.z);
        }
    }
    return total;
}

std::vector<std::uint8_t> readBytes(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::vector<std::uint8_t>(std::istreambuf_iterator<char>(file),
                                     std::istreambuf_iterator<char>());
}

void writeIdentityBlob(const std::filesystem::path& path) {
    std::ofstream file(path, std::ios::binary);
    const std::uint32_t magic = 0x49534345u;
    const std::uint32_t version = 1;
    const std::uint32_t count = 1;
    const std::uint32_t stride = sizeof(float) * 16u;
    const std::uint32_t flags = 0;
    file.write(reinterpret_cast<const char*>(&magic), sizeof(magic));
    file.write(reinterpret_cast<const char*>(&version), sizeof(version));
    file.write(reinterpret_cast<const char*>(&count), sizeof(count));
    file.write(reinterpret_cast<const char*>(&stride), sizeof(stride));
    file.write(reinterpret_cast<const char*>(&flags), sizeof(flags));
    const Mat4 transform = Mat4::identity();
    file.write(reinterpret_cast<const char*>(transform.values.data()), stride);
}

} // namespace

TEST_CASE("APV bake BVH box and open plane") {
    const asset::Mesh cube = makeCubeMesh();
    ApvBvh bvh;
    bvh.build(makeTriangles(cube, Mat4::identity(), true));

    CHECK(bvh.triangleCount() == kExpectedCubeTriangles);
    CHECK(bvh.solidTriangleCount() == kExpectedCubeTriangles);
    CHECK(bvh.pointInside(Vec3(0.0f, 0.0f, 0.0f)));
    CHECK_FALSE(bvh.pointInside(Vec3(3.0f, 0.0f, 0.0f)));
    CHECK(bvh.distanceToSurface(Vec3(0.0f, 0.0f, 0.0f)) == doctest::Approx(1.0f));

    Bounds nearBounds{};
    nearBounds.expand(Vec3(-1.5f, -1.5f, -1.5f));
    nearBounds.expand(Vec3(-0.5f, -0.5f, -0.5f));
    CHECK(bvh.intersects(nearBounds));

    Bounds farBounds{};
    farBounds.expand(Vec3(5.0f, 5.0f, 5.0f));
    farBounds.expand(Vec3(6.0f, 6.0f, 6.0f));
    CHECK_FALSE(bvh.intersects(farBounds));

    const asset::Mesh plane = makePlaneMesh();
    ApvBvh planeBvh;
    planeBvh.build(makeTriangles(plane, Mat4::identity(), false));
    CHECK_FALSE(planeBvh.pointInside(Vec3(0.0f, 1.0f, 0.0f)));
    CHECK_FALSE(planeBvh.pointInside(Vec3(0.0f, -1.0f, 0.0f)));
    CHECK(planeBvh.distanceToSurface(Vec3(0.0f, 0.0f, 0.0f)) == doctest::Approx(0.0f));
}

TEST_CASE("APV bake mesh triangle input and static group collection") {
    const asset::Mesh cube = makeCubeMesh();
    CHECK(isApvMeshClosed(cube));
    CHECK_FALSE(isApvMeshClosed(makePlaneMesh()));

    const std::vector<ApvBakeTriangle> transformed =
        makeTriangles(cube, translationMatrix(5.0f, 0.0f, 0.0f), true);
    REQUIRE(transformed.size() == kExpectedCubeTriangles);
    Bounds bounds{};
    for (const ApvBakeTriangle& triangle : transformed) {
        bounds.expand(triangle.a);
        bounds.expand(triangle.b);
        bounds.expand(triangle.c);
    }
    CHECK(bounds.min.x == doctest::Approx(4.0f));
    CHECK(bounds.max.x == doctest::Approx(6.0f));

    const std::filesystem::path directory = testDirectory("scene");
    writeIdentityBlob(directory / "cube.transforms");
    EcsSidecar sidecar;
    InstanceGroup staticGroup;
    staticGroup.name = "static_cube";
    staticGroup.mesh = "cube";
    staticGroup.material = "default";
    staticGroup.count = 1;
    staticGroup.transforms = "cube.transforms";
    staticGroup.isStatic = true;
    sidecar.instanceGroups.push_back(staticGroup);
    InstanceGroup dynamicGroup = staticGroup;
    dynamicGroup.name = "dynamic_cube";
    dynamicGroup.isStatic = false;
    sidecar.instanceGroups.push_back(dynamicGroup);

    std::vector<ApvStaticMeshSource> meshes;
    meshes.push_back(ApvStaticMeshSource{"cube", &cube, true});
    std::vector<ApvBakeTriangle> collected;
    ApvSceneGeometryStats stats;
    std::vector<std::string> warnings;
    std::string error;
    REQUIRE(collectApvStaticGroupTriangles(sidecar, directory / "scene.hdrp.json", meshes,
                                           collected, &stats, &warnings, &error));
    CHECK(error.empty());
    CHECK(stats.staticGroups == 1);
    CHECK(stats.instances == 1);
    CHECK(stats.skippedDynamicGroups == 1);
    CHECK(collected.size() == kExpectedCubeTriangles);

    ApvBvh bvh;
    bvh.build(collected);
    CHECK(bvh.pointInside(Vec3(0.0f, 0.0f, 0.0f)));
}

TEST_CASE("APV bake empty volume writes constant SH") {
    const ApvVolumeDesc desc =
        makeDesc(Vec3(-2.0f, -2.0f, -2.0f), Vec3(2.0f, 2.0f, 2.0f), 1.0f, 2);
    const ApvBvh emptyBvh;
    ApvBakeResult result;
    std::string error;
    REQUIRE(bakeApvPlacement(desc, emptyBvh, Vec3(0.3f, 0.4f, 0.5f), result, &error));
    CHECK(error.empty());
    CHECK(result.stats.cells == 1);
    CHECK(result.stats.bricks == 1);
    CHECK(result.stats.probes == kApvProbesPerBrick);
    CHECK(result.stats.uniqueProbes == kApvProbesPerBrick);
    CHECK(result.stats.validProbes == kApvProbesPerBrick);
    CHECK(result.stats.invalidProbes == 0);
    CHECK(validateApvVolume(result.volume, &error));

    ecs::SHCoefficients sampled;
    REQUIRE(sampleApvVolumeSH(result.volume, Vec3(0.0f, 0.0f, 0.0f), sampled, &error));
    const Vec3 color = evaluateSH9(sampled, Vec3(0.3f, 0.2f, 1.0f));
    CHECK(color.x == doctest::Approx(0.3f));
    CHECK(color.y == doctest::Approx(0.4f));
    CHECK(color.z == doctest::Approx(0.5f));
}

TEST_CASE("APV bake adaptive placement keeps coverage and shared probes") {
    const ApvVolumeDesc desc =
        makeDesc(Vec3(-3.0f, -3.0f, -3.0f), Vec3(3.0f, 3.0f, 3.0f), 1.0f, 2);
    const asset::Mesh plane = makePlaneMesh();
    ApvBvh bvh;
    bvh.build(makeTriangles(plane, Mat4::identity(), false));

    ApvBakeResult result;
    std::string error;
    REQUIRE(bakeApvPlacement(desc, bvh, Vec3(0.25f, 0.5f, 0.75f), result, &error));
    CHECK(error.empty());
    REQUIRE(validateApvVolume(result.volume, &error));
    CHECK(result.stats.bricks > 1);
    CHECK(result.stats.probes == result.stats.bricks * kApvProbesPerBrick);
    CHECK(result.stats.sharedProbeSlots > 0);
    CHECK(result.stats.validProbes + result.stats.invalidProbes ==
          result.stats.uniqueProbes);

    bool hasLevelZero = false;
    bool hasCoarserLevel = false;
    for (const ApvBrick& brick : result.volume.bricks) {
        hasLevelZero = hasLevelZero || brick.subdivisionLevel == 0;
        hasCoarserLevel = hasCoarserLevel || brick.subdivisionLevel > 0;
    }
    CHECK(hasLevelZero);
    CHECK(hasCoarserLevel);

    const float epsilon = 1.0e-3f;
    std::map<std::array<std::int64_t, 3>, std::uint8_t> seenValidity;
    bool foundShared = false;
    for (const ApvCellDesc& cell : result.volume.cells) {
        for (std::uint32_t localBrick = 0; localBrick < cell.brickCount; ++localBrick) {
            const std::uint32_t brickIndex = cell.brickStart + localBrick;
            const ApvBrick& brick = result.volume.bricks[brickIndex];
            const float span =
                3.0f * desc.minDistanceBetweenProbes *
                static_cast<float>(std::pow(3.0f, brick.subdivisionLevel));
            const float spacing = span / 3.0f;
            const Vec3 origin = brickMinPosition(result.volume, cell, brick);
            for (std::uint32_t z = 0; z < kApvProbesPerBrickAxis; ++z) {
                for (std::uint32_t y = 0; y < kApvProbesPerBrickAxis; ++y) {
                    for (std::uint32_t x = 0; x < kApvProbesPerBrickAxis; ++x) {
                        const Vec3 position(origin.x + static_cast<float>(x) * spacing,
                                            origin.y + static_cast<float>(y) * spacing,
                                            origin.z + static_cast<float>(z) * spacing);
                        const auto key = probeKey(position, epsilon);
                        const std::uint32_t probeIndex =
                            brickIndex * kApvProbesPerBrick +
                            x + 4u * (y + 4u * z);
                        const std::uint8_t validity = result.volume.validity[probeIndex];
                        const auto [it, inserted] = seenValidity.emplace(key, validity);
                        if (!inserted) {
                            CHECK(it->second == validity);
                            foundShared = true;
                        }
                    }
                }
            }
        }
    }
    CHECK(foundShared);
}

TEST_CASE("APV bake solid interior invalidity and dilation") {
    ApvVolumeDesc desc =
        makeDesc(Vec3(-2.0f, -2.0f, -2.0f), Vec3(2.0f, 2.0f, 2.0f), 1.0f, 2);
    const asset::Mesh cube = makeCubeMesh();
    ApvBvh bvh;
    bvh.build(makeTriangles(cube, Mat4::identity(), true));

    ApvBakeResult invalidResult;
    std::string error;
    REQUIRE(bakeApvPlacement(desc, bvh, Vec3(0.2f, 0.4f, 0.6f), invalidResult, &error));
    REQUIRE(validateApvVolume(invalidResult.volume, &error));
    CHECK(invalidResult.stats.invalidProbes > 0);

    desc.bake.dilationDistance = 2.0f;
    ApvBakeResult result;
    REQUIRE(bakeApvPlacement(desc, bvh, Vec3(0.2f, 0.4f, 0.6f), result, &error));
    REQUIRE(validateApvVolume(result.volume, &error));
    CHECK(result.stats.dilatedProbes > 0);
    CHECK(result.stats.validProbes + result.stats.invalidProbes ==
          result.stats.uniqueProbes);
    bool foundDilatedValidity = false;
    for (const std::uint8_t validity : result.volume.validity) {
        foundDilatedValidity = foundDilatedValidity || validity == 32;
    }
    CHECK(foundDilatedValidity);
    CHECK(result.volume.support.empty());
}

TEST_CASE("APV bake virtual offsets produce support data") {
    ApvVolumeDesc desc =
        makeDesc(Vec3(-2.0f, -2.0f, -2.0f), Vec3(2.0f, 2.0f, 2.0f), 1.0f, 2);
    desc.bake.virtualOffsetDistance = 1.5f;
    const asset::Mesh cube = makeCubeMesh();
    ApvBvh bvh;
    bvh.build(makeTriangles(cube, Mat4::identity(), true));

    ApvBakeResult result;
    std::string error;
    REQUIRE(bakeApvPlacement(desc, bvh, Vec3(0.1f, 0.2f, 0.3f), result, &error));
    REQUIRE(validateApvVolume(result.volume, &error));
    CHECK(result.stats.offsetProbes > 0);
    REQUIRE(result.volume.support.size() == result.volume.probes.size());
    CHECK((result.volume.header.flags & ApvFlagHasVirtualOffsets) != 0);
    bool foundOffset = false;
    for (const Vec3& support : result.volume.support) {
        foundOffset = foundOffset || length(support) > 0.0f;
    }
    CHECK(foundOffset);
}

TEST_CASE("APV bake stores four-light probe occlusion by channel") {
    const ApvVolumeDesc desc =
        makeDesc(Vec3(-2.0f, 0.0f, -2.0f), Vec3(2.0f, 2.0f, 2.0f), 1.0f, 2);
    ApvVolumeDesc occlusionDesc = desc;
    occlusionDesc.bake.probeOcclusion = true;
    occlusionDesc.bake.samplesPerProbe = 1;
    occlusionDesc.bake.indirectBounces = 1;
    occlusionDesc.bake.dilationDistance = 0.0f;

    ApvBvh bvh;
    bvh.build({makeTriangle(Vec3(-10.0f, -10.0f, 0.0f),
                            Vec3(10.0f, -10.0f, 0.0f),
                            Vec3(-10.0f, 10.0f, 0.0f), true),
               makeTriangle(Vec3(10.0f, -10.0f, 0.0f),
                            Vec3(10.0f, 10.0f, 0.0f),
                            Vec3(-10.0f, 10.0f, 0.0f), true)});

    ApvBakeLighting lighting;
    lighting.environment.enabled = false;
    ApvBakeLight light;
    light.type = ApvBakeLightType::Directional;
    light.occlusionMaskChannel = 1;
    lighting.lights.push_back(light);

    ApvBakeResult result;
    std::string error;
    REQUIRE(bakeApvVolume(occlusionDesc, bvh, lighting, result, &error));
    CHECK(validateApvVolume(result.volume, &error));
    CHECK((result.volume.header.flags & ApvFlagHasProbeOcclusion) != 0);
    CHECK(result.stats.probeOcclusionProbes > 0);
    CHECK(result.stats.probeOcclusionRays > 0);
    REQUIRE(result.volume.probeOcclusion.size() == result.volume.probes.size());

    bool sawOccluded = false;
    bool sawVisible = false;
    for (std::size_t probe = 0; probe < result.volume.probeOcclusion.size(); ++probe) {
        if (result.volume.validity[probe] == 0) {
            continue;
        }
        const Vec4& value = result.volume.probeOcclusion[probe];
        CHECK(value.x == doctest::Approx(1.0f));
        CHECK(value.z == doctest::Approx(1.0f));
        CHECK(value.w == doctest::Approx(1.0f));
        sawOccluded = sawOccluded || value.y < 0.01f;
        sawVisible = sawVisible || value.y > 0.99f;
    }
    CHECK(sawOccluded);
    CHECK(sawVisible);

    const std::filesystem::path path =
        testDirectory("occlusion") / "probe_occlusion.apv";
    REQUIRE(writeApvVolume(path, result.volume, &error));
    ApvVolume loaded;
    REQUIRE(loadApvVolume(path, loaded, &error));
    REQUIRE(loaded.probeOcclusion.size() == result.volume.probeOcclusion.size());
    CHECK(loaded.probeOcclusion.front().y ==
          doctest::Approx(result.volume.probeOcclusion.front().y).epsilon(0.01f));
}

TEST_CASE("APV bake respects maxProbes budget") {
    const ApvVolumeDesc desc =
        makeDesc(Vec3(-2.0f, -2.0f, -2.0f), Vec3(2.0f, 2.0f, 2.0f), 1.0f, 2);
    ApvVolumeDesc limited = desc;
    limited.bake.maxProbes = kApvProbesPerBrick;
    const asset::Mesh plane = makePlaneMesh();
    ApvBvh bvh;
    bvh.build(makeTriangles(plane, Mat4::identity(), false));

    ApvBakeResult result;
    std::string error;
    REQUIRE(bakeApvPlacement(limited, bvh, Vec3(0.5f, 0.5f, 0.5f), result, &error));
    REQUIRE(validateApvVolume(result.volume, &error));
    CHECK(result.stats.budgetLimited);
    CHECK_FALSE(result.stats.rootBudgetExceeded);
    CHECK(result.stats.probes == kApvProbesPerBrick);

    ApvVolumeDesc tooSmall = desc;
    tooSmall.bake.maxProbes = kApvProbesPerBrick - 1;
    ApvBakeResult smallResult;
    REQUIRE(bakeApvPlacement(tooSmall, bvh, Vec3(0.5f, 0.5f, 0.5f), smallResult, &error));
    REQUIRE(validateApvVolume(smallResult.volume, &error));
    CHECK(smallResult.stats.rootBudgetExceeded);
    CHECK(smallResult.stats.probes == kApvProbesPerBrick);
}

TEST_CASE("APV bake denoise preserves constant SH and reports work") {
    const ApvVolumeDesc desc =
        makeDesc(Vec3(-2.0f, -2.0f, -2.0f), Vec3(2.0f, 2.0f, 2.0f), 1.0f, 2);
    ApvBakeResult baseline;
    ApvBakeResult denoised;
    std::string error;
    REQUIRE(bakeApvPlacement(desc, ApvBvh{}, Vec3(0.3f, 0.4f, 0.5f), baseline, &error));
    ApvVolumeDesc denoiseDesc = desc;
    denoiseDesc.bake.denoiseIterations = 2;
    denoiseDesc.bake.denoiseDistance = 10.0f;
    denoiseDesc.bake.denoiseStrength = 0.75f;
    REQUIRE(bakeApvPlacement(denoiseDesc, ApvBvh{}, Vec3(0.3f, 0.4f, 0.5f), denoised,
                             &error));
    REQUIRE(validateApvVolume(denoised.volume, &error));
    CHECK(denoised.stats.denoisedProbes == denoised.stats.validProbes);
    CHECK(denoised.stats.denoiseSamples > 0);
    REQUIRE(denoised.volume.probes.size() == baseline.volume.probes.size());
    for (std::size_t probe = 0; probe < denoised.volume.probes.size(); ++probe) {
        for (std::size_t coefficient = 0;
             coefficient < denoised.volume.probes[probe].sh.size(); ++coefficient) {
            const Vec4& a = denoised.volume.probes[probe].sh[coefficient];
            const Vec4& b = baseline.volume.probes[probe].sh[coefficient];
            CHECK(a.x == doctest::Approx(b.x).epsilon(1.0e-5f));
            CHECK(a.y == doctest::Approx(b.y).epsilon(1.0e-5f));
            CHECK(a.z == doctest::Approx(b.z).epsilon(1.0e-5f));
            CHECK(a.w == doctest::Approx(b.w).epsilon(1.0e-5f));
        }
    }
}

TEST_CASE("APV bake denoise reduces probe variation near geometry") {
    ApvVolumeDesc desc =
        makeDesc(Vec3(-2.0f, -2.0f, -2.0f), Vec3(2.0f, 2.0f, 2.0f), 1.0f, 2);
    desc.bake.samplesPerProbe = 16;
    desc.bake.indirectBounces = 1;
    desc.bake.dilationDistance = 0.0f;
    const asset::Mesh cube = makeCubeMesh();
    ApvBvh bvh;
    bvh.build(makeTriangles(cube, Mat4::identity(), true));

    ApvBakeLighting lighting;
    lighting.environment.enabled = false;
    ApvBakeLight light;
    light.type = ApvBakeLightType::Point;
    light.world = translationMatrix(0.0f, 3.0f, 0.0f);
    light.intensity = 8.0f;
    light.range = 10.0f;
    lighting.lights.push_back(light);

    ApvBakeResult baseline;
    ApvBakeResult denoised;
    std::string error;
    REQUIRE(bakeApvVolume(desc, bvh, lighting, baseline, &error));
    ApvVolumeDesc denoiseDesc = desc;
    denoiseDesc.bake.denoiseIterations = 2;
    denoiseDesc.bake.denoiseDistance = 2.0f;
    denoiseDesc.bake.denoiseStrength = 1.0f;
    REQUIRE(bakeApvVolume(denoiseDesc, bvh, lighting, denoised, &error));
    REQUIRE(validateApvVolume(denoised.volume, &error));
    CHECK(denoised.stats.denoisedProbes > 0);
    CHECK(denoised.stats.denoiseSamples > 0);
    CHECK(denoised.volume.probes != baseline.volume.probes);
    const float before = probeVariation(uniqueProbeSamples(baseline.volume), 2.0f);
    const float after = probeVariation(uniqueProbeSamples(denoised.volume), 2.0f);
    CHECK(before > 0.0f);
    CHECK(after < before);
}

TEST_CASE("APV bake is deterministic and serializes") {
    const ApvVolumeDesc desc =
        makeDesc(Vec3(-3.0f, -3.0f, -3.0f), Vec3(3.0f, 3.0f, 3.0f), 1.0f, 2);
    const asset::Mesh plane = makePlaneMesh();
    ApvBvh bvh;
    bvh.build(makeTriangles(plane, Mat4::identity(), false));

    ApvBakeResult first;
    ApvBakeResult second;
    std::string error;
    REQUIRE(bakeApvPlacement(desc, bvh, Vec3(0.4f, 0.5f, 0.6f), first, &error));
    REQUIRE(bakeApvPlacement(desc, bvh, Vec3(0.4f, 0.5f, 0.6f), second, &error));
    CHECK(first.volume.header.cellCount == second.volume.header.cellCount);
    REQUIRE(first.volume.bricks.size() == second.volume.bricks.size());
    for (std::size_t index = 0; index < first.volume.bricks.size(); ++index) {
        CHECK(first.volume.bricks[index].position[0] ==
              second.volume.bricks[index].position[0]);
        CHECK(first.volume.bricks[index].position[1] ==
              second.volume.bricks[index].position[1]);
        CHECK(first.volume.bricks[index].position[2] ==
              second.volume.bricks[index].position[2]);
        CHECK(first.volume.bricks[index].subdivisionLevel ==
              second.volume.bricks[index].subdivisionLevel);
    }
    CHECK(first.volume.probes == second.volume.probes);
    CHECK(first.volume.validity == second.volume.validity);

    const std::filesystem::path directory = testDirectory("determinism");
    const std::filesystem::path firstPath = directory / "first.apv";
    const std::filesystem::path secondPath = directory / "second.apv";
    REQUIRE(writeApvVolume(firstPath, first.volume, &error));
    REQUIRE(writeApvVolume(secondPath, second.volume, &error));
    CHECK(readBytes(firstPath) == readBytes(secondPath));

    ApvVolume loaded;
    REQUIRE(loadApvVolume(firstPath, loaded, &error));
    REQUIRE(validateApvVolumeDesc(desc, loaded, &error));
    CHECK(validateApvVolume(loaded, &error));
    CHECK(loaded.header.contentHash != 0);
}
