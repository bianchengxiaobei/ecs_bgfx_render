#include "ecs_render/material_property_registry.h"

#include "ecs/components.h"
#include "ecs_render/generated/instance_properties.h"

#include <algorithm>
#include <utility>

namespace hbg::ecs_render {

std::uint32_t materialPropertyNameId(const std::string_view name) noexcept {
    std::uint32_t hash = 2166136261u;
    for (const unsigned char value : name) {
        hash ^= value;
        hash *= 16777619u;
    }
    return hash == 0 ? 1u : hash;
}

MaterialPropertyRegistry::MaterialPropertyRegistry() {
    registerBuiltins();
}

void MaterialPropertyRegistry::clear() noexcept {
    m_properties.clear();
    m_names.clear();
    m_predicates.clear();
    m_copiers.clear();
    m_writers.clear();
    m_removers.clear();
    m_byType.clear();
    m_byName.clear();
}

bool MaterialPropertyRegistry::registerProperty(const std::string_view name,
                                                const std::uint32_t typeId,
                                                const std::uint16_t cpuSize,
                                                const std::uint16_t gpuSize,
                                                const bool overrideable) {
    return registerProperty(name, typeId, cpuSize, gpuSize, overrideable, nullptr, nullptr,
                            nullptr, nullptr);
}

bool MaterialPropertyRegistry::registerProperty(const std::string_view name,
                                                const std::uint32_t typeId,
                                                const std::uint16_t cpuSize,
                                                const std::uint16_t gpuSize,
                                                const bool overrideable,
                                                const ComponentPredicate predicate,
                                                const ComponentCopier copier,
                                                const ComponentWriter writer,
                                                const ComponentRemover remover) {
    if (name.empty() || typeId == 0 || cpuSize == 0 || gpuSize == 0) {
        return false;
    }

    const std::uint32_t nameId = materialPropertyNameId(name);
    const auto existingType = m_byType.find(typeId);
    if (existingType != m_byType.end()) {
        const std::size_t index = existingType->second;
        if (predicate != nullptr) {
            m_predicates[index] = predicate;
        }
        if (copier != nullptr) {
            m_copiers[index] = copier;
        }
        const MaterialPropertyType& existing = m_properties[index];
        return existing.nameId == nameId && existing.cpuSize == cpuSize &&
               existing.gpuSize == gpuSize;
    }

    const std::size_t index = m_properties.size();
    m_properties.push_back(
        MaterialPropertyType{typeId, nameId, cpuSize, gpuSize, overrideable});
    m_names.emplace_back(name);
    m_predicates.push_back(predicate);
    m_copiers.push_back(copier);
    m_writers.push_back(writer);
    m_removers.push_back(remover);
    m_byType.emplace(typeId, index);
    m_byName.emplace(nameId, index);
    return true;
}

const MaterialPropertyType* MaterialPropertyRegistry::findByType(
    const std::uint32_t typeId) const {
    const auto it = m_byType.find(typeId);
    return it != m_byType.end() ? &m_properties[it->second] : nullptr;
}

const MaterialPropertyType* MaterialPropertyRegistry::findByName(
    const std::uint32_t nameId) const {
    const auto it = m_byName.find(nameId);
    return it != m_byName.end() ? &m_properties[it->second] : nullptr;
}

const MaterialPropertyType* MaterialPropertyRegistry::findByName(
    const std::string_view name) const {
    return findByName(materialPropertyNameId(name));
}

std::string_view MaterialPropertyRegistry::name(
    const MaterialPropertyType& property) const {
    const auto it = m_byType.find(property.typeId);
    return it != m_byType.end() ? std::string_view(m_names[it->second])
                                : std::string_view{};
}

bool MaterialPropertyRegistry::writable(const MaterialPropertyType& property) const {
    const auto it = m_byType.find(property.typeId);
    return it != m_byType.end() && m_writers[it->second] != nullptr &&
           m_removers[it->second] != nullptr;
}

std::uint32_t instancePropertyMask(const GraphicsArchetype& archetype) noexcept {
    const std::uint32_t baseColorNameId =
        materialPropertyNameId(generated::kBaseColorName);
    const std::uint32_t emissiveColorNameId =
        materialPropertyNameId(generated::kEmissiveColorName);
    const std::uint32_t alphaCutoffNameId =
        materialPropertyNameId(generated::kAlphaCutoffName);
    const std::uint32_t metallicNameId =
        materialPropertyNameId(generated::kMetallicName);
    const std::uint32_t smoothnessNameId =
        materialPropertyNameId(generated::kSmoothnessName);
    const std::uint32_t lightmapSTNameId =
        materialPropertyNameId(generated::kUnityLightmapSTName);
    const std::uint32_t lightmapIndexNameId =
        materialPropertyNameId(generated::kUnityLightmapIndexName);
    const std::uint32_t shCoefficientsNameId =
        materialPropertyNameId(generated::kUnitySHCoefficientsName);
    const std::uint32_t lodFadeNameId =
        materialPropertyNameId(generated::kUnityLODFadeName);
    std::uint32_t mask = 0;
    for (const InstanceProperty& property : archetype.properties()) {
        if (property.nameId == baseColorNameId) {
            mask |= kInstanceBaseColorPropertyMask;
        } else if (property.nameId == emissiveColorNameId) {
            mask |= kInstanceEmissiveColorPropertyMask;
        } else if (property.nameId == alphaCutoffNameId) {
            mask |= kInstanceAlphaCutoffPropertyMask;
        } else if (property.nameId == metallicNameId) {
            mask |= kInstanceMetallicPropertyMask;
        } else if (property.nameId == smoothnessNameId) {
            mask |= kInstanceSmoothnessPropertyMask;
        } else if (property.nameId == lightmapSTNameId ||
                   property.nameId == lightmapIndexNameId) {
            mask |= kInstanceLightmapPropertyMask;
        } else if (property.nameId == shCoefficientsNameId) {
            mask |= kInstanceSHPropertyMask;
        } else if (property.nameId == lodFadeNameId) {
            mask |= kInstanceLODFadePropertyMask;
        }
    }
    return mask;
}

InstanceProperty MaterialPropertyRegistry::toInstanceProperty(
    const MaterialPropertyType& property) noexcept {
    return InstanceProperty{property.nameId, property.gpuSize, property.cpuSize, property.typeId};
}

bool MaterialPropertyRegistry::hasComponent(const MaterialPropertyType& property,
                                            const entt::registry& registry,
                                            const entt::entity entity) const {
    const auto it = m_byType.find(property.typeId);
    if (it == m_byType.end()) {
        return false;
    }
    const ComponentPredicate predicate = m_predicates[it->second];
    return predicate != nullptr && predicate(registry, entity);
}

bool MaterialPropertyRegistry::copyProperty(const MaterialPropertyType& property,
                                            const entt::registry& registry,
                                            const entt::entity entity, void* destination,
                                            const std::size_t destinationSize) const {
    const auto it = m_byType.find(property.typeId);
    if (it == m_byType.end() || destination == nullptr ||
        destinationSize < property.gpuSize) {
        return false;
    }

    const ComponentCopier copier = m_copiers[it->second];
    if (copier == nullptr) {
        return false;
    }

    std::memset(destination, 0, property.gpuSize);
    const std::size_t copyBytes = std::min<std::size_t>(property.cpuSize, property.gpuSize);
    return copier(registry, entity, destination, copyBytes);
}

bool MaterialPropertyRegistry::writeProperty(const MaterialPropertyType& property,
                                             entt::registry& registry,
                                             const entt::entity entity, const void* source,
                                             const std::size_t sourceSize) const {
    const auto it = m_byType.find(property.typeId);
    if (it == m_byType.end() || source == nullptr || sourceSize < property.cpuSize) {
        return false;
    }
    const ComponentWriter writer = m_writers[it->second];
    if (writer == nullptr) {
        return false;
    }
    writer(registry, entity, source);
    return true;
}

bool MaterialPropertyRegistry::removeProperty(const MaterialPropertyType& property,
                                              entt::registry& registry,
                                              const entt::entity entity) const {
    const auto it = m_byType.find(property.typeId);
    if (it == m_byType.end()) {
        return false;
    }
    const ComponentRemover remover = m_removers[it->second];
    if (remover == nullptr) {
        return false;
    }
    remover(registry, entity);
    return true;
}

void MaterialPropertyRegistry::registerBuiltins() {
    registerProperty<ecs::HDRPMaterialPropertyBaseColor>(generated::kBaseColorName);
    registerProperty<ecs::HDRPMaterialPropertyEmissiveColor>(generated::kEmissiveColorName);
    registerProperty<ecs::HDRPMaterialPropertyAlphaCutoff>(generated::kAlphaCutoffName);
    registerProperty<ecs::HDRPMaterialPropertyMetallic>(generated::kMetallicName);
    registerProperty<ecs::HDRPMaterialPropertySmoothness>(generated::kSmoothnessName);
    registerProperty<ecs::BuiltinMaterialPropertyUnity_LightmapST>(
        generated::kUnityLightmapSTName, -1, false);
    registerProperty<ecs::BuiltinMaterialPropertyUnity_LightmapIndex>(
        generated::kUnityLightmapIndexName, -1, false);
    registerProperty<ecs::BuiltinMaterialPropertyUnity_SHCoefficients>(
        generated::kUnitySHCoefficientsName, -1, false);
    registerProperty<ecs::BuiltinMaterialPropertyUnity_LODFade>(
        generated::kUnityLODFadeName, -1, false);
}

GraphicsArchetype buildGraphicsArchetype(const entt::registry& registry,
                                         const entt::entity entity,
                                         const MaterialPropertyRegistry& properties,
                                         const std::uint32_t fixedBytesPerInstance) {
    std::vector<InstanceProperty> instanceProperties;
    instanceProperties.reserve(properties.properties().size());

    for (const MaterialPropertyType& property : properties.properties()) {
        if (properties.hasComponent(property, registry, entity)) {
            instanceProperties.push_back(MaterialPropertyRegistry::toInstanceProperty(property));
        }
    }

    return GraphicsArchetype(std::move(instanceProperties), fixedBytesPerInstance);
}

} // namespace hbg::ecs_render
