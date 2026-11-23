#include "ecs/components.h"
#include "ecs/world.h"
#include "ecs_asset/material_override.h"
#include "ecs_render/material_property_registry.h"

#include <doctest/doctest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

using hbg::ecs_asset::MaterialOverride;
using hbg::ecs_asset::MaterialPropertyOverride;
using hbg::ecs_asset::applyMaterialOverride;
using hbg::ecs_asset::clearMaterialOverrideProperties;
using hbg::ecs_asset::loadMaterialOverrides;
using hbg::ecs_asset::materialOverridesToJson;
using hbg::ecs_asset::parseMaterialOverrides;
using hbg::ecs_asset::saveMaterialOverrides;
using hbg::ecs_asset::validateMaterialOverrides;

namespace {

struct CustomMaterialProperty {
    std::array<float, 4> value{};
};

const MaterialPropertyOverride* findProperty(const MaterialOverride& materialOverride,
                                             const std::string_view name) {
    for (const MaterialPropertyOverride& property : materialOverride.properties) {
        if (property.name == name) {
            return &property;
        }
    }
    return nullptr;
}

} // namespace

TEST_CASE("MaterialOverride parses HDRP property values") {
    constexpr const char* jsonText = R"({
        "materialOverrides": [
            {
                "name": "MetalRed",
                "baseMaterial": "default",
                "properties": {
                    "_BaseColor": [0.9, 0.1, 0.2, 0.8],
                    "_EmissiveColor": [0.1, 0.2, 0.3],
                    "_AlphaCutoff": 0.4,
                    "_Metallic": 0.75,
                    "_Smoothness": 0.6
                }
            }
        ]
    })";

    std::vector<MaterialOverride> overrides;
    std::string error;
    INFO(error);
    REQUIRE(parseMaterialOverrides(jsonText, overrides, &error));
    REQUIRE(overrides.size() == 1);
    CHECK(overrides[0].name == "MetalRed");
    CHECK(overrides[0].baseMaterial == "default");
    REQUIRE(overrides[0].properties.size() == 5);

    const MaterialPropertyOverride* baseColor = findProperty(overrides[0], "_BaseColor");
    REQUIRE(baseColor != nullptr);
    CHECK(baseColor->componentCount == 4);
    CHECK(baseColor->value.x == doctest::Approx(0.9f));
    CHECK(baseColor->value.w == doctest::Approx(0.8f));

    const MaterialPropertyOverride* emissive = findProperty(overrides[0], "_EmissiveColor");
    REQUIRE(emissive != nullptr);
    CHECK(emissive->componentCount == 3);
    CHECK(emissive->value.z == doctest::Approx(0.3f));
}

TEST_CASE("MaterialOverride serializes back to JSON") {
    MaterialOverride materialOverride;
    materialOverride.name = "round_trip";
    materialOverride.baseMaterial = "default";
    materialOverride.properties = {
        {"_BaseColor", hbg::Vec4(0.1f, 0.2f, 0.3f, 0.4f), 4},
        {"_Metallic", hbg::Vec4(0.75f, 0.0f, 0.0f, 0.0f), 1},
    };

    const std::string jsonText =
        materialOverridesToJson(std::span<const MaterialOverride>(&materialOverride, 1));
    std::vector<MaterialOverride> overrides;
    std::string error;
    INFO(error);
    REQUIRE(parseMaterialOverrides(jsonText, overrides, &error));
    REQUIRE(overrides.size() == 1);
    CHECK(overrides[0].name == "round_trip");
    const MaterialPropertyOverride* metallic = findProperty(overrides[0], "_Metallic");
    REQUIRE(metallic != nullptr);
    CHECK(metallic->value.x == doctest::Approx(0.75f));
    CHECK(metallic->componentCount == 1);
}

TEST_CASE("MaterialOverride applies typed HDRP components and clears them") {
    hbg::ecs::World world;
    const entt::entity entity = world.create();

    MaterialOverride materialOverride;
    materialOverride.name = "override";
    materialOverride.baseMaterial = "default";
    materialOverride.properties = {
        {"_BaseColor", hbg::Vec4(0.1f, 0.2f, 0.3f, 1.0f), 4},
        {"_EmissiveColor", hbg::Vec4(0.4f, 0.5f, 0.6f, 0.0f), 3},
        {"_AlphaCutoff", hbg::Vec4(0.35f, 0.0f, 0.0f, 0.0f), 1},
        {"_Metallic", hbg::Vec4(0.65f, 0.0f, 0.0f, 0.0f), 1},
        {"_Smoothness", hbg::Vec4(0.45f, 0.0f, 0.0f, 0.0f), 1},
        {"_Unsupported", hbg::Vec4(1.0f, 2.0f, 3.0f, 4.0f), 4},
    };

    std::string error;
    INFO(error);
    REQUIRE(applyMaterialOverride(world, entity, materialOverride, &error));
    CHECK(world.registry().get<hbg::ecs::HDRPMaterialPropertyBaseColor>(entity).value.x ==
          doctest::Approx(0.1f));
    CHECK(world.registry().get<hbg::ecs::HDRPMaterialPropertyEmissiveColor>(entity).value.z ==
          doctest::Approx(0.6f));
    CHECK(world.registry().get<hbg::ecs::HDRPMaterialPropertyAlphaCutoff>(entity).value ==
          doctest::Approx(0.35f));
    CHECK(world.registry().get<hbg::ecs::HDRPMaterialPropertyMetallic>(entity).value ==
          doctest::Approx(0.65f));
    CHECK(world.registry().get<hbg::ecs::HDRPMaterialPropertySmoothness>(entity).value ==
          doctest::Approx(0.45f));

    clearMaterialOverrideProperties(world, entity);
    CHECK_FALSE(world.registry().any_of<hbg::ecs::HDRPMaterialPropertyBaseColor>(entity));
    CHECK_FALSE(world.registry().any_of<hbg::ecs::HDRPMaterialPropertyEmissiveColor>(entity));
    CHECK_FALSE(world.registry().any_of<hbg::ecs::HDRPMaterialPropertyAlphaCutoff>(entity));
    CHECK_FALSE(world.registry().any_of<hbg::ecs::HDRPMaterialPropertyMetallic>(entity));
    CHECK_FALSE(world.registry().any_of<hbg::ecs::HDRPMaterialPropertySmoothness>(entity));
}


TEST_CASE("MaterialOverride applies custom registered property components") {
    hbg::ecs::World world;
    const entt::entity entity = world.create();

    hbg::ecs_render::MaterialPropertyRegistry properties;
    properties.clear();
    REQUIRE(properties.registerProperty<CustomMaterialProperty>("_CustomColor"));

    MaterialOverride materialOverride;
    materialOverride.name = "custom";
    materialOverride.baseMaterial = "default";
    materialOverride.properties = {
        {"_CustomColor", hbg::Vec4(0.25f, 0.5f, 0.75f, 1.0f), 4},
    };

    std::string error;
    INFO(error);
    REQUIRE(applyMaterialOverride(world, entity, materialOverride, properties, &error));
    const CustomMaterialProperty& component = world.registry().get<CustomMaterialProperty>(entity);
    CHECK(component.value == std::array<float, 4>{0.25f, 0.5f, 0.75f, 1.0f});

    clearMaterialOverrideProperties(world, entity, properties);
    CHECK_FALSE(world.registry().any_of<CustomMaterialProperty>(entity));
}

TEST_CASE("MaterialOverride base color without alpha defaults to opaque") {
    hbg::ecs::World world;
    const entt::entity entity = world.create();
    MaterialOverride materialOverride;
    materialOverride.name = "rgb";
    materialOverride.baseMaterial = "default";
    materialOverride.properties = {
        {"_BaseColor", hbg::Vec4(0.2f, 0.4f, 0.6f, 0.0f), 3},
    };

    std::string error;
    REQUIRE(applyMaterialOverride(world, entity, materialOverride, &error));
    CHECK(world.registry().get<hbg::ecs::HDRPMaterialPropertyBaseColor>(entity).value.w ==
          doctest::Approx(1.0f));
}

TEST_CASE("MaterialOverride validates base material references") {
    constexpr const char* jsonText = R"({
        "materialOverrides": [
            {"name": "red", "baseMaterial": "missing", "properties": {"_BaseColor": [1, 0, 0, 1]}}
        ]
    })";
    std::vector<MaterialOverride> overrides;
    std::string error;
    REQUIRE(parseMaterialOverrides(jsonText, overrides, &error));
    hbg::ecs_asset::AssetRegistry assets;
    CHECK_FALSE(validateMaterialOverrides(overrides, assets, &error));
    CHECK(error.find("missing") != std::string::npos);

    assets.addMaterial("missing", hbg::asset::Material{});
    CHECK(validateMaterialOverrides(overrides, assets, &error));
}

TEST_CASE("MaterialOverride rejects malformed overrides") {
    std::vector<MaterialOverride> overrides;
    std::string error;

    CHECK_FALSE(parseMaterialOverrides("{}", overrides, &error));
    CHECK(error.find("materialOverrides") != std::string::npos);

    CHECK_FALSE(parseMaterialOverrides(R"({"materialOverrides":[{"name":"x"}]})", overrides,
                                       &error));
    CHECK(error.find("baseMaterial") != std::string::npos);

    CHECK_FALSE(parseMaterialOverrides(
        R"({"materialOverrides":[{"name":"x","baseMaterial":"default","properties":{"_Metallic":{"value":1}}}]})",
        overrides, &error));

    CHECK_FALSE(parseMaterialOverrides(
        R"({"materialOverrides":[{"name":"x","baseMaterial":"default","properties":{"_BaseColor":[1,2,3,4,5]}}]})",
        overrides, &error));

    CHECK_FALSE(parseMaterialOverrides(
        R"({"materialOverrides":[{"name":"x","baseMaterial":"default"},{"name":"x","baseMaterial":"default"}]})",
        overrides, &error));
}

TEST_CASE("MaterialOverride loads from JSON file") {
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "hbg_material_override_test.json";
    {
        std::ofstream file(path, std::ios::binary);
        REQUIRE(file);
        file << R"({"materialOverrides":[{"name":"file","baseMaterial":"default","properties":{"_Metallic":0.5}}]})";
    }

    std::vector<MaterialOverride> overrides;
    std::string error;
    INFO(error);
    REQUIRE(loadMaterialOverrides(path, overrides, &error));
    REQUIRE(overrides.size() == 1);
    CHECK(overrides[0].name == "file");
    CHECK(overrides[0].properties[0].value.x == doctest::Approx(0.5f));

    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

TEST_CASE("MaterialOverride saves and reloads JSON file") {
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() / "hbg_material_override_save_test.json";
    MaterialOverride materialOverride;
    materialOverride.name = "saved";
    materialOverride.baseMaterial = "default";
    materialOverride.properties = {
        {"_BaseColor", hbg::Vec4(0.2f, 0.4f, 0.6f, 0.8f), 4},
        {"_Metallic", hbg::Vec4(0.75f, 0.0f, 0.0f, 0.0f), 1},
    };

    std::string error;
    INFO(error);
    REQUIRE(saveMaterialOverrides(
        path, std::span<const MaterialOverride>(&materialOverride, 1), &error));

    std::vector<MaterialOverride> overrides;
    REQUIRE(loadMaterialOverrides(path, overrides, &error));
    REQUIRE(overrides.size() == 1);
    CHECK(overrides[0].name == "saved");
    const MaterialPropertyOverride* baseColor = findProperty(overrides[0], "_BaseColor");
    REQUIRE(baseColor != nullptr);
    CHECK(baseColor->componentCount == 4);
    CHECK(baseColor->value.w == doctest::Approx(0.8f));

    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}
