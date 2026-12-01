#include "ecs/components.h"
#include "ecs_render/material_property_registry.h"

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

struct TestColor {
    std::array<float, 4> value{};
};

struct TestColorWide {
    std::array<float, 8> value{};
};

} // namespace

using hbg::ecs_render::MaterialPropertyRegistry;
using hbg::ecs_render::materialPropertyNameId;
using hbg::ecs_render::materialPropertyTypeId;

TEST_CASE("MaterialPropertyRegistry registers HDRP built-in properties") {
    MaterialPropertyRegistry registry;

    CHECK(registry.properties().size() >= 5);
    const auto* baseColor =
        registry.findByName(materialPropertyNameId("_BaseColor"));
    REQUIRE(baseColor != nullptr);
    CHECK(baseColor->typeId == materialPropertyTypeId<hbg::ecs::HDRPMaterialPropertyBaseColor>());
    CHECK(baseColor->cpuSize == sizeof(hbg::ecs::HDRPMaterialPropertyBaseColor));
    CHECK(baseColor->gpuSize == sizeof(hbg::ecs::HDRPMaterialPropertyBaseColor));
    CHECK(baseColor->overrideable);
    CHECK(registry.name(*baseColor) == "_BaseColor");
    CHECK(registry.writable(*baseColor));

    const auto* emissive =
        registry.findByName(materialPropertyNameId("_EmissiveColor"));
    REQUIRE(emissive != nullptr);
    CHECK(emissive->cpuSize == sizeof(hbg::Vec3));
    CHECK(emissive->gpuSize == sizeof(hbg::Vec3));

    const auto* alphaCutoff = registry.findByType(
        materialPropertyTypeId<hbg::ecs::HDRPMaterialPropertyAlphaCutoff>());
    REQUIRE(alphaCutoff != nullptr);
    CHECK(alphaCutoff->cpuSize == sizeof(float));
    CHECK(alphaCutoff->gpuSize == sizeof(float));

    const auto* sh = registry.findByName("unity_SHCoefficients");
    REQUIRE(sh != nullptr);
    CHECK_FALSE(sh->overrideable);
    CHECK(registry.name(*sh) == "unity_SHCoefficients");

    CHECK(registry.findByType(materialPropertyTypeId<hbg::ecs::HDRPMaterialPropertyMetallic>()) !=
          nullptr);
    CHECK(registry.findByType(materialPropertyTypeId<hbg::ecs::HDRPMaterialPropertySmoothness>()) !=
          nullptr);

    const auto* lodFade = registry.findByName("unity_LODFade");
    REQUIRE(lodFade != nullptr);
    CHECK(lodFade->typeId ==
          materialPropertyTypeId<hbg::ecs::BuiltinMaterialPropertyUnity_LODFade>());
    CHECK_FALSE(lodFade->overrideable);
}

TEST_CASE("MaterialPropertyRegistry registers custom properties and GPU size overrides") {
    MaterialPropertyRegistry registry;

    REQUIRE(registry.registerProperty<TestColor>("_TestColor"));
    const auto* property = registry.findByType(materialPropertyTypeId<TestColor>());
    REQUIRE(property != nullptr);
    CHECK(property->nameId == materialPropertyNameId("_TestColor"));
    CHECK(property->cpuSize == sizeof(TestColor));
    CHECK(property->gpuSize == sizeof(TestColor));

    REQUIRE(registry.registerProperty<TestColorWide>("_TestColorWide", 48));
    const auto* wide = registry.findByType(materialPropertyTypeId<TestColorWide>());
    REQUIRE(wide != nullptr);
    CHECK(wide->cpuSize == sizeof(TestColorWide));
    CHECK(wide->gpuSize == 48);

    CHECK_FALSE(registry.registerProperty<TestColor>("_OtherColor"));
    CHECK_FALSE(registry.registerProperty("", 1234, 4, 4));
    CHECK_FALSE(registry.registerProperty("_Invalid", 0, 4, 4));
    CHECK_FALSE(registry.registerProperty("_InvalidSize", 1235, 0, 4));

    const hbg::ecs_render::InstanceProperty instanceProperty =
        MaterialPropertyRegistry::toInstanceProperty(*property);
    CHECK(instanceProperty.nameId == property->nameId);
    CHECK(instanceProperty.cpuSize == property->cpuSize);
    CHECK(instanceProperty.gpuSize == property->gpuSize);
    CHECK(instanceProperty.typeId == property->typeId);
}


TEST_CASE("MaterialPropertyRegistry writes and removes registered components") {
    MaterialPropertyRegistry properties;
    entt::registry registry;
    const entt::entity entity = registry.create();
    REQUIRE(properties.registerProperty<TestColor>("_TestColor"));
    const auto* property = properties.findByType(materialPropertyTypeId<TestColor>());
    REQUIRE(property != nullptr);

    const TestColor source{{0.1f, 0.2f, 0.3f, 0.4f}};
    REQUIRE(properties.writeProperty(*property, registry, entity, &source, sizeof(source)));
    CHECK(registry.get<TestColor>(entity).value == source.value);

    REQUIRE(properties.removeProperty(*property, registry, entity));
    CHECK_FALSE(registry.any_of<TestColor>(entity));
}

TEST_CASE("buildGraphicsArchetype selects registered components present on an entity") {
    MaterialPropertyRegistry properties;
    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<hbg::ecs::HDRPMaterialPropertyBaseColor>(entity);
    registry.emplace<hbg::ecs::HDRPMaterialPropertyMetallic>(entity);

    const hbg::ecs_render::GraphicsArchetype archetype =
        buildGraphicsArchetype(registry, entity, properties, 64);
    CHECK(archetype.properties().size() == 2);
    CHECK(archetype.fixedBytesPerInstance() == 64);
    CHECK(archetype.propertyBytesPerInstance() == sizeof(hbg::Vec4) + sizeof(float));
    CHECK(archetype.properties()[0].nameId <= archetype.properties()[1].nameId);

    for (const hbg::ecs_render::InstanceProperty& property : archetype.properties()) {
        CHECK((property.typeId ==
                   materialPropertyTypeId<hbg::ecs::HDRPMaterialPropertyBaseColor>() ||
               property.typeId ==
                   materialPropertyTypeId<hbg::ecs::HDRPMaterialPropertyMetallic>()));
    }

    const entt::entity empty = registry.create();
    CHECK(buildGraphicsArchetype(registry, empty, properties).properties().empty());
}

TEST_CASE("buildGraphicsArchetype supports custom registered property components") {
    MaterialPropertyRegistry properties;
    properties.clear();
    REQUIRE(properties.registerProperty<TestColor>("_TestColor"));

    entt::registry registry;
    const entt::entity entity = registry.create();
    registry.emplace<TestColor>(entity);

    const hbg::ecs_render::GraphicsArchetype archetype =
        buildGraphicsArchetype(registry, entity, properties);
    REQUIRE(archetype.properties().size() == 1);
    CHECK(archetype.properties()[0].typeId == materialPropertyTypeId<TestColor>());
    CHECK(archetype.properties()[0].nameId == materialPropertyNameId("_TestColor"));
    CHECK(properties.hasComponent(*properties.findByType(materialPropertyTypeId<TestColor>()),
                                  registry, entity));

    registry.get<TestColor>(entity).value = {1.0f, 2.0f, 3.0f, 4.0f};
    std::array<std::byte, sizeof(TestColor)> packed{};
    const auto* property = properties.findByType(materialPropertyTypeId<TestColor>());
    REQUIRE(property != nullptr);
    REQUIRE(properties.copyProperty(*property, registry, entity, packed.data(), packed.size()));
    TestColor copied{};
    std::memcpy(&copied, packed.data(), sizeof(copied));
    CHECK(copied.value == std::array<float, 4>{1.0f, 2.0f, 3.0f, 4.0f});
}

TEST_CASE("MaterialPropertyRegistry clear and name identifiers are stable") {
    CHECK(materialPropertyNameId("_BaseColor") != 0);
    CHECK(materialPropertyNameId("_BaseColor") != materialPropertyNameId("_Metallic"));

    MaterialPropertyRegistry registry;
    const std::uint32_t customType = 4242;
    REQUIRE(registry.registerProperty("_Custom", customType, 4, 4));
    CHECK(registry.findByType(customType) != nullptr);
    CHECK_FALSE(registry.writable(*registry.findByType(customType)));
    CHECK(registry.findByName("_Custom") != nullptr);
    CHECK(registry.name(*registry.findByType(customType)) == "_Custom");

    registry.clear();
    CHECK(registry.properties().empty());
    CHECK(registry.findByType(customType) == nullptr);
    CHECK(registry.findByName(materialPropertyNameId("_BaseColor")) == nullptr);
}
