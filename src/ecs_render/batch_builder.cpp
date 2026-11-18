#include "ecs_render/batch_builder.h"

#include "ecs/components.h"
#include "ecs_render/dirty_tracker.h"
#include "ecs_render/instance_store.h"

#include <algorithm>
#include <cstring>
#include <unordered_set>
#include <utility>

namespace hbg::ecs_render {
namespace {

bool fail(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

bool validMaterialMeshInfo(const ecs::MaterialMeshInfo& info) {
    return info.meshArrayIndex() >= 0 && info.materialArrayIndex() >= 0 && info.submesh >= 0;
}

BatchKey keyFor(const RenderWorld& renderWorld, const std::uint32_t slot, BatchTable& table) {
    const ecs::MaterialMeshInfo& info = renderWorld.materialMeshInfo()[slot];
    const ecs::RenderFilterSettings& settings = renderWorld.filterSettings()[slot];
    BatchFilterSettings filter;
    filter.layer = static_cast<std::uint8_t>(std::clamp(settings.layer, 0, 255));
    filter.renderingLayerMask = settings.renderingLayerMask;
    filter.motionMode = static_cast<BatchMotionMode>(settings.motionMode);
    filter.shadowCastingMode = static_cast<BatchShadowMode>(settings.shadowCastingMode);
    filter.receiveShadows = settings.receiveShadows;
    filter.staticShadowCaster = settings.staticShadowCaster;

    BatchKey key;
    key.meshId = static_cast<std::uint32_t>(info.meshArrayIndex());
    key.materialId = static_cast<std::uint32_t>(info.materialArrayIndex());
    key.submesh = static_cast<std::uint16_t>(info.submesh);
    key.filterIndex = table.internFilter(filter);
    key.lodIndex = 0;
    key.propertyLayoutId = 0;
    key.pipelineState = 0;
    return key;
}

} // namespace

EcsBatchBuilder::EcsBatchBuilder(BatchTable& table, InstanceStore& store,
                                 const std::uint32_t graphicsArchetypeId,
                                 const std::uint32_t maxEntitiesPerBatch)
    : m_table(&table),
      m_store(&store),
      m_uploads(store),
      m_graphicsArchetypeId(graphicsArchetypeId),
      m_maxEntitiesPerBatch(maxEntitiesPerBatch) {}

bool EcsBatchBuilder::rebuild(RenderWorld& renderWorld, std::string* error) {
    if (m_table == nullptr || m_store == nullptr || !m_store->initialized() ||
        !m_table->gpuBacked()) {
        return fail(error, "batch builder requires an initialized GPU-backed table and store");
    }
    if (m_store->stride() < sizeof(Mat4)) {
        return fail(error, "instance store stride is too small for a transform matrix");
    }

    m_uploads.reset();
    m_table->clear();
    renderWorld.clearRetiredBatchSlots();
    m_batchSlots.clear();
    m_bytesWritten = 0;
    m_slotsWritten = 0;
    m_instanceData.assign(m_store->stride(), std::byte{0});

    for (std::uint32_t slot = 0; slot < renderWorld.slotCount(); ++slot) {
        renderWorld.clearBatch(slot);
        if (!renderWorld.validSlot(slot)) {
            continue;
        }

        const ecs::MaterialMeshInfo& info = renderWorld.materialMeshInfo()[slot];
        if (!validMaterialMeshInfo(info)) {
            continue;
        }

        const BatchKey key = keyFor(renderWorld, slot, *m_table);
        const BatchSlot batchSlot =
            m_table->acquire(key, m_maxEntitiesPerBatch, m_graphicsArchetypeId);
        if (!batchSlot.valid()) {
            return fail(error, "failed to allocate a batch or GPU range");
        }

        RenderBatch* batch = m_table->batch(batchSlot.batch);
        if (batch == nullptr || batch->gpuAllocation.empty()) {
            return fail(error, "batch has no GPU allocation");
        }
        if (!renderWorld.setBatch(slot, batchSlot.batch, batchSlot.slot)) {
            return fail(error, "failed to assign render slot to a batch");
        }
        addBatchSlot(batchSlot.batch, slot);

        if (!enqueueTransform(renderWorld, slot, batchSlot.batch, batchSlot.slot, error)) {
            return false;
        }

        m_table->updateBounds(batchSlot.batch, renderWorld.worldBounds()[slot]);
    }

    if (!m_uploads.flush()) {
        return fail(error, "failed to upload instance data");
    }
    return true;
}

bool EcsBatchBuilder::update(RenderWorld& renderWorld, DirtyTracker& dirty,
                             std::string* error) {
    if (m_table == nullptr || m_store == nullptr || !m_store->initialized() ||
        !m_table->gpuBacked()) {
        return fail(error, "batch builder requires an initialized GPU-backed table and store");
    }
    if (m_store->stride() < sizeof(Mat4)) {
        return fail(error, "instance store stride is too small for a transform matrix");
    }

    m_bytesWritten = 0;
    m_slotsWritten = 0;
    m_instanceData.assign(m_store->stride(), std::byte{0});

    struct ZeroTarget {
        BatchId batch = kInvalidBatch;
        std::uint32_t slot = kInvalidBatchSlot;
    };

    std::vector<ZeroTarget> zeroTargets;
    std::vector<BatchId> affectedBatches;
    std::vector<std::uint64_t> writtenOffsets;
    affectedBatches.reserve(dirty.dirtySlots().size());
    writtenOffsets.reserve(dirty.dirtySlots().size());

    for (const RetiredBatchSlot& retired : renderWorld.retiredBatchSlots()) {
        if (retired.batch == kInvalidBatch) {
            continue;
        }

        removeBatchSlot(retired.batch, retired.renderSlot);
        const RenderBatch* batch = m_table->batch(retired.batch);
        if (batch != nullptr && retired.slot < batch->capacity) {
            zeroTargets.push_back(ZeroTarget{retired.batch, retired.slot});
            affectedBatches.push_back(retired.batch);
        }
        m_table->release(BatchSlot{retired.batch, retired.slot});
    }
    renderWorld.clearRetiredBatchSlots();

    for (const std::uint32_t slot : dirty.dirtySlots()) {
        const DirtyFlags flags = dirty.flags(slot);
        if (flags == DirtyFlags::None || !renderWorld.validSlot(slot)) {
            continue;
        }

        const ecs::MaterialMeshInfo& info = renderWorld.materialMeshInfo()[slot];
        const BatchId oldBatchId = renderWorld.batchId(slot);
        const std::uint32_t oldSlotInBatch = renderWorld.slotInBatch(slot);
        RenderBatch* oldBatch = m_table->batch(oldBatchId);
        const bool hasOldSlot =
            oldBatch != nullptr && oldSlotInBatch != kInvalidBatchSlot &&
            oldSlotInBatch < oldBatch->capacity && oldBatch->used[oldSlotInBatch] != 0;

        if (!validMaterialMeshInfo(info)) {
            if (hasOldSlot) {
                removeBatchSlot(oldBatchId, slot);
                zeroTargets.push_back(ZeroTarget{oldBatchId, oldSlotInBatch});
                affectedBatches.push_back(oldBatchId);
                m_table->release(BatchSlot{oldBatchId, oldSlotInBatch});
            }
            renderWorld.clearBatch(slot);
            continue;
        }

        const BatchKey key = keyFor(renderWorld, slot, *m_table);
        const bool keepBatch = hasOldSlot && oldBatch->key == key;

        if (!keepBatch) {
            const BatchSlot newSlot =
                m_table->acquire(key, m_maxEntitiesPerBatch, m_graphicsArchetypeId);
            if (!newSlot.valid()) {
                return fail(error, "failed to allocate a batch or GPU range");
            }

            if (hasOldSlot) {
                removeBatchSlot(oldBatchId, slot);
                zeroTargets.push_back(ZeroTarget{oldBatchId, oldSlotInBatch});
                affectedBatches.push_back(oldBatchId);
                m_table->release(BatchSlot{oldBatchId, oldSlotInBatch});
            }

            if (!renderWorld.setBatch(slot, newSlot.batch, newSlot.slot)) {
                m_table->release(newSlot);
                return fail(error, "failed to assign render slot to a batch");
            }
            addBatchSlot(newSlot.batch, slot);
            affectedBatches.push_back(newSlot.batch);

            if (!enqueueTransform(renderWorld, slot, newSlot.batch, newSlot.slot, error)) {
                return false;
            }
            const RenderBatch* writtenBatch = m_table->batch(newSlot.batch);
            writtenOffsets.push_back(writtenBatch->gpuAllocation.begin +
                                     static_cast<std::uint64_t>(newSlot.slot) *
                                         m_store->stride());
            continue;
        }

        if (hasFlag(flags, DirtyFlags::Transform)) {
            if (!enqueueTransform(renderWorld, slot, oldBatchId, oldSlotInBatch, error)) {
                return false;
            }
            writtenOffsets.push_back(oldBatch->gpuAllocation.begin +
                                     static_cast<std::uint64_t>(oldSlotInBatch) *
                                         m_store->stride());
        }

        if (hasFlag(flags, DirtyFlags::Transform | DirtyFlags::Bounds)) {
            affectedBatches.push_back(oldBatchId);
        }
    }

    if (!zeroTargets.empty()) {
        std::sort(writtenOffsets.begin(), writtenOffsets.end());
        writtenOffsets.erase(std::unique(writtenOffsets.begin(), writtenOffsets.end()),
                             writtenOffsets.end());
        std::unordered_set<std::uint64_t> zeroOffsets;
        zeroOffsets.reserve(zeroTargets.size());
        for (const ZeroTarget& target : zeroTargets) {
            const RenderBatch* batch = m_table->batch(target.batch);
            if (batch == nullptr || batch->gpuAllocation.empty() ||
                target.slot >= batch->capacity) {
                continue;
            }
            const std::uint64_t offset =
                batch->gpuAllocation.begin +
                static_cast<std::uint64_t>(target.slot) * m_store->stride();
            if (std::binary_search(writtenOffsets.begin(), writtenOffsets.end(), offset) ||
                !zeroOffsets.insert(offset).second) {
                continue;
            }
            if (!enqueueZero(target.batch, target.slot, error)) {
                return false;
            }
        }
    }

    std::sort(affectedBatches.begin(), affectedBatches.end());
    affectedBatches.erase(std::unique(affectedBatches.begin(), affectedBatches.end()),
                          affectedBatches.end());
    for (const BatchId batchId : affectedBatches) {
        rebuildBatchBounds(batchId, renderWorld);
    }

    if (!m_uploads.flush()) {
        return fail(error, "failed to upload instance data");
    }

    dirty.consume(DirtyFlags::All);
    return true;
}

bool EcsBatchBuilder::flush() {
    return m_uploads.flush();
}

void EcsBatchBuilder::endFrame() {
    m_uploads.endFrame();
}

bool EcsBatchBuilder::enqueueTransform(const RenderWorld& renderWorld,
                                       const std::uint32_t slot,
                                       const BatchId batchId,
                                       const std::uint32_t slotInBatch,
                                       std::string* error) {
    const RenderBatch* batch = m_table->batch(batchId);
    const std::uint32_t stride = m_store->stride();
    if (batch == nullptr || batch->gpuAllocation.empty() || batch->gpuStride != stride ||
        slotInBatch >= batch->capacity || m_instanceData.size() != stride) {
        return fail(error, "batch has an invalid instance allocation");
    }

    std::fill(m_instanceData.begin(), m_instanceData.end(), std::byte{0});
    std::memcpy(m_instanceData.data(), renderWorld.localToWorld()[slot].values.data(),
                sizeof(Mat4));
    const std::uint32_t previousOffset = m_store->previousTransformOffset();
    if (previousOffset != 0) {
        const ecs::RenderFilterSettings& filter = renderWorld.filterSettings()[slot];
        const Mat4& previous = filter.motionMode == ecs::MotionVectorGenerationMode::ForceNoMotion
                                   ? renderWorld.localToWorld()[slot]
                                   : renderWorld.previousLocalToWorld()[slot];
        std::memcpy(m_instanceData.data() + previousOffset, previous.values.data(), sizeof(Mat4));
    }

    const std::uint64_t offset =
        batch->gpuAllocation.begin + static_cast<std::uint64_t>(slotInBatch) * stride;
    if (offset < batch->gpuAllocation.begin ||
        offset + stride > batch->gpuAllocation.end) {
        return fail(error, "batch instance allocation is out of range");
    }
    if (!m_uploads.enqueue(offset, m_instanceData.data(), stride)) {
        return fail(error, "failed to enqueue instance data");
    }

    m_bytesWritten += stride;
    ++m_slotsWritten;
    return true;
}

bool EcsBatchBuilder::enqueueZero(const BatchId batchId, const std::uint32_t slotInBatch,
                                  std::string* error) {
    const RenderBatch* batch = m_table->batch(batchId);
    const std::uint32_t stride = m_store->stride();
    if (batch == nullptr || batch->gpuAllocation.empty() || batch->gpuStride != stride ||
        slotInBatch >= batch->capacity || m_instanceData.size() != stride) {
        return fail(error, "batch has an invalid instance allocation");
    }

    std::fill(m_instanceData.begin(), m_instanceData.end(), std::byte{0});
    const std::uint64_t offset =
        batch->gpuAllocation.begin + static_cast<std::uint64_t>(slotInBatch) * stride;
    if (offset < batch->gpuAllocation.begin ||
        offset + stride > batch->gpuAllocation.end) {
        return fail(error, "batch instance allocation is out of range");
    }
    if (!m_uploads.enqueue(offset, m_instanceData.data(), stride)) {
        return fail(error, "failed to enqueue retired instance data");
    }

    m_bytesWritten += stride;
    ++m_slotsWritten;
    return true;
}

void EcsBatchBuilder::addBatchSlot(const BatchId batchId, const std::uint32_t renderSlot) {
    if (batchId == kInvalidBatch) {
        return;
    }
    if (batchId >= m_batchSlots.size()) {
        m_batchSlots.resize(static_cast<std::size_t>(batchId) + 1);
    }
    m_batchSlots[batchId].push_back(renderSlot);
}

void EcsBatchBuilder::removeBatchSlot(const BatchId batchId, const std::uint32_t renderSlot) {
    if (batchId == kInvalidBatch || batchId >= m_batchSlots.size()) {
        return;
    }
    std::erase(m_batchSlots[batchId], renderSlot);
}

void EcsBatchBuilder::rebuildBatchBounds(const BatchId batchId,
                                         const RenderWorld& renderWorld) {
    if (m_table->batch(batchId) == nullptr) {
        return;
    }

    m_table->resetBounds(batchId);
    if (batchId >= m_batchSlots.size()) {
        return;
    }

    for (const std::uint32_t renderSlot : m_batchSlots[batchId]) {
        if (renderWorld.validSlot(renderSlot) &&
            renderWorld.batchId(renderSlot) == batchId) {
            m_table->updateBounds(batchId, renderWorld.worldBounds()[renderSlot]);
        }
    }
}

} // namespace hbg::ecs_render
