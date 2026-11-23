#pragma once

#include "core/math.h"
#include "ecs/world.h"
#include "ecs_asset/asset_registry.h"
#include "ecs_render/material_property_registry.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hbg::ecs_asset {

struct MaterialPropertyOverride {
    std::string name;
    Vec4 value{};
    std::uint8_t componentCount = 1;
};

struct MaterialOverride {
    std::string name;
    std::string baseMaterial;
    std::vector<MaterialPropertyOverride> properties;
};

bool parseMaterialOverrides(std::string_view jsonText, std::vector<MaterialOverride>& overrides,
                            std::string* error = nullptr);
bool loadMaterialOverrides(const std::filesystem::path& path,
                           std::vector<MaterialOverride>& overrides,
                           std::string* error = nullptr);
bool saveMaterialOverrides(const std::filesystem::path& path,
                           std::span<const MaterialOverride> overrides,
                           std::string* error = nullptr);
std::string materialOverridesToJson(std::span<const MaterialOverride> overrides);
bool validateMaterialOverrides(std::span<const MaterialOverride> overrides,
                               const AssetRegistry& assets, std::string* error = nullptr);
bool applyMaterialOverride(ecs::World& world, entt::entity entity,
                           const MaterialOverride& materialOverride,
                           std::string* error = nullptr);
bool applyMaterialOverride(ecs::World& world, entt::entity entity,
                           const MaterialOverride& materialOverride,
                           const ecs_render::MaterialPropertyRegistry& properties,
                           std::string* error = nullptr);
void clearMaterialOverrideProperties(ecs::World& world, entt::entity entity);
void clearMaterialOverrideProperties(
    ecs::World& world, entt::entity entity,
    const ecs_render::MaterialPropertyRegistry& properties);

} // namespace hbg::ecs_asset
