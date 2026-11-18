#include "ecs_asset/sidecar.h"

#include <doctest/doctest.h>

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
