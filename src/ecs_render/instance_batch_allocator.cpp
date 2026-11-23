#include "ecs_render/instance_batch_allocator.h"

#include "ecs_render/graphics_archetype.h"
#include "ecs_render/instance_store.h"

#include <algorithm>
#include <limits>

namespace hbg::ecs_render {

InstanceStoreBatchAllocator::InstanceStoreBatchAllocator(
    InstanceStore& store, const GraphicsArchetypeRegistry& archetypes)
    : m_store(&store), m_archetypes(&archetypes) {}

BatchGpuAllocation InstanceStoreBatchAllocator::allocate(
    const std::uint32_t graphicsArchetypeId, const std::uint32_t capacity) {
    if (m_store == nullptr || m_archetypes == nullptr || !m_store->initialized() ||
        capacity == 0 || graphicsArchetypeId >= m_archetypes->count()) {
        return {};
    }

    const GraphicsArchetype& archetype = m_archetypes->at(graphicsArchetypeId);
    const std::uint32_t stride = m_store->stride();
    if (stride == 0 || archetype.fixedBytesPerInstance() > stride ||
        capacity > std::numeric_limits<std::uint64_t>::max() / stride) {
        return {};
    }

    const std::uint64_t instanceBytes = static_cast<std::uint64_t>(capacity) * stride;
    const std::uint64_t propertyBytes = archetype.batchPropertyBytes(capacity);
    if (instanceBytes > kMaxBytesPerBatch ||
        propertyBytes > kMaxBytesPerBatch - instanceBytes) {
        return {};
    }

    const std::uint64_t bytes = instanceBytes + propertyBytes;
    const GpuAllocation allocation = m_store->allocate(bytes, 16);
    if (allocation.empty()) {
        return {};
    }

    return BatchGpuAllocation{allocation, stride, instanceBytes, propertyBytes};
}

std::uint32_t InstanceStoreBatchAllocator::maxEntitiesPerBatch(
    const std::uint32_t graphicsArchetypeId) const noexcept {
    if (m_store == nullptr || m_archetypes == nullptr || m_store->stride() == 0 ||
        graphicsArchetypeId >= m_archetypes->count()) {
        return 0;
    }
    const std::uint32_t byBytes = kMaxBytesPerBatch / m_store->stride();
    return std::min(
        m_archetypes->at(graphicsArchetypeId).maxEntitiesForBatchBytes(kMaxBytesPerBatch),
        byBytes);
}

void InstanceStoreBatchAllocator::release(const GpuAllocation allocation) {
    if (m_store != nullptr && !allocation.empty()) {
        m_store->release(allocation);
    }
}

std::uint32_t InstanceStoreBatchAllocator::stride() const noexcept {
    return m_store != nullptr ? m_store->stride() : 0;
}

} // namespace hbg::ecs_render
