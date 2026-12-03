#include "ecs_asset/asset_registry.h"
#include "ecs_asset/scene_importer.h"
#include "ecs_asset/sidecar.h"
#include "ecs/world.h"
#include "ecs_lighting/apv.h"
#include "ecs_lighting/probes.h"

#include <doctest/doctest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

using namespace hbg;
using namespace hbg::ecs_asset;
using namespace hbg::ecs_lighting;

namespace {

std::filesystem::path fixtureDirectory() {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ecs_graphics_apv_tests";
    std::error_code error;
    std::filesystem::create_directories(directory, error);
    return directory;
}

std::filesystem::path fixturePath(const std::string& name) {
    return fixtureDirectory() / name;
}

void fillConstantProbes(ApvVolume& volume, Vec3 color) {
    const std::size_t probeCount =
        volume.bricks.size() * static_cast<std::size_t>(kApvProbesPerBrick);
    volume.probes.assign(probeCount, makeConstantSH(color));
    volume.validity.assign(probeCount, 255);
}

ApvVolume makeRootVolume(Vec3 color) {
    ApvVolume volume;
    volume.header.shBands = 1;
    volume.header.simplificationLevels = 2;
    volume.header.minDistanceBetweenProbes = 1.0f;
    volume.header.min = Vec3(0.0f, 0.0f, 0.0f);
    volume.header.cellCounts[0] = 1;
    volume.header.cellCounts[1] = 1;
    volume.header.cellCounts[2] = 1;
    volume.header.cellCount = 1;
    volume.header.brickCount = 1;
    volume.header.probeCount = kApvProbesPerBrick;

    ApvCellDesc cell;
    cell.coord[0] = 0;
    cell.coord[1] = 0;
    cell.coord[2] = 0;
    cell.brickStart = 0;
    cell.brickCount = 1;
    volume.cells.push_back(cell);

    ApvBrick brick;
    brick.position[0] = 0;
    brick.position[1] = 0;
    brick.position[2] = 0;
    brick.subdivisionLevel = 2;
    volume.bricks.push_back(brick);
    fillConstantProbes(volume, color);
    return volume;
}

ApvVolume makeGradientRootVolume() {
    ApvVolume volume = makeRootVolume(Vec3(0.0f, 0.0f, 0.0f));
    for (std::uint32_t z = 0; z < 4; ++z) {
        for (std::uint32_t y = 0; y < 4; ++y) {
            for (std::uint32_t x = 0; x < 4; ++x) {
                const std::uint32_t index = x + 4u * (y + 4u * z);
                volume.probes[index] = makeConstantSH(
                    Vec3(static_cast<float>(x), 0.0f, 0.0f));
            }
        }
    }
    return volume;
}

ApvVolume makeTwoCellVolume(Vec3 first, Vec3 second) {
    ApvVolume volume;
    volume.header.shBands = 1;
    volume.header.simplificationLevels = 2;
    volume.header.minDistanceBetweenProbes = 1.0f;
    volume.header.min = Vec3(0.0f, 0.0f, 0.0f);
    volume.header.cellCounts[0] = 2;
    volume.header.cellCounts[1] = 1;
    volume.header.cellCounts[2] = 1;
    volume.header.cellCount = 2;
    volume.header.brickCount = 2;
    volume.header.probeCount = 2 * kApvProbesPerBrick;

    for (std::uint32_t cellIndex = 0; cellIndex < 2; ++cellIndex) {
        ApvCellDesc cell;
        cell.coord[0] = static_cast<std::int32_t>(cellIndex);
        cell.coord[1] = 0;
        cell.coord[2] = 0;
        cell.brickStart = cellIndex;
        cell.brickCount = 1;
        volume.cells.push_back(cell);

        ApvBrick brick;
        brick.position[0] = 0;
        brick.position[1] = 0;
        brick.position[2] = 0;
        brick.subdivisionLevel = 2;
        volume.bricks.push_back(brick);
    }
    volume.probes.resize(volume.header.probeCount);
    volume.validity.assign(volume.header.probeCount, 255);
    for (std::uint32_t probe = 0; probe < kApvProbesPerBrick; ++probe) {
        volume.probes[probe] = makeConstantSH(first);
        volume.probes[kApvProbesPerBrick + probe] = makeConstantSH(second);
    }
    return volume;
}

ApvVolume makeSubdividedVolume() {
    ApvVolume volume;
    volume.header.shBands = 1;
    volume.header.simplificationLevels = 2;
    volume.header.minDistanceBetweenProbes = 1.0f;
    volume.header.min = Vec3(0.0f, 0.0f, 0.0f);
    volume.header.cellCounts[0] = 1;
    volume.header.cellCounts[1] = 1;
    volume.header.cellCounts[2] = 1;
    volume.header.cellCount = 1;
    volume.header.brickCount = 27;
    volume.header.probeCount = 27 * kApvProbesPerBrick;

    ApvCellDesc cell;
    cell.coord[0] = 0;
    cell.coord[1] = 0;
    cell.coord[2] = 0;
    cell.brickStart = 0;
    cell.brickCount = 27;
    volume.cells.push_back(cell);

    for (std::int32_t z = 0; z < 3; ++z) {
        for (std::int32_t y = 0; y < 3; ++y) {
            for (std::int32_t x = 0; x < 3; ++x) {
                ApvBrick brick;
                brick.position[0] = x * 3;
                brick.position[1] = y * 3;
                brick.position[2] = z * 3;
                brick.subdivisionLevel = 1;
                volume.bricks.push_back(brick);
            }
        }
    }
    volume.probes.resize(volume.header.probeCount);
    volume.validity.assign(volume.header.probeCount, 255);
    for (std::size_t brickIndex = 0; brickIndex < volume.bricks.size(); ++brickIndex) {
        const std::int32_t x = volume.bricks[brickIndex].position[0] / 3;
        const Vec3 color(static_cast<float>(x), 0.0f, 0.0f);
        for (std::uint32_t probe = 0; probe < kApvProbesPerBrick; ++probe) {
            volume.probes[brickIndex * kApvProbesPerBrick + probe] =
                makeConstantSH(color);
        }
    }
    return volume;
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

Mat4 translation(float x, float y, float z) {
    Mat4 matrix = Mat4::identity();
    matrix.values[12] = x;
    matrix.values[13] = y;
    matrix.values[14] = z;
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

void writeSidecar(const std::filesystem::path& path, const std::string& contents) {
    std::ofstream file(path, std::ios::binary);
    file << contents;
}

void updateApvHash(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    REQUIRE(input.good());
    const std::streamoff end = input.tellg();
    REQUIRE(end >= 0);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(end));
    input.seekg(0);
    REQUIRE(input.read(reinterpret_cast<char*>(bytes.data()),
                       static_cast<std::streamsize>(bytes.size())));
    const std::uint64_t hash = computeApvContentHash(bytes.data(), bytes.size());

    std::fstream output(path, std::ios::binary | std::ios::in | std::ios::out);
    REQUIRE(output.good());
    output.seekp(static_cast<std::streamoff>(offsetof(ApvHeader, contentHash)));
    output.write(reinterpret_cast<const char*>(&hash), sizeof(hash));
    REQUIRE(output.good());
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

bool waitForApvCell(ApvCellStreamer& streamer, const std::uint32_t volumeIndex,
                    const std::uint32_t cellIndex) {
    for (int attempt = 0; attempt < 2000; ++attempt) {
        std::string error;
        streamer.poll(&error);
        if (streamer.cellState(volumeIndex, cellIndex) != ApvCellState::Loading) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

} // namespace

TEST_CASE("APV header layout matches the on-disk format") {
    CHECK(sizeof(ApvHeader) == 128);
    CHECK(sizeof(ApvCellDesc) == 32);
    CHECK(sizeof(ApvBrick) == 16);
    CHECK(kApvMagic == 0x56504148u);
}

TEST_CASE("APV round-trips constant SH and validates") {
    const std::filesystem::path path = fixturePath("constant.apv");
    const Vec3 color(0.2f, 0.4f, 0.6f);
    const ApvVolume volume = makeRootVolume(color);

    std::string error;
    REQUIRE(writeApvVolume(path, volume, &error));
    CHECK(error.empty());

    ApvVolume loaded;
    REQUIRE(loadApvVolume(path, loaded, &error));
    CHECK(error.empty());
    REQUIRE(validateApvVolume(loaded, &error));
    CHECK(loaded.header.contentHash != 0);
    REQUIRE(loaded.cells.size() == 1);
    REQUIRE(loaded.bricks.size() == 1);
    REQUIRE(loaded.probes.size() == 64);

    ecs::SHCoefficients sh;
    REQUIRE(sampleApvVolumeSH(loaded, Vec3(4.5f, 4.5f, 4.5f), sh, &error));
    CHECK(sh.sh[0].w == doctest::Approx(color.x));
    CHECK(sh.sh[1].w == doctest::Approx(color.y));
    CHECK(sh.sh[2].w == doctest::Approx(color.z));
}

TEST_CASE("APV round-trips sky occlusion data") {
    const std::filesystem::path path = fixturePath("sky_occlusion.apv");
    ApvVolume volume = makeRootVolume(Vec3(0.2f, 0.4f, 0.6f));
    volume.skyOcclusion.assign(kApvProbesPerBrick, Vec4(0.5f, 0.1f, 0.25f, -0.05f));

    std::string error;
    REQUIRE(writeApvVolume(path, volume, &error));
    ApvVolume loaded;
    REQUIRE(loadApvVolume(path, loaded, &error));
    CHECK((loaded.header.flags & ApvFlagHasSkyOcclusion) != 0);
    REQUIRE(loaded.skyOcclusion.size() == kApvProbesPerBrick);
    CHECK(loaded.skyOcclusion[0].x == doctest::Approx(0.5f));
    CHECK(loaded.skyOcclusion[0].y == doctest::Approx(0.1f));
    CHECK(loaded.skyOcclusion[0].z == doctest::Approx(0.25f));
    CHECK(loaded.skyOcclusion[0].w == doctest::Approx(-0.05f));
}

TEST_CASE("APV round-trips four-channel probe occlusion data") {
    const std::filesystem::path path = fixturePath("probe_occlusion.apv");
    ApvVolume volume = makeRootVolume(Vec3(0.2f, 0.4f, 0.6f));
    volume.probeOcclusion.assign(kApvProbesPerBrick, Vec4(1.0f, 0.5f, 0.25f, 0.0f));
    volume.probeOcclusion[1] = Vec4(0.1f, 0.2f, 0.3f, 0.4f);

    std::string error;
    REQUIRE(writeApvVolume(path, volume, &error));
    ApvVolume loaded;
    REQUIRE(loadApvVolume(path, loaded, &error));
    CHECK((loaded.header.flags & ApvFlagHasProbeOcclusion) != 0);
    CHECK(loaded.header.probeOcclusionOffset != 0);
    REQUIRE(loaded.probeOcclusion.size() == kApvProbesPerBrick);
    CHECK(loaded.probeOcclusion[0].x == doctest::Approx(1.0f));
    CHECK(loaded.probeOcclusion[0].y == doctest::Approx(0.5f).epsilon(0.01f));
    CHECK(loaded.probeOcclusion[0].z == doctest::Approx(0.25f).epsilon(0.01f));
    CHECK(loaded.probeOcclusion[0].w == doctest::Approx(0.0f));
    CHECK(loaded.probeOcclusion[1].x == doctest::Approx(0.1f).epsilon(0.01f));
    CHECK(loaded.probeOcclusion[1].y == doctest::Approx(0.2f).epsilon(0.01f));
    CHECK(loaded.probeOcclusion[1].z == doctest::Approx(0.3f).epsilon(0.01f));
    CHECK(loaded.probeOcclusion[1].w == doctest::Approx(0.4f).epsilon(0.01f));
}

TEST_CASE("APV samples four-light probe occlusion into per-instance mask") {
    ApvVolume volume = makeRootVolume(Vec3(0.2f, 0.4f, 0.6f));
    volume.probeOcclusion.assign(kApvProbesPerBrick, Vec4(1.0f, 0.25f, 0.5f, 0.75f));

    ecs::SHCoefficients sh;
    std::string error;
    REQUIRE(sampleApvVolumeSH(volume, Vec3(13.5f, 13.5f, 13.5f), sh, &error));
    CHECK(sh.sh[7].x == doctest::Approx(1.0f));
    CHECK(sh.sh[7].y == doctest::Approx(0.25f));
    CHECK(sh.sh[7].z == doctest::Approx(0.5f));
    CHECK(sh.sh[7].w == doctest::Approx(0.75f));
}

TEST_CASE("APV round-trips L2 SH coefficients") {
    const std::filesystem::path path = fixturePath("l2.apv");
    ApvVolume volume = makeRootVolume(Vec3(0.0f, 0.0f, 0.0f));
    volume.header.shBands = 2;
    volume.header.flags = ApvFlagHasL2;

    std::array<std::array<float, 9>, 3> coefficients{};
    coefficients[0] = {0.8f, 0.1f, -0.2f, 0.3f, 0.05f, -0.04f, 0.2f, 0.01f, 0.07f};
    coefficients[1] = {0.4f, -0.1f, 0.2f, -0.3f, 0.02f, 0.04f, -0.1f, 0.02f, -0.03f};
    coefficients[2] = {0.6f, 0.3f, 0.1f, 0.2f, -0.01f, 0.03f, 0.4f, -0.02f, 0.05f};
    volume.probes.assign(64, packUnitySHCoefficients(coefficients));

    std::string error;
    REQUIRE(writeApvVolume(path, volume, &error));
    ApvVolume loaded;
    REQUIRE(loadApvVolume(path, loaded, &error));
    CHECK(loaded.header.shBands == 2);
    CHECK((loaded.header.flags & ApvFlagHasL2) != 0);
    REQUIRE(loaded.probes.size() == 64);
    const ecs::SHCoefficients& sh = loaded.probes[0];
    CHECK(sh.sh[0].x == doctest::Approx(0.3f));
    CHECK(sh.sh[0].w == doctest::Approx(0.8f - 0.2f));
    CHECK(sh.sh[3].z == doctest::Approx(0.2f * 3.0f));
    CHECK(sh.sh[6].x == doctest::Approx(0.07f));
    CHECK(sh.sh[6].y == doctest::Approx(-0.03f));
    CHECK(sh.sh[6].z == doctest::Approx(0.05f));
}

TEST_CASE("APV samples a linear probe gradient") {
    const std::filesystem::path path = fixturePath("gradient.apv");
    const ApvVolume volume = makeGradientRootVolume();

    std::string error;
    REQUIRE(writeApvVolume(path, volume, &error));
    ApvVolume loaded;
    REQUIRE(loadApvVolume(path, loaded, &error));

    ecs::SHCoefficients sh;
    REQUIRE(sampleApvVolumeSH(loaded, Vec3(13.5f, 13.5f, 13.5f), sh, &error));
    CHECK(sh.sh[0].w == doctest::Approx(1.5f));
    REQUIRE(sampleApvVolumeSH(loaded, Vec3(4.5f, 4.5f, 4.5f), sh, &error));
    CHECK(sh.sh[0].w == doctest::Approx(0.5f));
}

TEST_CASE("APV handles cell and brick boundaries") {
    std::string error;
    ApvVolume cells = makeTwoCellVolume(Vec3(0.0f, 0.0f, 0.0f),
                                        Vec3(1.0f, 0.0f, 0.0f));
    ecs::SHCoefficients sh;
    REQUIRE(sampleApvVolumeSH(cells, Vec3(26.9f, 13.5f, 13.5f), sh, &error));
    CHECK(sh.sh[0].w == doctest::Approx(0.0f));
    REQUIRE(sampleApvVolumeSH(cells, Vec3(27.1f, 13.5f, 13.5f), sh, &error));
    CHECK(sh.sh[0].w == doctest::Approx(1.0f));

    ApvVolume bricks = makeSubdividedVolume();
    REQUIRE(sampleApvVolumeSH(bricks, Vec3(8.9f, 4.5f, 4.5f), sh, &error));
    CHECK(sh.sh[0].w == doctest::Approx(0.0f));
    REQUIRE(sampleApvVolumeSH(bricks, Vec3(9.1f, 4.5f, 4.5f), sh, &error));
    CHECK(sh.sh[0].w == doctest::Approx(1.0f));
}

TEST_CASE("APV falls back to the nearest valid probe and rejects out-of-bounds samples") {
    ApvVolume volume = makeRootVolume(Vec3(9.0f, 0.0f, 0.0f));
    volume.validity.assign(64, 0);
    volume.validity[1] = 255;
    volume.probes[1] = makeConstantSH(Vec3(1.0f, 0.0f, 0.0f));

    std::string error;
    ecs::SHCoefficients sh;
    REQUIRE(sampleApvVolumeSH(volume, Vec3(0.0f, 0.0f, 0.0f), sh, &error));
    CHECK(sh.sh[0].w == doctest::Approx(1.0f));

    error.clear();
    CHECK_FALSE(sampleApvVolumeSH(volume, Vec3(-0.1f, 0.0f, 0.0f), sh, &error));
    CHECK(error.find("outside") != std::string::npos);

    volume.validity.assign(64, 0);
    error.clear();
    CHECK_FALSE(sampleApvVolumeSH(volume, Vec3(1.0f, 1.0f, 1.0f), sh, &error));
    CHECK(error.find("no valid probes") != std::string::npos);
}

TEST_CASE("APV validation rejects gaps and overlaps") {
    std::string error;
    ApvVolume volume = makeSubdividedVolume();
    REQUIRE(validateApvVolume(volume, &error));

    ApvVolume gap = volume;
    gap.bricks[0].subdivisionLevel = 0;
    CHECK_FALSE(validateApvVolume(gap, &error));
    CHECK(error.find("cover") != std::string::npos);

    ApvVolume overlap = volume;
    overlap.bricks[1].position[0] = overlap.bricks[0].position[0];
    overlap.bricks[1].position[1] = overlap.bricks[0].position[1];
    overlap.bricks[1].position[2] = overlap.bricks[0].position[2];
    error.clear();
    CHECK_FALSE(validateApvVolume(overlap, &error));
    CHECK(error.find("overlapping") != std::string::npos);
}

TEST_CASE("APV loader rejects corrupt offsets and hashes") {
    const std::filesystem::path path = fixturePath("corrupt.apv");
    const ApvVolume volume = makeRootVolume(Vec3(0.2f, 0.4f, 0.6f));
    std::string error;
    REQUIRE(writeApvVolume(path, volume, &error));
    ApvVolume loaded;
    REQUIRE(loadApvVolume(path, loaded, &error));

    {
        std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
        REQUIRE(file.good());
        const std::uint64_t badOffset = 4096;
        file.seekp(static_cast<std::streamoff>(offsetof(ApvHeader, cellTableOffset)));
        file.write(reinterpret_cast<const char*>(&badOffset), sizeof(badOffset));
    }
    updateApvHash(path);
    error.clear();
    CHECK_FALSE(loadApvVolume(path, loaded, &error));
    CHECK(error.find("outside the file") != std::string::npos);

    const std::filesystem::path hashPath = fixturePath("hash_corrupt.apv");
    REQUIRE(writeApvVolume(hashPath, volume, &error));
    {
        std::fstream file(hashPath, std::ios::binary | std::ios::in | std::ios::out);
        REQUIRE(file.good());
        file.seekg(static_cast<std::streamoff>(loaded.header.shOffset));
        char byte = 0;
        file.read(&byte, 1);
        byte = static_cast<char>(static_cast<unsigned char>(byte) ^ 0xffu);
        file.seekp(static_cast<std::streamoff>(loaded.header.shOffset));
        file.write(&byte, 1);
    }
    error.clear();
    CHECK_FALSE(loadApvVolume(hashPath, loaded, &error));
    CHECK(error.find("contentHash") != std::string::npos);
}

TEST_CASE("APV sidecar parses volumes and adaptive probe groups") {
    const std::filesystem::path path = fixturePath("apv_sidecar.json");
    writeSidecar(path, R"({
        "ecs": {
            "apvVolumes": [{
                "name": "main",
                "data": "main.apv",
                "min": [-4, -1, -4],
                "max": [4, 5, 4],
                "minDistanceBetweenProbes": 1.0,
                "simplificationLevels": 2,
                "probeOffset": [0.0, 0.5, 0.0],
                "shBands": 1,
                "sampling": "instance",
                "sky": "baked",
                "skyOcclusionBands": 1,
                "fallback": { "mode": "ambient" },
                "bake": { "samplesPerProbe": 128, "maxProbes": 4096, "splitTriangleThreshold": 3, "denoiseIterations": 2, "denoiseDistance": 1.5, "denoiseStrength": 0.75, "probeOcclusion": true }
            }],
            "instanceGroups": [{
                "name": "rocks",
                "mesh": "rock",
                "material": "rock_mat",
                "count": 1,
                "transforms": "rocks.ecsinst",
                "probe": { "mode": "apv", "volume": "main" }
            }]
        }
    })");

    EcsSidecar sidecar;
    std::string error;
    REQUIRE(loadEcsSidecar(path, sidecar, &error));
    CHECK(error.empty());
    REQUIRE(sidecar.apvVolumes.size() == 1);
    CHECK(sidecar.apvVolumes[0].name == "main");
    CHECK(sidecar.apvVolumes[0].data.filename() == "main.apv");
    CHECK(sidecar.apvVolumes[0].simplificationLevels == 2);
    CHECK(sidecar.apvVolumes[0].bake.samplesPerProbe == 128);
    CHECK(sidecar.apvVolumes[0].bake.maxProbes == 4096);
    CHECK(sidecar.apvVolumes[0].bake.splitTriangleThreshold == 3);
    CHECK(sidecar.apvVolumes[0].bake.denoiseIterations == 2);
    CHECK(sidecar.apvVolumes[0].bake.denoiseDistance == doctest::Approx(1.5f));
    CHECK(sidecar.apvVolumes[0].bake.denoiseStrength == doctest::Approx(0.75f));
    CHECK(sidecar.apvVolumes[0].bake.probeOcclusion);
    REQUIRE(sidecar.instanceGroups.size() == 1);
    CHECK(sidecar.instanceGroups[0].probeUsage == ProbeUsage::AdaptiveProbeVolume);
    CHECK(sidecar.instanceGroups[0].probeVolume == "main");

    writeSidecar(path, R"({
        "ecs": {
            "apvVolumes": [{
                "name": "main", "data": "main.apv",
                "min": [-4, -1, -4], "max": [4, 5, 4],
                "minDistanceBetweenProbes": 1.0, "simplificationLevels": 2
            }],
            "instanceGroups": [{
                "name": "rocks", "mesh": "rock", "material": "rock_mat",
                "count": 1, "transforms": "rocks.ecsinst",
                "probe": { "mode": "apv", "volume": "missing" }
            }]
        }
    })");
    error.clear();
    CHECK_FALSE(loadEcsSidecar(path, sidecar, &error));
    CHECK(error.find("unknown APV volume") != std::string::npos);
}

TEST_CASE("importEcsSidecar samples APV volumes into per-instance SH") {
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / "ecs_graphics_apv_import_test";
    std::error_code ec;
    std::filesystem::remove_all(directory, ec);
    std::filesystem::create_directories(directory, ec);
    REQUIRE_FALSE(ec);

    const Vec3 color(0.2f, 0.4f, 0.6f);
    const ApvVolume volume = makeRootVolume(color);
    std::string error;
    REQUIRE(writeApvVolume(directory / "constant.apv", volume, &error));
    writeInstanceBlob(directory / "rocks.ecsinst",
                      {translationRecord(4.5f, 4.5f, 4.5f)});

    const std::filesystem::path sidecarPath = directory / "scene.ecs.json";
    writeSidecar(sidecarPath, R"({
        "ecs": {
            "apvVolumes": [{
                "name": "main",
                "data": "constant.apv",
                "min": [0, 0, 0],
                "max": [27, 27, 27],
                "minDistanceBetweenProbes": 1.0,
                "simplificationLevels": 2,
                "sampling": "instance",
                "sky": "baked"
            }],
            "instanceGroups": [{
                "name": "rocks",
                "mesh": "rock",
                "material": "rock_mat",
                "count": 1,
                "transforms": "rocks.ecsinst",
                "probe": { "mode": "apv", "volume": "main" }
            }]
        }
    })");

    ecs::World world;
    AssetRegistry assets;
    assets.addMesh("rock", makeMesh());
    assets.addMaterial("rock_mat", asset::Material{});
    EcsSidecarImportStats stats;
    REQUIRE(importEcsSidecar(world, assets, sidecarPath, nullptr, &stats, &error));
    CHECK(error.empty());
    CHECK(stats.apvVolumes == 1);
    CHECK(stats.apvCells == 1);
    CHECK(stats.apvBricks == 1);
    CHECK(stats.apvProbes == 64);
    CHECK(world.registry().storage<ecs::ApvProbeTag>().size() == 1);

    auto view = world.registry().view<ecs::ApvProbeTag,
                                      ecs::BuiltinMaterialPropertyUnity_SHCoefficients>();
    REQUIRE(view.size_hint() == 1);
    const auto& sh = view.get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
                         *view.begin())
                         .value;
    CHECK(sh.sh[0].w == doctest::Approx(color.x));
    CHECK(sh.sh[1].w == doctest::Approx(color.y));
    CHECK(sh.sh[2].w == doctest::Approx(color.z));
}

TEST_CASE("updateApvProbeEntities patches changed positions") {
    ecs::World world;
    const std::vector<ApvVolume> volumes{makeRootVolume(Vec3(0.2f, 0.4f, 0.6f))};

    const entt::entity entity = world.create();
    world.registry().emplace<ecs::LocalToWorld>(
        entity, ecs::LocalToWorld{translation(4.5f, 4.5f, 4.5f)});
    world.registry().emplace<ecs::ApvProbeTag>(entity, ecs::ApvProbeTag{0});
    world.registry().emplace<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
        entity, ecs::BuiltinMaterialPropertyUnity_SHCoefficients{});

    std::string error;
    CHECK(updateApvProbeEntities(world.registry(), volumes, &error) == 1);
    CHECK(error.empty());
    const auto& sh =
        world.registry()
            .get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(entity)
            .value;
    CHECK(sh.sh[0].w == doctest::Approx(0.2f));

    CHECK(updateApvProbeEntities(world.registry(), volumes, &error) == 0);

    world.registry().patch<ecs::LocalToWorld>(
        entity, [](ecs::LocalToWorld& value) {
            value.value.values[12] = 1.0f;
        });
    CHECK(updateApvProbeEntities(world.registry(), volumes, &error) == 1);
}

TEST_CASE("updateApvProbeEntities combines sky occlusion and tracks patches") {
    ecs::World world;
    ApvVolume volume = makeGradientRootVolume();
    volume.skyOcclusion.assign(kApvProbesPerBrick, Vec4(0.5f, 0.0f, 0.25f, 0.0f));
    volume.header.flags |= ApvFlagHasSkyOcclusion;
    const std::vector<ApvVolume> volumes{volume};

    const entt::entity entity = world.create();
    world.registry().emplace<ecs::LocalToWorld>(
        entity, ecs::LocalToWorld{translation(4.5f, 4.5f, 4.5f)});
    world.registry().emplace<ecs::ApvProbeTag>(entity, ecs::ApvProbeTag{0});
    world.registry().emplace<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
        entity, ecs::BuiltinMaterialPropertyUnity_SHCoefficients{});

    ApvRuntimeSettings settings;
    settings.sky.enabled = true;
    settings.sky.sh = makeConstantSH(Vec3(1.0f, 1.0f, 1.0f));
    settings.sky.revision = 7;
    settings.ambientSH = makeConstantSH(Vec3(0.1f, 0.2f, 0.3f));

    ApvUpdateStats stats;
    std::string error;
    CHECK(updateApvProbeEntities(world.registry(), volumes, settings, &stats, &error) == 1);
    CHECK(stats.entities == 1);
    CHECK(stats.moved == 1);
    CHECK(stats.skyUpdates == 1);
    CHECK(stats.sampled == 1);
    CHECK(stats.patched == 1);
    CHECK(stats.fallbacks == 0);
    const auto& first =
        world.registry()
            .get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(entity)
            .value;
    CHECK(first.sh[7] == Vec4(1.0f, 1.0f, 1.0f, 1.0f));

    CHECK(updateApvProbeEntities(world.registry(), volumes, settings, &stats, &error) == 0);
    CHECK(stats.skipped == 1);
    CHECK(stats.sampled == 0);

    settings.sky.sh = makeConstantSH(Vec3(2.0f, 2.0f, 2.0f));
    settings.sky.revision = 8;
    CHECK(updateApvProbeEntities(world.registry(), volumes, settings, &stats, &error) == 1);
    CHECK(stats.skyUpdates == 1);
    CHECK(stats.moved == 0);
    CHECK(stats.patched == 1);

    world.registry().patch<ecs::LocalToWorld>(
        entity, [](ecs::LocalToWorld& value) {
            value.value.values[12] = 5.5f;
        });
    CHECK(updateApvProbeEntities(world.registry(), volumes, settings, &stats, &error) == 1);
    CHECK(stats.moved == 1);
    CHECK(stats.patched == 1);
}

TEST_CASE("updateApvProbeEntities uses ambient and volume fallbacks") {
    ecs::World world;
    ApvVolume volume = makeRootVolume(Vec3(0.0f, 0.0f, 0.0f));
    volume.fallback = ApvFallbackMode::Volume;
    volume.fallbackVolumeName = "fallback";
    const std::vector<ApvVolume> volumes{volume};

    LightProbeVolume fallbackVolume;
    fallbackVolume.name = "fallback";
    fallbackVolume.min = Vec3(-10.0f, -10.0f, -10.0f);
    fallbackVolume.max = Vec3(10.0f, 10.0f, 10.0f);
    fallbackVolume.resolution = {1, 1, 1};
    fallbackVolume.sh = {makeConstantSH(Vec3(0.4f, 0.5f, 0.6f))};
    const std::vector<LightProbeVolume> fallbackVolumes{fallbackVolume};

    const entt::entity volumeEntity = world.create();
    world.registry().emplace<ecs::LocalToWorld>(
        volumeEntity, ecs::LocalToWorld{translation(-1.0f, 0.0f, 0.0f)});
    world.registry().emplace<ecs::ApvProbeTag>(volumeEntity, ecs::ApvProbeTag{0});
    world.registry().emplace<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
        volumeEntity, ecs::BuiltinMaterialPropertyUnity_SHCoefficients{});

    ApvRuntimeSettings settings;
    settings.ambientSH = makeConstantSH(Vec3(0.1f, 0.2f, 0.3f));
    settings.fallbackVolumes = &fallbackVolumes;
    ApvUpdateStats stats;
    std::string error;
    CHECK(updateApvProbeEntities(world.registry(), volumes, settings, &stats, &error) == 1);
    CHECK(stats.fallbacks == 1);
    CHECK(stats.volumeFallbacks == 1);
    CHECK(stats.ambientFallbacks == 0);
    const auto& volumeSH =
        world.registry()
            .get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(volumeEntity)
            .value;
    CHECK(volumeSH.sh[0].w == doctest::Approx(0.4f));
    CHECK(volumeSH.sh[1].w == doctest::Approx(0.5f));
    CHECK(volumeSH.sh[2].w == doctest::Approx(0.6f));

    world.registry().destroy(volumeEntity);
    volume.fallback = ApvFallbackMode::Ambient;
    const std::vector<ApvVolume> ambientVolumes{volume};
    const entt::entity ambientEntity = world.create();
    world.registry().emplace<ecs::LocalToWorld>(
        ambientEntity, ecs::LocalToWorld{translation(-1.0f, 0.0f, 0.0f)});
    world.registry().emplace<ecs::ApvProbeTag>(ambientEntity, ecs::ApvProbeTag{0});
    world.registry().emplace<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
        ambientEntity, ecs::BuiltinMaterialPropertyUnity_SHCoefficients{});

    CHECK(updateApvProbeEntities(world.registry(), ambientVolumes, settings, &stats,
                                 &error) == 1);
    CHECK(stats.fallbacks == 1);
    CHECK(stats.ambientFallbacks == 1);
    const auto& ambientSH =
        world.registry()
            .get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(ambientEntity)
            .value;
    CHECK(ambientSH.sh[0].w == doctest::Approx(0.1f));
    CHECK(ambientSH.sh[1].w == doctest::Approx(0.2f));
    CHECK(ambientSH.sh[2].w == doctest::Approx(0.3f));
}

TEST_CASE("APV cell loader reads individual cell offsets") {
    const std::filesystem::path path = fixturePath("cell_slices.apv");
    const Vec3 first(0.2f, 0.4f, 0.6f);
    const Vec3 second(0.8f, 0.6f, 0.4f);
    std::string error;
    ApvVolume source = makeTwoCellVolume(first, second);
    source.skyOcclusion.assign(2 * kApvProbesPerBrick, Vec4(0.5f, 0.1f, 0.25f, -0.05f));
    source.skyOcclusion[kApvProbesPerBrick] = Vec4(0.25f, -0.1f, 0.5f, 0.05f);
    source.probeOcclusion.assign(2 * kApvProbesPerBrick,
                                 Vec4(1.0f, 0.75f, 0.5f, 0.25f));
    source.probeOcclusion[kApvProbesPerBrick] = Vec4(0.25f, 0.5f, 0.75f, 1.0f);
    source.support.assign(2 * kApvProbesPerBrick, Vec3(0.0f, 0.1f, 0.0f));
    source.support[kApvProbesPerBrick] = Vec3(0.2f, 0.0f, 0.0f);
    REQUIRE(writeApvVolume(path, source, &error));

    ApvVolumeInfo info;
    REQUIRE(loadApvVolumeInfo(path, info, &error));
    CHECK(info.header.cellCount == 2);
    REQUIRE(info.cells.size() == 2);
    REQUIRE(info.bricks.size() == 2);

    ApvVolume cell0;
    REQUIRE(loadApvVolumeCell(path, info, 0, cell0, &error));
    CHECK(cell0.header.cellCount == 1);
    CHECK(cell0.header.cellCounts[0] == 1);
    CHECK(cell0.header.min.x == doctest::Approx(0.0f));
    REQUIRE(cell0.cells.size() == 1);
    CHECK(cell0.cells[0].coord[0] == 0);
    REQUIRE(cell0.bricks.size() == 1);
    REQUIRE(cell0.skyOcclusion.size() == kApvProbesPerBrick);
    REQUIRE(cell0.probeOcclusion.size() == kApvProbesPerBrick);
    REQUIRE(cell0.support.size() == kApvProbesPerBrick);
    CHECK(cell0.skyOcclusion[0].x == doctest::Approx(0.5f));
    CHECK(cell0.probeOcclusion[0].y == doctest::Approx(0.75f).epsilon(0.01f));
    CHECK(cell0.support[0].y == doctest::Approx(0.1f));

    ecs::SHCoefficients sh;
    REQUIRE(sampleApvVolumeSH(cell0, Vec3(13.5f, 13.5f, 13.5f), sh, &error));
    CHECK(sh.sh[0].w == doctest::Approx(first.x));
    CHECK(sh.sh[1].w == doctest::Approx(first.y));
    CHECK(sh.sh[2].w == doctest::Approx(first.z));
    ApvSampleInfo sampleInfo;
    REQUIRE(sampleApvVolumeSHWithSky(cell0, Vec3(13.5f, 13.5f, 13.5f),
                                     makeConstantSH(Vec3(1.0f, 1.0f, 1.0f)), sh,
                                     &sampleInfo, &error));
    CHECK(sampleInfo.combinedSkyOcclusion);
    CHECK(sh.sh[0].w == doctest::Approx(first.x + 0.5f));

    ApvVolume cell1;
    REQUIRE(loadApvVolumeCell(path, info, 1, cell1, &error));
    CHECK(cell1.header.min.x == doctest::Approx(27.0f));
    REQUIRE(cell1.skyOcclusion.size() == kApvProbesPerBrick);
    REQUIRE(cell1.probeOcclusion.size() == kApvProbesPerBrick);
    REQUIRE(cell1.support.size() == kApvProbesPerBrick);
    CHECK(cell1.skyOcclusion[0].x == doctest::Approx(0.25f));
    CHECK(cell1.skyOcclusion[0].y == doctest::Approx(-0.1f));
    CHECK(cell1.probeOcclusion[0].x == doctest::Approx(0.25f).epsilon(0.01f));
    CHECK(cell1.probeOcclusion[0].w == doctest::Approx(1.0f));
    CHECK(cell1.support[0].x == doctest::Approx(0.2f));
    REQUIRE(sampleApvVolumeSH(cell1, Vec3(40.5f, 13.5f, 13.5f), sh, &error));
    CHECK(sh.sh[0].w == doctest::Approx(second.x));
    CHECK(sh.sh[1].w == doctest::Approx(second.y));
    CHECK(sh.sh[2].w == doctest::Approx(second.z));

    error.clear();
    CHECK_FALSE(loadApvVolumeCell(path, info, 2, cell1, &error));
    CHECK(error.find("cell index") != std::string::npos);
}

TEST_CASE("APV cell streamer refcounts loads and unloads cells") {
    const std::filesystem::path path = fixturePath("streamed.apv");
    const Vec3 first(0.2f, 0.4f, 0.6f);
    const Vec3 second(0.8f, 0.6f, 0.4f);
    std::string error;
    REQUIRE(writeApvVolume(path, makeTwoCellVolume(first, second), &error));

    ApvCellStreamer streamer(1);
    std::uint32_t volumeIndex = 0;
    REQUIRE(streamer.openVolume(ApvStreamingVolumeDesc{"streamed", path}, volumeIndex,
                                &error));
    CHECK(streamer.volumeCount() == 1);
    CHECK(streamer.volumeOpen(volumeIndex));
    CHECK(streamer.volumeName(volumeIndex) == "streamed");
    const ApvVolumeInfo* volumeInfo = streamer.volumeInfo(volumeIndex);
    REQUIRE(volumeInfo != nullptr);
    CHECK(volumeInfo->cells.size() == 2);
    CHECK(volumeInfo->bricks.size() == 2);
    CHECK(volumeInfo->header.cellCount == 2);
    CHECK(streamer.loadedCellPayload(volumeIndex, 0) == nullptr);
    CHECK(streamer.stats().cells == 2);
    CHECK(streamer.stats().loadedCells == 0);

    REQUIRE(streamer.requestCell(volumeIndex, 0, 4, &error));
    CHECK(streamer.cellState(volumeIndex, 0) == ApvCellState::Loading);
    REQUIRE(waitForApvCell(streamer, volumeIndex, 0));
    CHECK(streamer.cellState(volumeIndex, 0) == ApvCellState::Loaded);
    CHECK(streamer.cellRefCount(volumeIndex, 0) == 1);
    CHECK(streamer.stats().loadedCells == 1);
    CHECK(streamer.stats().loadedProbes == kApvProbesPerBrick);
    const ApvVolume* payload = streamer.loadedCellPayload(volumeIndex, 0);
    REQUIRE(payload != nullptr);
    CHECK(payload->bricks.size() == 1);
    CHECK(payload->probes.size() == kApvProbesPerBrick);
    CHECK(streamer.loadedCellPayload(volumeIndex, 1) == nullptr);

    REQUIRE(streamer.requestCell(volumeIndex, 0, 8, &error));
    CHECK(streamer.cellRefCount(volumeIndex, 0) == 2);
    CHECK(streamer.cellState(volumeIndex, 0) == ApvCellState::Loaded);
    REQUIRE(streamer.releaseCell(volumeIndex, 0, &error));
    CHECK(streamer.cellState(volumeIndex, 0) == ApvCellState::Loaded);

    ecs::SHCoefficients sh;
    ApvSampleInfo info;
    REQUIRE(streamer.sampleSH(volumeIndex, Vec3(13.5f, 13.5f, 13.5f), nullptr, sh,
                              &info, &error));
    CHECK(info.status == ApvSampleStatus::Success);
    CHECK(sh.sh[0].w == doctest::Approx(first.x));

    REQUIRE(streamer.releaseCell(volumeIndex, 0, &error));
    CHECK(streamer.cellState(volumeIndex, 0) == ApvCellState::NotLoaded);
    CHECK(streamer.stats().loadedCells == 0);
    CHECK(streamer.stats().loadedProbes == 0);
    CHECK(streamer.stats().cellUnloads == 1);

    error.clear();
    CHECK_FALSE(streamer.sampleSH(volumeIndex, Vec3(13.5f, 13.5f, 13.5f), nullptr,
                                  sh, &info, &error));
    CHECK(info.status == ApvSampleStatus::MissingCell);

    REQUIRE(streamer.requestCell(volumeIndex, 1, 1, &error));
    REQUIRE(waitForApvCell(streamer, volumeIndex, 1));
    CHECK(streamer.cellState(volumeIndex, 1) == ApvCellState::Loaded);
    REQUIRE(streamer.sampleSH(volumeIndex, Vec3(40.5f, 13.5f, 13.5f), nullptr, sh,
                              &info, &error));
    CHECK(sh.sh[0].w == doctest::Approx(second.x));

    REQUIRE(streamer.releaseCell(volumeIndex, 1, &error));
    for (int cycle = 0; cycle < 8; ++cycle) {
        REQUIRE(streamer.requestCell(volumeIndex, cycle % 2, cycle, &error));
        REQUIRE(waitForApvCell(streamer, volumeIndex, cycle % 2));
        REQUIRE(streamer.releaseCell(volumeIndex, cycle % 2, &error));
        CHECK(streamer.stats().loadedCells == 0);
        CHECK(streamer.stats().loadedProbes == 0);
    }

    REQUIRE(streamer.closeVolume(volumeIndex, &error));
    CHECK(streamer.stats().loadedCells == 0);
    CHECK(streamer.stats().loadedProbes == 0);
}

TEST_CASE("APV streaming update falls back and restores loaded cells") {
    const std::filesystem::path path = fixturePath("streamed_update.apv");
    const Vec3 cellColor(0.2f, 0.4f, 0.6f);
    std::string error;
    REQUIRE(writeApvVolume(path, makeTwoCellVolume(cellColor, Vec3(0.8f, 0.2f, 0.1f)),
                           &error));

    ApvCellStreamer streamer(1);
    std::uint32_t volumeIndex = 0;
    REQUIRE(streamer.openVolume(ApvStreamingVolumeDesc{"streamed_update", path},
                                volumeIndex, &error));

    ecs::World world;
    const entt::entity entity = world.create();
    world.registry().emplace<ecs::LocalToWorld>(
        entity, ecs::LocalToWorld{translation(13.5f, 13.5f, 13.5f)});
    world.registry().emplace<ecs::ApvProbeTag>(entity, ecs::ApvProbeTag{volumeIndex});
    world.registry().emplace<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
        entity, ecs::BuiltinMaterialPropertyUnity_SHCoefficients{});

    ApvRuntimeSettings settings;
    settings.ambientSH = makeConstantSH(Vec3(0.1f, 0.2f, 0.3f));
    ApvUpdateStats stats;
    REQUIRE(updateApvProbeEntities(world.registry(), streamer, settings, &stats,
                                   &error) == 1);
    CHECK(stats.cellsLoaded == 0);
    CHECK(stats.cellFallbacks == 1);
    CHECK(stats.fallbacks == 1);
    CHECK(stats.ambientFallbacks == 1);
    CHECK(world.registry()
              .get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(entity)
              .value.sh[0]
              .w == doctest::Approx(0.1f));

    REQUIRE(streamer.requestCell(volumeIndex, 0, 1, &error));
    REQUIRE(waitForApvCell(streamer, volumeIndex, 0));
    REQUIRE(updateApvProbeEntities(world.registry(), streamer, settings, &stats,
                                   &error) == 1);
    CHECK(stats.cellsLoaded == 1);
    CHECK(stats.sampled == 1);
    CHECK(stats.cellFallbacks == 0);
    CHECK(stats.fallbacks == 0);
    CHECK(world.registry()
              .get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(entity)
              .value.sh[0]
              .w == doctest::Approx(cellColor.x));

    REQUIRE(streamer.releaseCell(volumeIndex, 0, &error));
    REQUIRE(updateApvProbeEntities(world.registry(), streamer, settings, &stats,
                                   &error) == 1);
    CHECK(stats.cellsLoaded == 0);
    CHECK(stats.cellFallbacks == 1);
    CHECK(world.registry()
              .get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(entity)
              .value.sh[0]
              .w == doctest::Approx(0.1f));

    REQUIRE(streamer.requestCell(volumeIndex, 0, 1, &error));
    REQUIRE(waitForApvCell(streamer, volumeIndex, 0));
    REQUIRE(updateApvProbeEntities(world.registry(), streamer, settings, &stats,
                                   &error) == 1);
    CHECK(stats.sampled == 1);
    CHECK(stats.fallbacks == 0);
    CHECK(world.registry()
              .get<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(entity)
              .value.sh[0]
              .w == doctest::Approx(cellColor.x));
}

TEST_CASE("APV cell streamer prioritizes cells near the camera") {
    const std::filesystem::path path = fixturePath("streamed_camera.apv");
    std::string error;
    REQUIRE(writeApvVolume(path, makeTwoCellVolume(Vec3(0.2f, 0.4f, 0.6f),
                                                    Vec3(0.8f, 0.6f, 0.4f)),
                           &error));

    ApvCellStreamer streamer(1);
    std::uint32_t volumeIndex = 0;
    REQUIRE(streamer.openVolume(ApvStreamingVolumeDesc{"streamed_camera", path},
                                volumeIndex, &error));
    REQUIRE(streamer.setCamera(volumeIndex, Vec3(-5.0f, 13.5f, 13.5f), 1, &error));
    CHECK(streamer.cellRefCount(volumeIndex, 0) == 1);
    CHECK(streamer.cellRefCount(volumeIndex, 1) == 0);
    REQUIRE(waitForApvCell(streamer, volumeIndex, 0));
    CHECK(streamer.cellState(volumeIndex, 0) == ApvCellState::Loaded);
    CHECK(streamer.cellState(volumeIndex, 1) == ApvCellState::NotLoaded);

    REQUIRE(streamer.setCamera(volumeIndex, Vec3(80.0f, 13.5f, 13.5f), 1, &error));
    CHECK(streamer.cellState(volumeIndex, 0) == ApvCellState::NotLoaded);
    CHECK(streamer.cellRefCount(volumeIndex, 1) == 1);
    REQUIRE(waitForApvCell(streamer, volumeIndex, 1));
    CHECK(streamer.cellState(volumeIndex, 1) == ApvCellState::Loaded);
    CHECK(streamer.stats().cellLoads == 2);
    CHECK(streamer.stats().cellUnloads == 1);

    REQUIRE(streamer.clearCamera(volumeIndex, &error));
    CHECK(streamer.cellState(volumeIndex, 1) == ApvCellState::NotLoaded);
    CHECK(streamer.stats().loadedCells == 0);
    CHECK(streamer.stats().loadedProbes == 0);
}
