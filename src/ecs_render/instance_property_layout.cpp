#include "ecs_render/instance_property_layout.h"

#include "ecs_render/generated/instance_properties.h"
#include "ecs_render/material_property_registry.h"

#include <algorithm>
#include <cstddef>

namespace hbg::ecs_render {
namespace {

constexpr std::uint32_t alignTo(const std::uint32_t value, const std::uint32_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

bool isBuiltinTextureProperty(const std::uint32_t nameId) noexcept {
    return nameId == materialPropertyNameId(generated::kBaseColorName) ||
           nameId == materialPropertyNameId(generated::kEmissiveColorName) ||
           nameId == materialPropertyNameId(generated::kAlphaCutoffName) ||
           nameId == materialPropertyNameId(generated::kMetallicName) ||
           nameId == materialPropertyNameId(generated::kSmoothnessName) ||
           nameId == materialPropertyNameId(generated::kUnityLightmapSTName) ||
           nameId == materialPropertyNameId(generated::kUnityLightmapIndexName) ||
           nameId == materialPropertyNameId(generated::kUnitySHCoefficientsName) ||
           nameId == materialPropertyNameId(generated::kUnityLODFadeName);
}

std::uint32_t texelCountForBytes(const std::uint16_t bytes) noexcept {
    return (static_cast<std::uint32_t>(bytes) + 15u) / 16u;
}

} // namespace

InstancePropertyLayout::InstancePropertyLayout(
    const std::span<const InstanceProperty> properties) {
    m_properties.reserve(properties.size());
    for (const InstanceProperty& property : properties) {
        m_properties.push_back(
            AttributeProperty{property.nameId, property.typeId, property.gpuSize, 0});
    }
    std::sort(m_properties.begin(), m_properties.end(),
              [](const AttributeProperty& lhs, const AttributeProperty& rhs) {
                  if (lhs.nameId != rhs.nameId) {
                      return lhs.nameId < rhs.nameId;
                  }
                  return lhs.typeId < rhs.typeId;
              });

    std::uint32_t offset = 0;
    for (AttributeProperty& property : m_properties) {
        if (property.gpuSize == 0 || property.gpuSize > kMaxTextureBytes) {
            m_valid = false;
            break;
        }

        const std::uint32_t alignment = property.gpuSize >= 16 ? 16 : 4;
        std::uint32_t start = alignTo(offset, alignment);
        if (property.gpuSize < 16 && (start % 16) + property.gpuSize > 16) {
            start = alignTo(start, 16);
        }
        if (start + property.gpuSize > kMaxTextureBytes) {
            m_valid = false;
            break;
        }

        property.byteOffset = start;
        offset = start + property.gpuSize;
    }

    if (!m_valid) {
        m_properties.clear();
        m_byteSize = 0;
        m_vec4Count = 0;
        m_layoutId = 0;
        return;
    }

    m_byteSize = offset;
    m_vec4Count = (offset + 15u) / 16u;
    computeLayoutId();
}

InstancePropertyLayout InstancePropertyLayout::fromArchetype(const GraphicsArchetype& archetype) {
    return InstancePropertyLayout(archetype.properties());
}

const AttributeProperty* InstancePropertyLayout::findByName(
    const std::uint32_t nameId) const noexcept {
    for (const AttributeProperty& property : m_properties) {
        if (property.nameId == nameId) {
            return &property;
        }
    }
    return nullptr;
}

const AttributeProperty* InstancePropertyLayout::findByType(
    const std::uint32_t typeId) const noexcept {
    for (const AttributeProperty& property : m_properties) {
        if (property.typeId == typeId) {
            return &property;
        }
    }
    return nullptr;
}

std::uint32_t InstancePropertyLayout::customPropertyCount() const noexcept {
    std::uint32_t count = 0;
    for (const AttributeProperty& property : m_properties) {
        if (!isBuiltinTextureProperty(property.nameId)) {
            ++count;
        }
    }
    return count;
}

std::uint32_t InstancePropertyLayout::customTexelCount() const noexcept {
    std::uint32_t count = 0;
    for (const AttributeProperty& property : m_properties) {
        if (!isBuiltinTextureProperty(property.nameId)) {
            count += texelCountForBytes(property.gpuSize);
        }
    }
    return count;
}

std::optional<std::uint32_t> InstancePropertyLayout::textureTexelIndex(
    const std::uint32_t nameId) const noexcept {
    if (nameId == materialPropertyNameId(generated::kBaseColorName)) {
        return generated::kBaseColorTexel;
    }
    if (nameId == materialPropertyNameId(generated::kEmissiveColorName)) {
        return generated::kEmissiveColorTexel;
    }
    if (nameId == materialPropertyNameId(generated::kAlphaCutoffName)) {
        return generated::kAlphaCutoffTexel;
    }
    if (nameId == materialPropertyNameId(generated::kMetallicName)) {
        return generated::kMetallicTexel;
    }
    if (nameId == materialPropertyNameId(generated::kSmoothnessName)) {
        return generated::kSmoothnessTexel;
    }
    if (nameId == materialPropertyNameId(generated::kUnityLightmapSTName)) {
        return generated::kUnityLightmapSTTexel;
    }
    if (nameId == materialPropertyNameId(generated::kUnityLightmapIndexName)) {
        return generated::kUnityLightmapIndexTexel;
    }
    if (nameId == materialPropertyNameId(generated::kUnitySHCoefficientsName)) {
        return generated::kUnitySHCoefficientsTexel;
    }
    if (nameId == materialPropertyNameId(generated::kUnityLODFadeName)) {
        return generated::kUnityLODFadeTexel;
    }

    std::uint32_t customIndex = generated::kBuiltinTexelCount;
    for (const AttributeProperty& property : m_properties) {
        if (isBuiltinTextureProperty(property.nameId)) {
            continue;
        }
        if (property.nameId == nameId) {
            return customIndex;
        }
        customIndex += texelCountForBytes(property.gpuSize);
    }
    return std::nullopt;
}

void InstancePropertyLayout::computeLayoutId() noexcept {
    if (m_properties.empty()) {
        m_layoutId = 0;
        return;
    }

    std::uint64_t hash = 1469598103934665603ull;
    auto mix = [&hash](const std::uint64_t value) {
        hash ^= value;
        hash *= 1099511628211ull;
    };

    for (const AttributeProperty& property : m_properties) {
        mix(property.nameId);
        mix(property.typeId);
        mix(property.gpuSize);
        mix(property.byteOffset);
    }

    m_layoutId = static_cast<std::uint32_t>(hash ^ (hash >> 32));
    if (m_layoutId == 0) {
        m_layoutId = 1;
    }
}

} // namespace hbg::ecs_render
