#include "ecs_asset/sidecar.h"

#include <doctest/doctest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <string>

using namespace hbg;
using namespace hbg::ecs_asset;

namespace {

std::filesystem::path writeSidecar(const std::string& contents) {
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "ecs_graphics_sidecar_test.json";
    std::ofstream file(path, std::ios::binary);
    file << contents;
    return path;
}

} // namespace

TEST_CASE("loadEcsSidecar parses instance groups and LOD groups") {
    const std::filesystem::path path = writeSidecar(R"({
        "ecs": {
            "instanceGroups": [{
                "name": "rocks",
                "mesh": "rock",
                "material": "rock_mat",
                "submesh": 1,
                "count": 1000000,
                "transforms": "rocks.ecsinst",
                "static": true,
                "lodGroup": "rock_lod",
                "filter": {
                    "layer": 3,
                    "renderingLayerMask": 255,
                    "motion": "camera",
                    "shadowCasting": "twoSided",
                    "receiveShadows": false
                }
            }],
            "lodGroups": [{
                "name": "rock_lod",
                "size": 2.0,
                "referencePoint": [1.0, 2.0, 3.0],
                "levels": [
                    { "mesh": "rock0", "material": "rock_mat", "screenRelativeHeight": 0.5 },
                    { "mesh": "rock1", "screenRelativeHeight": 0.2 }
                ]
            }]
        }
    })");

    EcsSidecar sidecar;
    std::string error;
    REQUIRE(loadEcsSidecar(path, sidecar, &error));
    CHECK(error.empty());
    REQUIRE(sidecar.instanceGroups.size() == 1);
    REQUIRE(sidecar.lodGroups.size() == 1);

    const InstanceGroup& group = sidecar.instanceGroups[0];
    CHECK(group.name == "rocks");
    CHECK(group.mesh == "rock");
    CHECK(group.material == "rock_mat");
    CHECK(group.submesh == 1);
    CHECK(group.count == 1000000);
    CHECK(group.transforms.filename() == "rocks.ecsinst");
    CHECK(group.isStatic);
    CHECK(group.lodGroup == "rock_lod");
    CHECK(group.filter.layer == 3);
    CHECK(group.filter.renderingLayerMask == 255);
    CHECK(group.filter.motionMode == ecs::MotionVectorGenerationMode::Camera);
    CHECK(group.filter.shadowCastingMode == ecs::ShadowCastingMode::TwoSided);
    CHECK_FALSE(group.filter.receiveShadows);

    const LODGroup& lod = sidecar.lodGroups[0];
    CHECK(lod.name == "rock_lod");
    CHECK(lod.size == doctest::Approx(2.0f));
    CHECK(lod.referencePoint.x == doctest::Approx(1.0f));
    CHECK(lod.referencePoint.y == doctest::Approx(2.0f));
    CHECK(lod.referencePoint.z == doctest::Approx(3.0f));
    REQUIRE(lod.levels.size() == 2);
    CHECK(lod.levels[0].mesh == "rock0");
    CHECK(lod.levels[0].material == "rock_mat");
    CHECK(lod.levels[0].screenRelativeHeight == doctest::Approx(0.5f));
    CHECK(lod.levels[1].mesh == "rock1");
    CHECK(lod.levels[1].material.empty());
}


TEST_CASE("loadEcsSidecar rejects invalid LOD group references") {
    EcsSidecar sidecar;
    std::string error;
    const std::filesystem::path path = writeSidecar(R"({
        "ecs": {
            "lodGroups": [
                { "name": "rock_lod", "levels": [
                    { "mesh": "rock0", "screenRelativeHeight": 0.5 }
                ] },
                { "name": "rock_lod", "levels": [
                    { "mesh": "rock1", "screenRelativeHeight": 0.25 }
                ] }
            ]
        }
    })");
    CHECK_FALSE(loadEcsSidecar(path, sidecar, &error));
    CHECK(error.find("duplicate lod group") != std::string::npos);

    writeSidecar(R"({
        "ecs": {
            "lodGroups": [{
                "name": "rock_lod",
                "levels": [
                    { "mesh": "rock0", "screenRelativeHeight": 0.5 },
                    { "mesh": "rock1", "screenRelativeHeight": 0.2 }
                ]
            }],
            "instanceGroups": [{
                "name": "rocks",
                "mesh": "rock0",
                "material": "rock_mat",
                "count": 1,
                "transforms": "rocks.ecsinst",
                "lodGroup": "missing"
            }]
        }
    })");
    CHECK_FALSE(loadEcsSidecar(path, sidecar, &error));
    CHECK(error.find("unknown LOD group") != std::string::npos);
}

TEST_CASE("loadEcsSidecar parses chunk asset packs and rejects duplicate names") {
    const std::filesystem::path path = writeSidecar(R"({
        "ecs": {
            "assetPacks": [
                { "name": "rocks", "gltf": "rocks.gltf" },
                { "name": "props", "gltf": "props.gltf" }
            ]
        }
    })");

    EcsSidecar sidecar;
    std::string error;
    REQUIRE(loadEcsSidecar(path, sidecar, &error));
    CHECK(error.empty());
    REQUIRE(sidecar.assetPacks.size() == 2);
    CHECK(sidecar.assetPacks[0].name == "rocks");
    CHECK(sidecar.assetPacks[0].gltf.filename() == "rocks.gltf");
    CHECK(sidecar.assetPacks[1].name == "props");

    writeSidecar(R"({
        "ecs": {
            "assetPacks": [
                { "name": "rocks", "gltf": "a.gltf" },
                { "name": "rocks", "gltf": "b.gltf" }
            ]
        }
    })");
    CHECK_FALSE(loadEcsSidecar(path, sidecar, &error));
    CHECK(error.find("duplicate") != std::string::npos);
}

TEST_CASE("loadEcsSidecar parses lightmap sources and per-group assignments") {
    const std::filesystem::path path = writeSidecar(R"({
        "ecs": {
            "lightmaps": [
                { "name": "lm0", "file": "lightmaps/lm0.png",
                  "direction": "lightmaps/lm0_dir.png",
                  "shadowMask": "lightmaps/lm0_mask.png" },
                { "file": "lightmaps/lm1.hdr",
                  "direction": "lightmaps/lm1_dir.hdr",
                  "shadowMask": "lightmaps/lm1_mask.png" }
            ],
            "instanceGroups": [{
                "name": "rocks",
                "mesh": "rock",
                "material": "rock_mat",
                "count": 2,
                "transforms": "rocks.ecsinst",
                "lightmap": { "index": 1, "st": [0.5, 0.25, 0.125, 0.75] }
            }]
        }
    })");

    EcsSidecar sidecar;
    std::string error;
    REQUIRE(loadEcsSidecar(path, sidecar, &error));
    CHECK(error.empty());
    REQUIRE(sidecar.lightmaps.size() == 2);
    CHECK(sidecar.lightmaps[0].name == "lm0");
    CHECK(sidecar.lightmaps[0].file.filename() == "lm0.png");
    CHECK(sidecar.lightmaps[0].direction.filename() == "lm0_dir.png");
    CHECK(sidecar.lightmaps[0].shadowMask.filename() == "lm0_mask.png");
    CHECK(sidecar.lightmaps[1].name == "lightmap1");
    CHECK(sidecar.lightmaps[1].direction.filename() == "lm1_dir.hdr");
    CHECK(sidecar.lightmaps[1].shadowMask.filename() == "lm1_mask.png");
    REQUIRE(sidecar.instanceGroups.size() == 1);
    const InstanceGroup& group = sidecar.instanceGroups[0];
    CHECK(group.hasLightmap);
    CHECK(group.lightmapIndex == 1);
    CHECK(group.lightmapST.x == doctest::Approx(0.5f));
    CHECK(group.lightmapST.y == doctest::Approx(0.25f));
    CHECK(group.lightmapST.z == doctest::Approx(0.125f));
    CHECK(group.lightmapST.w == doctest::Approx(0.75f));
}

TEST_CASE("loadEcsSidecar rejects an unknown lightmap index") {
    const std::filesystem::path path = writeSidecar(R"({
        "ecs": {
            "lightmaps": [{ "file": "lm0.png" }],
            "instanceGroups": [{
                "name": "rocks",
                "mesh": "rock",
                "material": "rock_mat",
                "count": 1,
                "transforms": "rocks.ecsinst",
                "lightmap": { "index": 3 }
            }]
        }
    })");

    EcsSidecar sidecar;
    std::string error;
    CHECK_FALSE(loadEcsSidecar(path, sidecar, &error));
    CHECK(error.find("lightmap") != std::string::npos);
}

TEST_CASE("loadEcsSidecar rejects a missing transforms file") {
    const std::filesystem::path path = writeSidecar(R"({
        "ecs": {
            "instanceGroups": [{
                "name": "rocks",
                "mesh": "rock",
                "material": "rock_mat",
                "count": 1
            }]
        }
    })");

    EcsSidecar sidecar;
    std::string error;
    CHECK_FALSE(loadEcsSidecar(path, sidecar, &error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("loadEcsSidecar rejects a missing ecs object") {
    const std::filesystem::path path = writeSidecar(R"({ "hdrp": {} })");

    EcsSidecar sidecar;
    std::string error;
    CHECK_FALSE(loadEcsSidecar(path, sidecar, &error));
    CHECK(error.find("ecs") != std::string::npos);
}

TEST_CASE("loadEcsSidecar parses probes and custom/blend usage") {
    const std::filesystem::path path = writeSidecar(R"({
        "ecs": {
            "probes": {
                "positions": [[0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, 1]],
                "sh": [
                    [[1, 0, 0, 0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0, 0, 0, 0]],
                    [[0, 0, 0, 0, 0, 0, 0, 0, 0], [1, 0, 0, 0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0, 0, 0, 0]],
                    [[0, 0, 0, 0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0, 0, 0, 0], [1, 0, 0, 0, 0, 0, 0, 0, 0]],
                    [[1, 1, 1, 0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0, 0, 0, 0], [0, 0, 0, 0, 0, 0, 0, 0, 0]]
                ],
                "tetrahedra": [[0, 1, 2, 3]]
            },
            "instanceGroups": [
                {
                    "name": "custom",
                    "mesh": "rock",
                    "material": "rock_mat",
                    "count": 1,
                    "transforms": "custom.ecsinst",
                    "probe": {
                        "mode": "custom",
                        "sh": [[0.2, 0, 0, 0, 0, 0, 0, 0, 0], [0.4, 0, 0, 0, 0, 0, 0, 0, 0], [0.6, 0, 0, 0, 0, 0, 0, 0, 0]]
                    }
                },
                {
                    "name": "blend",
                    "mesh": "rock",
                    "material": "rock_mat",
                    "count": 2,
                    "transforms": "blend.ecsinst",
                    "probe": "blend"
                }
            ]
        }
    })");

    EcsSidecar sidecar;
    std::string error;
    REQUIRE(loadEcsSidecar(path, sidecar, &error));
    CHECK(error.empty());
    REQUIRE(sidecar.probes.probes.size() == 4);
    REQUIRE(sidecar.probes.tetrahedra.size() == 1);
    const std::array<std::uint32_t, 4> expectedTetrahedron{0, 1, 2, 3};
    CHECK(sidecar.probes.tetrahedra[0] == expectedTetrahedron);

    REQUIRE(sidecar.instanceGroups.size() == 2);
    const InstanceGroup& custom = sidecar.instanceGroups[0];
    CHECK(custom.probeUsage == hbg::ecs_lighting::ProbeUsage::Custom);
    CHECK(custom.hasCustomSH);
    CHECK(custom.customSH.sh[0].w == doctest::Approx(0.2f));
    CHECK(custom.customSH.sh[1].w == doctest::Approx(0.4f));
    CHECK(custom.customSH.sh[2].w == doctest::Approx(0.6f));

    const InstanceGroup& blend = sidecar.instanceGroups[1];
    CHECK(blend.probeUsage == hbg::ecs_lighting::ProbeUsage::Blend);
    CHECK_FALSE(blend.hasCustomSH);
}

TEST_CASE("loadEcsSidecar parses light probe proxy volumes") {
    const std::filesystem::path path = writeSidecar(R"({
        "ecs": {
            "probeVolumes": [{
                "name": "room",
                "min": [-2, 0, -2],
                "max": [2, 4, 2],
                "resolution": [2, 1, 2],
                "sh": [
                    [[0, 0, 0, 0.2], [0, 0, 0, 0.3], [0, 0, 0, 0.4], [0, 0, 0, 0],
                     [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 1]],
                    [[0, 0, 0, 0.5], [0, 0, 0, 0.6], [0, 0, 0, 0.7], [0, 0, 0, 0],
                     [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 1]],
                    [[0, 0, 0, 0.8], [0, 0, 0, 0.9], [0, 0, 0, 1.0], [0, 0, 0, 0],
                     [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 1]],
                    [[0, 0, 0, 1.1], [0, 0, 0, 1.2], [0, 0, 0, 1.3], [0, 0, 0, 0],
                     [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 1]]
                ]
            }],
            "instanceGroups": [{
                "name": "rocks",
                "mesh": "rock",
                "material": "rock_mat",
                "count": 1,
                "transforms": "rocks.ecsinst",
                "probe": { "mode": "proxyVolume", "volume": "room" }
            }]
        }
    })");

    EcsSidecar sidecar;
    std::string error;
    REQUIRE(loadEcsSidecar(path, sidecar, &error));
    CHECK(error.empty());
    REQUIRE(sidecar.probeVolumes.size() == 1);
    CHECK(sidecar.probeVolumes[0].name == "room");
    CHECK(sidecar.probeVolumes[0].resolution[0] == 2);
    CHECK(sidecar.probeVolumes[0].resolution[1] == 1);
    CHECK(sidecar.probeVolumes[0].resolution[2] == 2);
    REQUIRE(sidecar.probeVolumes[0].sh.size() == 4);
    CHECK(sidecar.probeVolumes[0].sh[3].sh[0].w == doctest::Approx(1.1f));
    REQUIRE(sidecar.instanceGroups.size() == 1);
    CHECK(sidecar.instanceGroups[0].probeUsage ==
          hbg::ecs_lighting::ProbeUsage::ProxyVolume);
    CHECK(sidecar.instanceGroups[0].probeVolume == "room");
}

TEST_CASE("loadEcsSidecar rejects invalid light probe proxy volumes") {
    const auto load = [](const std::string& contents, EcsSidecar& sidecar,
                         std::string& error) {
        return loadEcsSidecar(writeSidecar(contents), sidecar, &error);
    };

    EcsSidecar sidecar;
    std::string error;
    CHECK_FALSE(load(R"({
        "ecs": {
            "probeVolumes": [
                {"name": "room", "min": [0, 0, 0], "max": [1, 1, 1], "resolution": [1, 1, 1],
                 "sh": [[[0, 0, 0, 1], [0, 0, 0, 1], [0, 0, 0, 1], [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 1]]]},
                {"name": "room", "min": [0, 0, 0], "max": [1, 1, 1], "resolution": [1, 1, 1],
                 "sh": [[[0, 0, 0, 1], [0, 0, 0, 1], [0, 0, 0, 1], [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 1]]]}
            ]
        }
    })", sidecar, error));
    CHECK(error.find("duplicate") != std::string::npos);

    sidecar = {};
    error.clear();
    CHECK_FALSE(load(R"({
        "ecs": {
            "probeVolumes": [{"name": "room", "min": [0, 0, 0], "max": [1, 1, 1],
                "resolution": [2, 2, 2],
                "sh": [[[0, 0, 0, 1], [0, 0, 0, 1], [0, 0, 0, 1], [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 1]]]}]
        }
    })", sidecar, error));
    CHECK(error.find("requires 8 SH entries") != std::string::npos);

    sidecar = {};
    error.clear();
    CHECK_FALSE(load(R"({
        "ecs": {
            "probeVolumes": [{"name": "room", "min": [0, 0, 0], "max": [1, 1, 1],
                "resolution": [1, 1, 1],
                "sh": [[[0, 0, 0, 1], [0, 0, 0, 1], [0, 0, 0, 1], [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 1]]]}],
            "instanceGroups": [{"name": "rocks", "mesh": "rock", "material": "rock_mat",
                "count": 1, "transforms": "rocks.ecsinst",
                "probe": {"mode": "proxyVolume", "volume": "missing"}}]
        }
    })", sidecar, error));
    CHECK(error.find("unknown probe volume") != std::string::npos);
}

TEST_CASE("loadEcsSidecar rejects custom probes without SH") {
    const std::filesystem::path path = writeSidecar(R"({
        "ecs": {
            "instanceGroups": [{
                "name": "custom",
                "mesh": "rock",
                "material": "rock_mat",
                "count": 1,
                "transforms": "custom.ecsinst",
                "probe": "custom"
            }]
        }
    })");

    EcsSidecar sidecar;
    std::string error;
    CHECK_FALSE(loadEcsSidecar(path, sidecar, &error));
    CHECK(error.find("requires sh") != std::string::npos);
}
