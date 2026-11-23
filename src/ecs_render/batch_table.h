#pragma once

#include "core/bounds.h"
#include "ecs_render/batch_filter.h"
#include "ecs_render/batch_key.h"
#include "ecs_render/gpu_allocator.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <unordered_map>
#include <vector>

namespace hbg::ecs_render {

struct BatchGpuAllocation {
    GpuAllocation allocation;
    std::uint32_t stride = 0;
    std::uint64_t propertyOffset = 0;
    std::uint64_t propertyBytes = 0;

    bool valid() const noexcept { return !allocation.empty() && stride != 0; }
};

class BatchAllocationPolicy {
public:
    virtual ~BatchAllocationPolicy() = default;

    virtual BatchGpuAllocation allocate(std::uint32_t graphicsArchetypeId,
                                        std::uint32_t capacity) = 0;
    virtual std::uint32_t maxEntitiesPerBatch(
        std::uint32_t graphicsArchetypeId) const noexcept = 0;
    virtual void release(GpuAllocation allocation) = 0;
};

struct BatchTableConfig {
    std::uint32_t defaultMaxEntitiesPerBatch = 65536;
    std::uint32_t emptyGraceFrames = 2;
    BatchAllocationPolicy* allocationPolicy = nullptr;
};

struct BatchSlot {
    BatchId batch = kInvalidBatch;
    std::uint32_t slot = kInvalidBatchSlot;

    bool valid() const noexcept {
        return batch != kInvalidBatch && slot != kInvalidBatchSlot;
    }

    bool operator==(const BatchSlot&) const = default;
};

struct RenderBatch {
    BatchKey key;
    std::uint32_t graphicsArchetypeId = kInvalidBatch;
    std::uint64_t firstInstance = 0;
    std::uint32_t capacity = 0;
    std::uint32_t highWater = 0;
    std::uint32_t liveCount = 0;
    std::uint32_t version = 0;
    std::uint32_t emptyFrames = 0;
    Bounds bounds;
    GpuAllocation gpuAllocation;
    std::uint32_t gpuStride = 0;
    std::uint32_t instancePropertyMask = 0;
    bool instancePropertyTexture = false;
    std::uint16_t instancePropertyTextureWidth = 0;
    std::uint16_t instancePropertyTextureHeight = 0;
    std::uint32_t instancePropertyTextureTexels = 0;
    std::uint64_t propertyOffset = 0;
    std::uint64_t propertyBytes = 0;
    std::vector<std::uint32_t> freeSlots;
    std::vector<std::uint8_t> used;
    bool alive = true;
};

struct BatchTableStats {
    std::uint32_t activeBatches = 0;
    std::uint32_t emptyBatches = 0;
    std::uint32_t gpuBatches = 0;
    std::uint64_t liveInstances = 0;
    std::uint64_t totalCapacity = 0;
    std::uint64_t freeInstances = 0;
    std::uint64_t freeInstanceRanges = 0;
    std::uint64_t gpuBytes = 0;
    std::uint64_t frame = 0;
};

class BatchTable {
public:
    explicit BatchTable(BatchTableConfig config = {});
    ~BatchTable();

    BatchTable(const BatchTable&) = delete;
    BatchTable& operator=(const BatchTable&) = delete;
    BatchTable(BatchTable&&) = delete;
    BatchTable& operator=(BatchTable&&) = delete;

    void reserve(std::size_t batchCapacity);
    void clear();
    std::uint16_t internFilter(const BatchFilterSettings& settings);
    const BatchFilterSettings* filter(std::uint16_t index) const noexcept;
    std::size_t filterCount() const noexcept { return m_filters.size(); }

    BatchId findOrCreate(const BatchKey& key, std::uint32_t maxEntitiesPerBatch = 0,
                         std::uint32_t graphicsArchetypeId = kInvalidBatch);
    BatchId find(const BatchKey& key) const noexcept;

    BatchSlot acquire(const BatchKey& key, std::uint32_t maxEntitiesPerBatch = 0,
                      std::uint32_t graphicsArchetypeId = kInvalidBatch);
    bool release(BatchSlot slot);
    std::uint64_t instanceIndex(BatchSlot slot) const noexcept;
    std::uint64_t gpuInstanceIndex(BatchSlot slot) const noexcept;

    RenderBatch* batch(BatchId id) noexcept;
    const RenderBatch* batch(BatchId id) const noexcept;
    bool valid(BatchId id) const noexcept;
    std::size_t batchCount() const noexcept { return m_batches.size(); }
    bool gpuBacked() const noexcept { return m_config.allocationPolicy != nullptr; }

    std::span<const BatchId> batchesForKey(const BatchKey& key) const noexcept;
    void updateBounds(BatchId id, const Bounds& bounds);
    void resetBounds(BatchId id);

    void endFrame() noexcept;
    std::uint32_t collectGarbage();
    BatchTableStats stats() const noexcept;

    const BatchTableConfig& config() const noexcept { return m_config; }
    std::uint64_t frame() const noexcept { return m_frame; }

private:
    struct InstanceRange {
        std::uint64_t first = 0;
        std::uint64_t count = 0;
    };

    BatchId createBatch(const BatchKey& key, std::uint32_t maxEntitiesPerBatch,
                        std::uint32_t graphicsArchetypeId);
    std::uint64_t allocateInstanceRange(std::uint32_t count);
    void releaseInstanceRange(std::uint64_t first, std::uint32_t count);
    void releaseGpuAllocation(RenderBatch& batch) noexcept;
    void releaseAllGpuAllocations() noexcept;
    void removeBatch(BatchId id);
    void resetFilters();

    BatchTableConfig m_config;
    std::vector<RenderBatch> m_batches;
    std::unordered_map<BatchKey, std::vector<BatchId>, BatchKeyHash> m_keyBatches;
    std::vector<BatchFilterSettings> m_filters;
    std::unordered_map<BatchFilterSettings, std::uint16_t, BatchFilterSettingsHash> m_filterIndices;
    std::vector<InstanceRange> m_freeRanges;
    std::uint64_t m_nextInstance = 0;
    std::uint64_t m_frame = 0;
    std::uint32_t m_activeBatches = 0;
    std::uint64_t m_liveInstances = 0;
    std::uint64_t m_totalCapacity = 0;
};

} // namespace hbg::ecs_render
