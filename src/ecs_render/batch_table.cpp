#include "ecs_render/batch_table.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace hbg::ecs_render {

BatchTable::BatchTable(BatchTableConfig config) : m_config(config) {
    if (m_config.defaultMaxEntitiesPerBatch == 0) {
        m_config.defaultMaxEntitiesPerBatch = 1;
    }
    resetFilters();
}

BatchTable::~BatchTable() {
    releaseAllGpuAllocations();
}

void BatchTable::reserve(const std::size_t batchCapacity) {
    m_batches.reserve(batchCapacity);
    m_keyBatches.reserve(batchCapacity);
}

void BatchTable::clear() {
    releaseAllGpuAllocations();
    m_batches.clear();
    m_keyBatches.clear();
    m_freeRanges.clear();
    m_nextInstance = 0;
    m_frame = 0;
    m_activeBatches = 0;
    m_liveInstances = 0;
    m_totalCapacity = 0;
    resetFilters();
}

std::uint16_t BatchTable::internFilter(const BatchFilterSettings& settings) {
    const auto it = m_filterIndices.find(settings);
    if (it != m_filterIndices.end()) {
        return it->second;
    }
    if (m_filters.size() >= UINT16_MAX) {
        return 0;
    }

    const std::uint16_t index = static_cast<std::uint16_t>(m_filters.size());
    m_filters.push_back(settings);
    m_filterIndices.emplace(settings, index);
    return index;
}

const BatchFilterSettings* BatchTable::filter(const std::uint16_t index) const noexcept {
    return index < m_filters.size() ? &m_filters[index] : nullptr;
}

void BatchTable::resetFilters() {
    m_filters.clear();
    m_filterIndices.clear();
    m_filters.push_back(BatchFilterSettings{});
    m_filterIndices.emplace(BatchFilterSettings{}, std::uint16_t{0});
}

BatchId BatchTable::findOrCreate(const BatchKey& key,
                                 const std::uint32_t maxEntitiesPerBatch,
                                 const std::uint32_t graphicsArchetypeId) {
    const auto it = m_keyBatches.find(key);
    if (it != m_keyBatches.end() && !it->second.empty()) {
        return it->second.front();
    }
    return createBatch(key, maxEntitiesPerBatch, graphicsArchetypeId);
}

BatchId BatchTable::find(const BatchKey& key) const noexcept {
    const auto it = m_keyBatches.find(key);
    if (it == m_keyBatches.end() || it->second.empty()) {
        return kInvalidBatch;
    }
    return it->second.front();
}

BatchSlot BatchTable::acquire(const BatchKey& key,
                              const std::uint32_t maxEntitiesPerBatch,
                              const std::uint32_t graphicsArchetypeId) {
    const auto it = m_keyBatches.find(key);
    if (it != m_keyBatches.end()) {
        for (const BatchId id : it->second) {
            RenderBatch& candidate = m_batches[id];
            if (!candidate.alive || candidate.liveCount >= candidate.capacity) {
                continue;
            }

            std::uint32_t slot = kInvalidBatchSlot;
            if (!candidate.freeSlots.empty()) {
                slot = candidate.freeSlots.back();
                candidate.freeSlots.pop_back();
            } else {
                slot = candidate.highWater++;
            }

            if (slot >= candidate.capacity || candidate.used[slot] != 0) {
                return {};
            }

            candidate.used[slot] = 1;
            ++candidate.liveCount;
            ++candidate.version;
            candidate.emptyFrames = 0;
            ++m_liveInstances;
            return BatchSlot{id, slot};
        }
    }

    const BatchId id = createBatch(key, maxEntitiesPerBatch, graphicsArchetypeId);
    if (id == kInvalidBatch) {
        return {};
    }

    RenderBatch& batch = m_batches[id];
    const std::uint32_t slot = batch.highWater++;
    batch.used[slot] = 1;
    ++batch.liveCount;
    ++batch.version;
    batch.emptyFrames = 0;
    ++m_liveInstances;
    return BatchSlot{id, slot};
}

bool BatchTable::release(const BatchSlot slot) {
    if (!slot.valid() || slot.batch >= m_batches.size()) {
        return false;
    }

    RenderBatch& batch = m_batches[slot.batch];
    if (!batch.alive || slot.slot >= batch.used.size() || batch.used[slot.slot] == 0) {
        return false;
    }

    batch.used[slot.slot] = 0;
    batch.freeSlots.push_back(slot.slot);
    --batch.liveCount;
    ++batch.version;
    if (batch.liveCount == 0) {
        batch.emptyFrames = 0;
    }
    --m_liveInstances;
    return true;
}

std::uint64_t BatchTable::instanceIndex(const BatchSlot slot) const noexcept {
    if (!slot.valid() || slot.batch >= m_batches.size()) {
        return UINT64_MAX;
    }

    const RenderBatch& batch = m_batches[slot.batch];
    if (!batch.alive || slot.slot >= batch.capacity) {
        return UINT64_MAX;
    }
    return batch.firstInstance + slot.slot;
}

std::uint64_t BatchTable::gpuInstanceIndex(const BatchSlot slot) const noexcept {
    if (!slot.valid() || slot.batch >= m_batches.size()) {
        return UINT64_MAX;
    }

    const RenderBatch& batch = m_batches[slot.batch];
    if (!batch.alive || slot.slot >= batch.capacity || batch.gpuStride == 0 ||
        batch.gpuAllocation.empty() || batch.gpuAllocation.begin % batch.gpuStride != 0) {
        return UINT64_MAX;
    }
    return batch.gpuAllocation.begin / batch.gpuStride + slot.slot;
}

RenderBatch* BatchTable::batch(const BatchId id) noexcept {
    if (id >= m_batches.size() || !m_batches[id].alive) {
        return nullptr;
    }
    return &m_batches[id];
}

const RenderBatch* BatchTable::batch(const BatchId id) const noexcept {
    if (id >= m_batches.size() || !m_batches[id].alive) {
        return nullptr;
    }
    return &m_batches[id];
}

bool BatchTable::valid(const BatchId id) const noexcept {
    return id < m_batches.size() && m_batches[id].alive;
}

std::span<const BatchId> BatchTable::batchesForKey(const BatchKey& key) const noexcept {
    static const std::vector<BatchId> kEmpty;
    const auto it = m_keyBatches.find(key);
    if (it == m_keyBatches.end()) {
        return kEmpty;
    }
    return it->second;
}

void BatchTable::updateBounds(const BatchId id, const Bounds& bounds) {
    RenderBatch* renderBatch = batch(id);
    if (renderBatch == nullptr) {
        return;
    }
    renderBatch->bounds.expand(bounds);
    ++renderBatch->version;
}

void BatchTable::resetBounds(const BatchId id) {
    RenderBatch* renderBatch = batch(id);
    if (renderBatch == nullptr) {
        return;
    }
    renderBatch->bounds = {};
    ++renderBatch->version;
}

void BatchTable::endFrame() noexcept {
    ++m_frame;
    for (RenderBatch& batch : m_batches) {
        if (!batch.alive) {
            continue;
        }
        if (batch.liveCount == 0) {
            ++batch.emptyFrames;
        } else {
            batch.emptyFrames = 0;
        }
    }
}

std::uint32_t BatchTable::collectGarbage() {
    std::vector<BatchId> remove;
    remove.reserve(m_batches.size());

    for (BatchId id = 0; id < static_cast<BatchId>(m_batches.size()); ++id) {
        const RenderBatch& batch = m_batches[id];
        if (batch.alive && batch.liveCount == 0 &&
            batch.emptyFrames >= m_config.emptyGraceFrames) {
            remove.push_back(id);
        }
    }

    for (const BatchId id : remove) {
        removeBatch(id);
    }
    return static_cast<std::uint32_t>(remove.size());
}

BatchTableStats BatchTable::stats() const noexcept {
    BatchTableStats result;
    result.activeBatches = m_activeBatches;
    result.liveInstances = m_liveInstances;
    result.totalCapacity = m_totalCapacity;
    result.freeInstances = m_totalCapacity - m_liveInstances;
    result.freeInstanceRanges = m_freeRanges.size();
    result.frame = m_frame;

    for (const RenderBatch& batch : m_batches) {
        if (!batch.alive) {
            continue;
        }
        if (batch.liveCount == 0) {
            ++result.emptyBatches;
        }
        if (!batch.gpuAllocation.empty()) {
            ++result.gpuBatches;
            result.gpuBytes += batch.gpuAllocation.length();
        }
    }
    return result;
}

BatchId BatchTable::createBatch(const BatchKey& key,
                                const std::uint32_t maxEntitiesPerBatch,
                                const std::uint32_t graphicsArchetypeId) {
    std::uint32_t capacity =
        std::max<std::uint32_t>(1, maxEntitiesPerBatch != 0
                                       ? maxEntitiesPerBatch
                                       : m_config.defaultMaxEntitiesPerBatch);

    BatchGpuAllocation gpu;
    if (m_config.allocationPolicy != nullptr) {
        const std::uint32_t maxCapacity =
            m_config.allocationPolicy->maxEntitiesPerBatch(graphicsArchetypeId);
        if (maxCapacity == 0) {
            return kInvalidBatch;
        }
        capacity = std::min(capacity, maxCapacity);
        gpu = m_config.allocationPolicy->allocate(graphicsArchetypeId, capacity);
        if (!gpu.valid()) {
            return kInvalidBatch;
        }
    }

    const BatchId id = static_cast<BatchId>(m_batches.size());
    m_batches.emplace_back();
    RenderBatch& batch = m_batches.back();
    batch.key = key;
    batch.graphicsArchetypeId = graphicsArchetypeId;
    batch.firstInstance = allocateInstanceRange(capacity);
    batch.capacity = capacity;
    batch.gpuAllocation = gpu.allocation;
    batch.gpuStride = gpu.stride;
    batch.propertyOffset = gpu.propertyOffset;
    batch.propertyBytes = gpu.propertyBytes;
    batch.used.resize(capacity, 0);
    batch.freeSlots.reserve(std::min<std::uint32_t>(capacity, 4096));

    m_keyBatches[key].push_back(id);
    ++m_activeBatches;
    m_totalCapacity += capacity;
    return id;
}

std::uint64_t BatchTable::allocateInstanceRange(const std::uint32_t count) {
    std::size_t best = m_freeRanges.size();
    for (std::size_t i = 0; i < m_freeRanges.size(); ++i) {
        if (m_freeRanges[i].count < count) {
            continue;
        }
        if (best == m_freeRanges.size() ||
            m_freeRanges[i].count < m_freeRanges[best].count) {
            best = i;
        }
    }

    if (best != m_freeRanges.size()) {
        InstanceRange& range = m_freeRanges[best];
        const std::uint64_t first = range.first;
        if (range.count == count) {
            m_freeRanges.erase(m_freeRanges.begin() + static_cast<std::ptrdiff_t>(best));
        } else {
            range.first += count;
            range.count -= count;
        }
        return first;
    }

    const std::uint64_t first = m_nextInstance;
    m_nextInstance += count;
    return first;
}

void BatchTable::releaseInstanceRange(const std::uint64_t first, const std::uint32_t count) {
    if (count == 0) {
        return;
    }

    m_freeRanges.push_back(InstanceRange{first, count});
    std::sort(m_freeRanges.begin(), m_freeRanges.end(),
              [](const InstanceRange& lhs, const InstanceRange& rhs) {
                  return lhs.first < rhs.first;
              });

    std::vector<InstanceRange> merged;
    merged.reserve(m_freeRanges.size());
    for (const InstanceRange& range : m_freeRanges) {
        if (merged.empty() ||
            merged.back().first + merged.back().count < range.first) {
            merged.push_back(range);
        } else {
            const std::uint64_t end =
                std::max(merged.back().first + merged.back().count,
                         range.first + range.count);
            merged.back().count = end - merged.back().first;
        }
    }
    m_freeRanges.swap(merged);
}

void BatchTable::releaseGpuAllocation(RenderBatch& batch) noexcept {
    if (batch.gpuAllocation.empty()) {
        batch.gpuStride = 0;
        batch.instancePropertyMask = 0;
        batch.instancePropertyTexture = false;
        batch.instancePropertyTextureWidth = 0;
        batch.instancePropertyTextureHeight = 0;
        batch.instancePropertyTextureTexels = 0;
        batch.propertyOffset = 0;
        batch.propertyBytes = 0;
        return;
    }
    if (m_config.allocationPolicy != nullptr) {
        m_config.allocationPolicy->release(batch.gpuAllocation);
    }
    batch.gpuAllocation = {};
    batch.gpuStride = 0;
    batch.instancePropertyMask = 0;
    batch.instancePropertyTexture = false;
    batch.instancePropertyTextureWidth = 0;
    batch.instancePropertyTextureHeight = 0;
    batch.instancePropertyTextureTexels = 0;
    batch.propertyOffset = 0;
    batch.propertyBytes = 0;
}

void BatchTable::releaseAllGpuAllocations() noexcept {
    for (RenderBatch& batch : m_batches) {
        if (batch.alive) {
            releaseGpuAllocation(batch);
        }
    }
}

void BatchTable::removeBatch(const BatchId id) {
    if (id >= m_batches.size()) {
        return;
    }

    RenderBatch& batch = m_batches[id];
    if (!batch.alive) {
        return;
    }

    releaseGpuAllocation(batch);
    releaseInstanceRange(batch.firstInstance, batch.capacity);
    m_liveInstances -= batch.liveCount;
    m_totalCapacity -= batch.capacity;
    --m_activeBatches;

    batch.alive = false;
    batch.liveCount = 0;
    batch.freeSlots.clear();
    batch.used.clear();

    const auto it = m_keyBatches.find(batch.key);
    if (it != m_keyBatches.end()) {
        std::vector<BatchId>& ids = it->second;
        ids.erase(std::remove(ids.begin(), ids.end(), id), ids.end());
        if (ids.empty()) {
            m_keyBatches.erase(it);
        }
    }
}

} // namespace hbg::ecs_render
