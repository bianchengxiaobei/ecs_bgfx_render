#pragma once

#include "core/math.h"
#include "ecs/world.h"
#include "ecs_asset/asset_registry.h"
#include "ecs_render/material_property_registry.h"

#include <cstddef>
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

    bool operator==(const MaterialPropertyOverride&) const = default;
};

struct MaterialOverride {
    std::string name;
    std::string baseMaterial;
    std::vector<MaterialPropertyOverride> properties;

    bool operator==(const MaterialOverride&) const = default;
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
bool validateMaterialPropertyOverride(
    const MaterialPropertyOverride& property,
    const ecs_render::MaterialPropertyRegistry& properties,
    std::string* error = nullptr);
bool validateMaterialOverrides(std::span<const MaterialOverride> overrides,
                               const ecs_render::MaterialPropertyRegistry& properties,
                               std::string* error = nullptr);
bool validateMaterialOverrides(std::span<const MaterialOverride> overrides,
                               const AssetRegistry& assets,
                               const ecs_render::MaterialPropertyRegistry& properties,
                               std::string* error = nullptr);
bool validateMaterialOverrides(std::span<const MaterialOverride> overrides,
                               const AssetRegistry& assets, std::string* error = nullptr);
bool applyMaterialOverride(ecs::World& world, entt::entity entity,
                           const MaterialOverride& materialOverride,
                           std::string* error = nullptr);
bool applyMaterialOverride(ecs::World& world, entt::entity entity,
                           const MaterialOverride& materialOverride,
                           const ecs_render::MaterialPropertyRegistry& properties,
                           std::string* error = nullptr);
void trackMaterialOverrideProperty(ecs::World& world, entt::entity entity,
                                   std::uint32_t propertyTypeId);
void clearMaterialOverrideProperties(ecs::World& world, entt::entity entity);
void clearMaterialOverrideProperties(
    ecs::World& world, entt::entity entity,
    const ecs_render::MaterialPropertyRegistry& properties);

class MaterialOverrideHistory {
  public:
    static constexpr std::size_t kMaxEntries = 64;

    void clear() noexcept;
    void commit(std::span<const MaterialOverride> overrides, std::size_t selection);
    bool undo(std::vector<MaterialOverride>& overrides, std::size_t& selection);
    bool redo(std::vector<MaterialOverride>& overrides, std::size_t& selection);
    bool canUndo() const noexcept { return !m_undo.empty(); }
    bool canRedo() const noexcept { return !m_redo.empty(); }

  private:
    struct Snapshot {
        std::vector<MaterialOverride> overrides;
        std::size_t selection = 0;
    };

    std::vector<Snapshot> m_undo;
    std::vector<Snapshot> m_redo;
};

} // namespace hbg::ecs_asset
