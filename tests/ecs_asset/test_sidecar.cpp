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
                "levels": [
                    { "mesh": "rock0", "screenRelativeHeight": 0.5 },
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
    REQUIRE(lod.levels.size() == 2);
    CHECK(lod.levels[0].mesh == "rock0");
    CHECK(lod.levels[0].screenRelativeHeight == doctest::Approx(0.5f));
    CHECK(lod.levels[1].mesh == "rock1");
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
