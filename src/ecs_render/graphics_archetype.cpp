#include "ecs_render/graphics_archetype.h"

#include <algorithm>
#include <cstddef>
#include <utility>

namespace hbg::ecs_render {
namespace {

constexpr std::uint64_t align16(const std::uint64_t value) noexcept {
    return (value + 15ull) & ~15ull;
}

} // namespace

GraphicsArchetype::GraphicsArchetype(std::vector<InstanceProperty> properties,
                                     const std::uint32_t fixedBytesPerInstance)
    : m_properties(std::move(properties)), m_fixedBytesPerInstance(fixedBytesPerInstance) {
    std::sort(m_properties.begin(), m_properties.end(),
              [](const InstanceProperty& lhs, const InstanceProperty& rhs) {
                  if (lhs.nameId != rhs.nameId) {
                      return lhs.nameId < rhs.nameId;
                  }
                  return lhs.typeId < rhs.typeId;
              });

    std::uint64_t propertyBytes = 0;
    for (const InstanceProperty& property : m_properties) {
        propertyBytes += property.gpuSize;
    }
    m_propertyBytesPerInstance = static_cast<std::uint32_t>(propertyBytes);

    computeLayoutId();
}

std::uint32_t GraphicsArchetype::maxEntitiesPerBatch(const std::uint32_t maxBytes) const noexcept {
    if (maxBytes <= m_fixedBytesPerInstance) {
        return 1;
    }

    const std::uint64_t available = static_cast<std::uint64_t>(maxBytes) - m_fixedBytesPerInstance;
    const std::uint64_t bytesPerEntity =
        std::max<std::uint64_t>(1, m_propertyBytesPerInstance);
    const std::uint64_t maxEntities = available / bytesPerEntity;

    if (maxEntities == 0) {
        return 1;
    }
    return static_cast<std::uint32_t>(
        std::min<std::uint64_t>(maxEntities, UINT32_MAX));
}

std::uint32_t GraphicsArchetype::maxEntitiesForBatchBytes(
    const std::uint32_t maxBytes) const noexcept {
    if (m_fixedBytesPerInstance == 0 && m_propertyBytesPerInstance == 0) {
        return UINT32_MAX;
    }

    std::uint32_t low = 0;
    const std::uint64_t byFixed =
        m_fixedBytesPerInstance != 0
            ? static_cast<std::uint64_t>(maxBytes) / m_fixedBytesPerInstance + 1
            : static_cast<std::uint64_t>(maxBytes) + 1;
    std::uint32_t high = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(UINT32_MAX, byFixed));
    while (low < high) {
        const std::uint32_t middle = low + (high - low + 1) / 2;
        if (batchBytes(middle) <= maxBytes) {
            low = middle;
        } else {
            high = middle - 1;
        }
    }
    return low;
}

std::vector<PropertyStream> GraphicsArchetype::propertyStreams(
    const std::uint32_t numInstances) const {
    std::vector<PropertyStream> streams;
    streams.reserve(m_properties.size());

    std::uint64_t offset = 0;
    for (const InstanceProperty& property : m_properties) {
        const std::uint64_t sizeBytes =
            align16(static_cast<std::uint64_t>(property.gpuSize) * numInstances);
        streams.push_back(
            PropertyStream{property.nameId, property.typeId, offset, sizeBytes});
        offset += sizeBytes;
    }
    return streams;
}

std::uint64_t GraphicsArchetype::batchPropertyBytes(
    const std::uint32_t numInstances) const noexcept {
    std::uint64_t bytes = 0;
    for (const InstanceProperty& property : m_properties) {
        bytes += align16(static_cast<std::uint64_t>(property.gpuSize) * numInstances);
    }
    return bytes;
}

std::uint64_t GraphicsArchetype::batchBytes(const std::uint32_t numInstances) const noexcept {
    return static_cast<std::uint64_t>(m_fixedBytesPerInstance) * numInstances +
           batchPropertyBytes(numInstances);
}

void GraphicsArchetype::computeLayoutId() noexcept {
    std::uint64_t hash = 1469598103934665603ull;

    auto mix = [&hash](const std::uint64_t value) {
        hash ^= value;
        hash *= 1099511628211ull;
    };

    mix(m_fixedBytesPerInstance);
    for (const InstanceProperty& property : m_properties) {
        mix(property.nameId);
        mix(property.gpuSize);
        mix(property.cpuSize);
        mix(property.typeId);
    }

    m_layoutId = static_cast<std::uint32_t>(hash ^ (hash >> 32));
    if (m_layoutId == 0) {
        m_layoutId = 1;
    }
}

std::uint32_t GraphicsArchetypeRegistry::findOrAdd(GraphicsArchetype archetype) {
    const auto it = std::find(m_archetypes.begin(), m_archetypes.end(), archetype);
    if (it != m_archetypes.end()) {
        return static_cast<std::uint32_t>(std::distance(m_archetypes.begin(), it));
    }

    m_archetypes.push_back(std::move(archetype));
    return static_cast<std::uint32_t>(m_archetypes.size() - 1);
}

} // namespace hbg::ecs_render

