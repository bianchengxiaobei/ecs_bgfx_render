#include "ecs_asset/material_override.h"

#include "ecs/components.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_set>
#include <utility>

namespace hbg::ecs_asset {
namespace {

using json = nlohmann::json;

bool setError(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

bool readProperty(const json& value, const std::string& name, const std::size_t index,
                  MaterialPropertyOverride& property, std::string* error) {
    property.name = name;
    if (value.is_number()) {
        property.value = Vec4(value.get<float>(), 0.0f, 0.0f, 0.0f);
        property.componentCount = 1;
        return true;
    }
    if (!value.is_array()) {
        return setError(error, "materialOverrides[" + std::to_string(index) +
                                   "].properties." + name + " must be a number or array");
    }
    if (value.empty() || value.size() > 4) {
        return setError(error, "materialOverrides[" + std::to_string(index) +
                                   "].properties." + name + " must have 1 to 4 components");
    }

    float components[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    for (std::size_t component = 0; component < value.size(); ++component) {
        const json& scalar = value[component];
        if (!scalar.is_number()) {
            return setError(error, "materialOverrides[" + std::to_string(index) +
                                       "].properties." + name +
                                       " components must be numbers");
        }
        components[component] = scalar.get<float>();
    }

    property.value = Vec4(components[0], components[1], components[2], components[3]);
    property.componentCount = static_cast<std::uint8_t>(value.size());
    return true;
}

bool applySet(std::string* error, std::unordered_set<std::string>& names,
              const std::string& name, const std::string& owner) {
    if (name.empty()) {
        return setError(error, owner + " property name must not be empty");
    }
    if (!names.insert(name).second) {
        return setError(error, owner + " contains duplicate property '" + name + "'");
    }
    return true;
}

} // namespace

bool parseMaterialOverrides(const std::string_view jsonText,
                            std::vector<MaterialOverride>& overrides,
                            std::string* error) {
    overrides.clear();
    json root;
    try {
        root = json::parse(jsonText.begin(), jsonText.end());
    } catch (const json::exception& exception) {
        return setError(error, std::string("material override JSON parse failed: ") +
                                   exception.what());
    }

    if (!root.is_object()) {
        return setError(error, "material override JSON root must be an object");
    }
    const auto materialOverrides = root.find("materialOverrides");
    if (materialOverrides == root.end()) {
        return setError(error, "material override JSON requires materialOverrides");
    }
    if (!materialOverrides->is_array()) {
        return setError(error, "materialOverrides must be an array");
    }

    std::unordered_set<std::string> overrideNames;
    overrides.reserve(materialOverrides->size());
    for (std::size_t index = 0; index < materialOverrides->size(); ++index) {
        const json& value = (*materialOverrides)[index];
        if (!value.is_object()) {
            return setError(error, "materialOverrides[" + std::to_string(index) +
                                       "] must be an object");
        }

        MaterialOverride materialOverride;
        const auto name = value.find("name");
        if (name == value.end() || !name->is_string() || name->get<std::string>().empty()) {
            return setError(error, "materialOverrides[" + std::to_string(index) +
                                       "].name is required");
        }
        materialOverride.name = name->get<std::string>();
        if (!overrideNames.insert(materialOverride.name).second) {
            return setError(error, "duplicate material override name '" +
                                       materialOverride.name + "'");
        }

        const auto baseMaterial = value.find("baseMaterial");
        if (baseMaterial == value.end() || !baseMaterial->is_string() ||
            baseMaterial->get<std::string>().empty()) {
            return setError(error, "materialOverrides[" + std::to_string(index) +
                                       "].baseMaterial is required");
        }
        materialOverride.baseMaterial = baseMaterial->get<std::string>();

        const auto properties = value.find("properties");
        if (properties != value.end()) {
            if (!properties->is_object()) {
                return setError(error, "materialOverrides[" + std::to_string(index) +
                                           "].properties must be an object");
            }
            std::unordered_set<std::string> propertyNames;
            materialOverride.properties.reserve(properties->size());
            for (auto property = properties->begin(); property != properties->end(); ++property) {
                const std::string owner = "materialOverrides[" + std::to_string(index) + "]";
                if (!applySet(error, propertyNames, property.key(), owner)) {
                    return false;
                }
                MaterialPropertyOverride parsedProperty;
                if (!readProperty(property.value(), property.key(), index, parsedProperty,
                                  error)) {
                    return false;
                }
                materialOverride.properties.push_back(std::move(parsedProperty));
            }
        }

        overrides.push_back(std::move(materialOverride));
    }
    return true;
}

bool loadMaterialOverrides(const std::filesystem::path& path,
                           std::vector<MaterialOverride>& overrides,
                           std::string* error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return setError(error, "failed to open material override JSON: " + path.string());
    }
    const std::string text((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
    if (file.bad()) {
        return setError(error, "failed to read material override JSON: " + path.string());
    }
    return parseMaterialOverrides(text, overrides, error);
}

bool saveMaterialOverrides(const std::filesystem::path& path,
                           const std::span<const MaterialOverride> overrides,
                           std::string* error) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) {
        return setError(error, "failed to open material override JSON for writing: " +
                                   path.string());
    }
    const std::string text = materialOverridesToJson(overrides);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    if (!file) {
        return setError(error, "failed to write material override JSON: " + path.string());
    }
    return true;
}

std::string materialOverridesToJson(const std::span<const MaterialOverride> overrides) {
    json root;
    root["materialOverrides"] = json::array();
    for (const MaterialOverride& materialOverride : overrides) {
        json entry;
        entry["name"] = materialOverride.name;
        entry["baseMaterial"] = materialOverride.baseMaterial;
        json properties = json::object();
        for (const MaterialPropertyOverride& property : materialOverride.properties) {
            if (property.componentCount <= 1) {
                properties[property.name] = property.value.x;
            } else {
                json values = json::array();
                const float components[4] = {property.value.x, property.value.y,
                                             property.value.z, property.value.w};
                for (std::uint8_t component = 0;
                     component < std::min<std::uint8_t>(property.componentCount, 4);
                     ++component) {
                    values.push_back(components[component]);
                }
                properties[property.name] = std::move(values);
            }
        }
        entry["properties"] = std::move(properties);
        root["materialOverrides"].push_back(std::move(entry));
    }
    return root.dump(2) + "\n";
}

bool validateMaterialOverrides(const std::span<const MaterialOverride> overrides,
                               const AssetRegistry& assets, std::string* error) {
    std::unordered_set<std::string> names;
    for (const MaterialOverride& materialOverride : overrides) {
        if (materialOverride.name.empty()) {
            return setError(error, "material override name must not be empty");
        }
        if (!names.insert(materialOverride.name).second) {
            return setError(error, "duplicate material override name '" +
                                       materialOverride.name + "'");
        }
        if (!assets.findMaterial(materialOverride.baseMaterial).valid()) {
            return setError(error, "material override '" + materialOverride.name +
                                       "' references unknown material '" +
                                       materialOverride.baseMaterial + "'");
        }
    }
    return true;
}

bool applyMaterialOverride(ecs::World& world, const entt::entity entity,
                           const MaterialOverride& materialOverride,
                           const ecs_render::MaterialPropertyRegistry& properties,
                           std::string* error) {
    entt::registry& registry = world.registry();
    if (!registry.valid(entity)) {
        return setError(error, "material override '" + materialOverride.name +
                                   "' targets an invalid entity");
    }

    for (const MaterialPropertyOverride& property : materialOverride.properties) {
        const ecs_render::MaterialPropertyType* type =
            properties.findByName(ecs_render::materialPropertyNameId(property.name));
        if (type == nullptr || type->cpuSize == 0) {
            continue;
        }

        Vec4 value = property.value;
        const bool baseColor =
            type->nameId == ecs_render::materialPropertyNameId("_BaseColor");
        if (baseColor && property.componentCount < 4) {
            value.w = 1.0f;
        }

        std::vector<std::byte> data(type->cpuSize, std::byte{0});
        const std::size_t valueBytes =
            std::min<std::size_t>(type->cpuSize,
                                  sizeof(float) * (baseColor ? 4u : property.componentCount));
        const float components[4] = {value.x, value.y, value.z, value.w};
        std::memcpy(data.data(), components, valueBytes);
        properties.writeProperty(*type, registry, entity, data.data(), data.size());
    }
    return true;
}

bool applyMaterialOverride(ecs::World& world, const entt::entity entity,
                           const MaterialOverride& materialOverride,
                           std::string* error) {
    const ecs_render::MaterialPropertyRegistry properties;
    return applyMaterialOverride(world, entity, materialOverride, properties, error);
}

void clearMaterialOverrideProperties(
    ecs::World& world, const entt::entity entity,
    const ecs_render::MaterialPropertyRegistry& properties) {
    entt::registry& registry = world.registry();
    if (!registry.valid(entity)) {
        return;
    }
    for (const ecs_render::MaterialPropertyType& property : properties.properties()) {
        properties.removeProperty(property, registry, entity);
    }
}

void clearMaterialOverrideProperties(ecs::World& world, const entt::entity entity) {
    const ecs_render::MaterialPropertyRegistry properties;
    clearMaterialOverrideProperties(world, entity, properties);
}

} // namespace hbg::ecs_asset
