#include "ecs_render/batch_builder.h"

#include "ecs/components.h"
#include "ecs_render/instance_store.h"

#include <cstring>
#include <utility>

namespace hbg::ecs_render {
namespace {

bool fail(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

BatchKey keyFor(const RenderWorld& renderWorld, const std::uint32_t slot) {
    const ecs::MaterialMeshInfo& info = renderWorld.materialMeshInfo()[slot];
    BatchKey key;
    key.meshId = static_cast<std::uint32_t>(info.meshArrayIndex());
    key.materialId = static_cast<std::uint32_t>(info.materialArrayIndex());
    key.submesh = static_cast<std::uint16_t>(info.submesh);
    key.filterIndex = 0;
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
    m_bytesWritten = 0;
    m_slotsWritten = 0;
    m_instanceData.assign(m_store->stride(), std::byte{0});

    for (std::uint32_t slot = 0; slot < renderWorld.slotCount(); ++slot) {
        renderWorld.clearBatch(slot);
        if (!renderWorld.validSlot(slot)) {
            continue;
        }

        const ecs::MaterialMeshInfo& info = renderWorld.materialMeshInfo()[slot];
        if (info.meshArrayIndex() < 0 || info.materialArrayIndex() < 0 || info.submesh < 0) {
            continue;
        }

        const BatchKey key = keyFor(renderWorld, slot);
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

        const std::uint64_t offset =
            batch->gpuAllocation.begin + static_cast<std::uint64_t>(batchSlot.slot) * m_store->stride();
        std::memcpy(m_instanceData.data(), renderWorld.localToWorld()[slot].values.data(),
                    sizeof(Mat4));
        if (!m_uploads.enqueue(offset, m_instanceData.data(), m_instanceData.size())) {
            return fail(error, "failed to enqueue instance data");
        }

        m_table->updateBounds(batchSlot.batch, renderWorld.worldBounds()[slot]);
        m_bytesWritten += m_instanceData.size();
        ++m_slotsWritten;
    }

    if (!m_uploads.flush()) {
        return fail(error, "failed to upload instance data");
    }
    return true;
}

bool EcsBatchBuilder::flush() {
    return m_uploads.flush();
}

void EcsBatchBuilder::endFrame() {
    m_uploads.endFrame();
}

} // namespace hbg::ecs_render
