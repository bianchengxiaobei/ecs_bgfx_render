#include "ecs/components.h"
#include "ecs/world.h"
#include "ecs_asset/material_override.h"
#include "ecs_render/material_property_registry.h"

#include <doctest/doctest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <limits>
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
using hbg::ecs_asset::MaterialOverrideHistory;
using hbg::ecs_asset::saveMaterialOverrides;
using hbg::ecs_asset::trackMaterialOverrideProperty;
using hbg::ecs_asset::validateMaterialOverrides;
using hbg::ecs_asset::validateMaterialPropertyOverride;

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


TEST_CASE("MaterialOverride validates registered property names and component counts") {
    hbg::ecs_render::MaterialPropertyRegistry properties;
    MaterialOverride materialOverride;
    materialOverride.name = "validated";
    materialOverride.baseMaterial = "default";
    materialOverride.properties = {
        {"_BaseColor", hbg::Vec4(0.1f, 0.2f, 0.3f, 1.0f), 3},
        {"_EmissiveColor", hbg::Vec4(0.1f, 0.2f, 0.3f, 0.0f), 3},
        {"_Metallic", hbg::Vec4(0.5f, 0.0f, 0.0f, 0.0f), 1},
    };

    std::string error;
    INFO(error);
    CHECK(validateMaterialOverrides(
        std::span<const MaterialOverride>(&materialOverride, 1), properties, &error));

    materialOverride.properties = {
        {"_MissingProperty", hbg::Vec4(1.0f, 0.0f, 0.0f, 0.0f), 4}};
    CHECK_FALSE(validateMaterialOverrides(
        std::span<const MaterialOverride>(&materialOverride, 1), properties, &error));
    CHECK(error.find("not registered") != std::string::npos);

    materialOverride.properties = {
        {"_EmissiveColor", hbg::Vec4(1.0f, 0.0f, 0.0f, 0.0f), 4}};
    CHECK_FALSE(validateMaterialOverrides(
        std::span<const MaterialOverride>(&materialOverride, 1), properties, &error));
    CHECK(error.find("expects 3") != std::string::npos);

    materialOverride.properties = {
        {"_BaseColor", hbg::Vec4(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f, 1.0f),
         4}};
    CHECK_FALSE(validateMaterialPropertyOverride(materialOverride.properties[0], properties,
                                                  &error));
    CHECK(error.find("non-finite") != std::string::npos);

    materialOverride.properties = {
        {"unity_SHCoefficients", hbg::Vec4(0.0f, 0.0f, 0.0f, 0.0f), 4}};
    CHECK_FALSE(validateMaterialPropertyOverride(materialOverride.properties[0], properties,
                                                  &error));
    CHECK(error.find("not editable") != std::string::npos);

    materialOverride.properties = {
        {"_BaseColor", hbg::Vec4(0.1f, 0.2f, 0.3f, 1.0f), 3}};
    CHECK(validateMaterialPropertyOverride(materialOverride.properties[0], properties,
                                            &error));

    materialOverride.properties = {
        {"_Metallic", hbg::Vec4(0.0f, 0.0f, 0.0f, 0.0f), 1},
        {"_Metallic", hbg::Vec4(1.0f, 0.0f, 0.0f, 0.0f), 1}};
    CHECK_FALSE(validateMaterialOverrides(
        std::span<const MaterialOverride>(&materialOverride, 1), properties, &error));
    CHECK(error.find("duplicate property") != std::string::npos);

    hbg::ecs_render::MaterialPropertyRegistry unwritable;
    unwritable.clear();
    REQUIRE(unwritable.registerProperty("_NoWriter", 4242, 4, 4));
    MaterialPropertyOverride noWriter{"_NoWriter", hbg::Vec4(1.0f, 0.0f, 0.0f, 0.0f), 1};
    CHECK_FALSE(validateMaterialPropertyOverride(noWriter, unwritable, &error));
    CHECK(error.find("no component writer") != std::string::npos);
}

TEST_CASE("MaterialOverride rejects invalid properties before writing any component") {
    hbg::ecs::World world;
    const entt::entity entity = world.create();
    MaterialOverride materialOverride;
    materialOverride.name = "atomic";
    materialOverride.baseMaterial = "default";
    materialOverride.properties = {
        {"_BaseColor", hbg::Vec4(0.1f, 0.2f, 0.3f, 1.0f), 4},
        {"_DoesNotExist", hbg::Vec4(0.0f, 0.0f, 0.0f, 0.0f), 1},
    };

    std::string error;
    CHECK_FALSE(applyMaterialOverride(world, entity, materialOverride, &error));
    CHECK(error.find("not registered") != std::string::npos);
    CHECK_FALSE(world.registry().any_of<hbg::ecs::HDRPMaterialPropertyBaseColor>(entity));
    CHECK_FALSE(
        world.registry().any_of<hbg::ecs::MaterialOverridePropertyRecord>(entity));
}

TEST_CASE("MaterialOverride clear removes recorded overrides only") {
    hbg::ecs::World world;
    const entt::entity entity = world.create();
    hbg::ecs_render::MaterialPropertyRegistry properties;
    world.registry().emplace<hbg::ecs::BuiltinMaterialPropertyUnity_LightmapST>(entity);
    world.registry().emplace<hbg::ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(entity);

    MaterialOverride materialOverride;
    materialOverride.name = "tracked";
    materialOverride.baseMaterial = "default";
    materialOverride.properties = {
        {"_BaseColor", hbg::Vec4(0.1f, 0.2f, 0.3f, 1.0f), 4},
        {"_Metallic", hbg::Vec4(0.75f, 0.0f, 0.0f, 0.0f), 1},
    };
    std::string error;
    INFO(error);
    REQUIRE(applyMaterialOverride(world, entity, materialOverride, properties, &error));
    REQUIRE(world.registry().any_of<hbg::ecs::MaterialOverridePropertyRecord>(entity));

    clearMaterialOverrideProperties(world, entity, properties);
    CHECK_FALSE(world.registry().any_of<hbg::ecs::HDRPMaterialPropertyBaseColor>(entity));
    CHECK_FALSE(world.registry().any_of<hbg::ecs::HDRPMaterialPropertyMetallic>(entity));
    CHECK(world.registry().any_of<hbg::ecs::BuiltinMaterialPropertyUnity_LightmapST>(entity));
    CHECK(world.registry().any_of<hbg::ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
        entity));
    CHECK_FALSE(
        world.registry().any_of<hbg::ecs::MaterialOverridePropertyRecord>(entity));
}

TEST_CASE("MaterialOverride reapply replaces the previous tracked property set") {
    hbg::ecs::World world;
    const entt::entity entity = world.create();
    MaterialOverride first;
    first.name = "first";
    first.baseMaterial = "default";
    first.properties = {
        {"_BaseColor", hbg::Vec4(1.0f, 0.0f, 0.0f, 1.0f), 4},
        {"_Metallic", hbg::Vec4(1.0f, 0.0f, 0.0f, 0.0f), 1},
    };
    MaterialOverride second;
    second.name = "second";
    second.baseMaterial = "default";
    second.properties = {
        {"_EmissiveColor", hbg::Vec4(0.0f, 1.0f, 0.0f, 0.0f), 3},
    };

    std::string error;
    INFO(error);
    REQUIRE(applyMaterialOverride(world, entity, first, &error));
    REQUIRE(applyMaterialOverride(world, entity, second, &error));
    CHECK_FALSE(world.registry().any_of<hbg::ecs::HDRPMaterialPropertyBaseColor>(entity));
    CHECK_FALSE(world.registry().any_of<hbg::ecs::HDRPMaterialPropertyMetallic>(entity));
    CHECK(world.registry().any_of<hbg::ecs::HDRPMaterialPropertyEmissiveColor>(entity));
}

TEST_CASE("MaterialOverrideHistory supports bounded undo and redo") {
    MaterialOverrideHistory history;
    std::vector<MaterialOverride> overrides(1);
    overrides[0].name = "a";
    overrides[0].baseMaterial = "default";
    std::size_t selection = 0;

    history.commit(overrides, selection);
    overrides.push_back(MaterialOverride{"b", "default", {}});
    CHECK(history.canUndo());
    CHECK(history.undo(overrides, selection));
    REQUIRE(overrides.size() == 1);
    CHECK(overrides[0].name == "a");
    CHECK(history.canRedo());
    CHECK(history.redo(overrides, selection));
    REQUIRE(overrides.size() == 2);
    CHECK(overrides[1].name == "b");

    history.commit(overrides, selection);
    CHECK_FALSE(history.canRedo());
    overrides[0].name = "changed";
    CHECK(history.undo(overrides, selection));
    CHECK(overrides[0].name == "a");
    CHECK(history.canRedo());
}

TEST_CASE("MaterialOverrideHistory caps undo entries") {
    MaterialOverrideHistory history;
    std::vector<MaterialOverride> overrides(1);
    overrides[0].name = "entry";
    overrides[0].baseMaterial = "default";
    for (std::size_t index = 0; index < MaterialOverrideHistory::kMaxEntries + 8; ++index) {
        history.commit(overrides, 0);
        overrides[0].name = "entry" + std::to_string(index);
    }
    std::size_t selection = 0;
    std::size_t undos = 0;
    while (history.undo(overrides, selection)) {
        ++undos;
    }
    CHECK(undos == MaterialOverrideHistory::kMaxEntries);
}


TEST_CASE("trackMaterialOverrideProperty records inspector edits for clearing") {
    hbg::ecs::World world;
    const entt::entity entity = world.create();
    hbg::ecs_render::MaterialPropertyRegistry properties;
    const auto* baseColor =
        properties.findByName(hbg::ecs_render::materialPropertyNameId("_BaseColor"));
    REQUIRE(baseColor != nullptr);
    world.registry().emplace<hbg::ecs::HDRPMaterialPropertyBaseColor>(entity);
    world.registry().emplace<hbg::ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(entity);

    trackMaterialOverrideProperty(world, entity, baseColor->typeId);
    trackMaterialOverrideProperty(world, entity, baseColor->typeId);
    const auto& record =
        world.registry().get<hbg::ecs::MaterialOverridePropertyRecord>(entity);
    CHECK(record.propertyTypeIds.size() == 1);

    clearMaterialOverrideProperties(world, entity, properties);
    CHECK_FALSE(world.registry().any_of<hbg::ecs::HDRPMaterialPropertyBaseColor>(entity));
    CHECK(world.registry().any_of<hbg::ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
        entity));
}
