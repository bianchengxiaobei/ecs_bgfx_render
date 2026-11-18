#pragma once

#include "ecs_render/batch_table.h"

#include <cstdint>

namespace hbg::ecs_render {

class InstanceStore;
class GraphicsArchetypeRegistry;

class InstanceStoreBatchAllocator final : public BatchAllocationPolicy {
public:
    InstanceStoreBatchAllocator(InstanceStore& store,
                                const GraphicsArchetypeRegistry& archetypes);

    BatchGpuAllocation allocate(std::uint32_t graphicsArchetypeId,
                                std::uint32_t capacity) override;
    std::uint32_t maxEntitiesPerBatch(
        std::uint32_t graphicsArchetypeId) const noexcept override;
    void release(GpuAllocation allocation) override;

    std::uint32_t stride() const noexcept;

private:
    InstanceStore* m_store = nullptr;
    const GraphicsArchetypeRegistry* m_archetypes = nullptr;
};

} // namespace hbg::ecs_render
