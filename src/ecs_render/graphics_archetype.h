#pragma once

#include "ecs_render/batch_key.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace hbg::ecs_render {

struct InstanceProperty {
    std::uint32_t nameId = 0;
    std::uint16_t gpuSize = 0;
    std::uint16_t cpuSize = 0;
    std::uint32_t typeId = 0;

    bool operator==(const InstanceProperty&) const = default;
};

struct PropertyStream {
    std::uint32_t nameId = 0;
    std::uint32_t typeId = 0;
    std::uint64_t offset = 0;
    std::uint64_t sizeBytes = 0;

    bool operator==(const PropertyStream&) const = default;
};

class GraphicsArchetype {
public:
    explicit GraphicsArchetype(std::vector<InstanceProperty> properties = {},
                               std::uint32_t fixedBytesPerInstance = 0);

    std::span<const InstanceProperty> properties() const noexcept { return m_properties; }
    std::uint32_t fixedBytesPerInstance() const noexcept { return m_fixedBytesPerInstance; }
    std::uint32_t propertyBytesPerInstance() const noexcept { return m_propertyBytesPerInstance; }
    std::uint32_t bytesPerInstance() const noexcept {
        return m_fixedBytesPerInstance + m_propertyBytesPerInstance;
    }

    std::uint32_t maxEntitiesPerBatch(std::uint32_t maxBytes = kMaxBytesPerBatch) const noexcept;
    std::uint32_t maxEntitiesForBatchBytes(
        std::uint32_t maxBytes = kMaxBytesPerBatch) const noexcept;
    std::vector<PropertyStream> propertyStreams(std::uint32_t numInstances) const;
    std::uint64_t batchPropertyBytes(std::uint32_t numInstances) const noexcept;
    std::uint64_t batchBytes(std::uint32_t numInstances) const noexcept;
    std::uint32_t layoutId() const noexcept { return m_layoutId; }

    bool operator==(const GraphicsArchetype&) const = default;

private:
    void computeLayoutId() noexcept;

    std::vector<InstanceProperty> m_properties;
    std::uint32_t m_fixedBytesPerInstance = 0;
    std::uint32_t m_propertyBytesPerInstance = 0;
    std::uint32_t m_layoutId = 0;
};

class GraphicsArchetypeRegistry {
public:
    std::uint32_t findOrAdd(GraphicsArchetype archetype);
    const GraphicsArchetype& at(std::uint32_t id) const { return m_archetypes[id]; }
    std::size_t count() const noexcept { return m_archetypes.size(); }
    void clear() noexcept { m_archetypes.clear(); }

private:
    std::vector<GraphicsArchetype> m_archetypes;
};

} // namespace hbg::ecs_render

