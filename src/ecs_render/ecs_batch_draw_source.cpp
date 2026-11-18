#include "ecs_render/ecs_batch_draw_source.h"

#include "ecs_asset/ecs_render_scene.h"
#include "ecs_render/instance_store.h"
#include "ecs_render/render_world.h"
#include "render/material/render_queue.h"
#include "render/material/shader_pass.h"
#include "render/scene/render_scene.h"

namespace hbg::ecs_render {
namespace {

void applyFilter(render::DrawItem& item, const BatchFilterSettings* filter) {
    if (filter == nullptr) {
        return;
    }

    item.lightLayerMask = filter->renderingLayerMask;
    item.shadowCastingMode = static_cast<render::ShadowCastingMode>(filter->shadowCastingMode);
    item.motionMode = static_cast<render::MotionVectorGenerationMode>(filter->motionMode);
    item.receiveShadows = filter->receiveShadows;
    item.staticShadowCaster = filter->staticShadowCaster;

    if (filter->shadowCastingMode == BatchShadowMode::Off) {
        item.passMask &= ~render::shaderPassMask(render::ShaderPass::ShadowCaster);
    } else if (filter->shadowCastingMode == BatchShadowMode::ShadowsOnly) {
        item.passMask &= render::shaderPassMask(render::ShaderPass::ShadowCaster);
    }
    if (filter->motionMode == BatchMotionMode::Camera) {
        item.passMask &= ~render::kMotionVectorsPassMask;
    }
}

} // namespace

EcsBatchDrawSource::EcsBatchDrawSource(const BatchTable& table, const InstanceStore& store,
                                       const RenderWorld& renderWorld,
                                       const ecs_asset::EcsRenderSceneBridge& bridge,
                                       const render::RenderScene& scene)
    : m_table(&table),
      m_store(&store),
      m_renderWorld(&renderWorld),
      m_bridge(&bridge),
      m_scene(&scene) {}

void EcsBatchDrawSource::rebuild() {
    m_items.clear();
    if (m_table == nullptr || m_store == nullptr || m_renderWorld == nullptr ||
        m_bridge == nullptr || m_scene == nullptr) {
        return;
    }
    m_items.reserve(m_table->batchCount());

    bool hasTransparent = false;
    for (BatchId id = 0; id < static_cast<BatchId>(m_table->batchCount()); ++id) {
        const RenderBatch* batch = m_table->batch(id);
        if (batch == nullptr || batch->liveCount == 0 || batch->highWater == 0 ||
            batch->gpuAllocation.empty() || batch->gpuStride != m_store->stride() ||
            batch->key.materialId >= m_scene->materials.size()) {
            continue;
        }

        const asset::Material& material = m_scene->materials[batch->key.materialId];
        const render::RenderQueueType queueType = render::renderQueueType(material.renderQueue);
        const BatchFilterSettings* filter = m_table->filter(batch->key.filterIndex);
        if (render::isTransparentQueue(queueType)) {
            hasTransparent = true;
            continue;
        }

        const std::uint32_t meshView = m_bridge->findMeshView(
            batch->key.meshId, batch->key.materialId, static_cast<std::int32_t>(batch->key.submesh));
        if (meshView >= m_scene->meshes.size()) {
            continue;
        }

        const asset::Mesh& mesh = m_scene->meshes[meshView];
        if (mesh.submeshes.empty() || mesh.submeshes.front().indexCount == 0) {
            continue;
        }

        const asset::SubMesh& submesh = mesh.submeshes.front();

        render::DrawItem item;
        item.meshIndex = meshView;
        item.subMeshIndex = 0;
        item.materialIndex = batch->key.materialId;
        item.indexOffset = submesh.indexOffset;
        item.indexCount = submesh.indexCount;
        item.world = Mat4::identity();
        item.prevWorld = Mat4::identity();
        item.worldBounds = batch->bounds;
        item.queueType = queueType;
        item.passMask = render::defaultShaderPassMask(material);
        if (m_store->previousTransformOffset() == 0) {
            item.passMask &= ~render::kMotionVectorsPassMask;
        }
        item.transparent = false;
        item.persistentInstances = true;
        item.firstInstance = static_cast<std::uint32_t>(batch->gpuAllocation.begin / batch->gpuStride);
        item.instanceCount = batch->highWater;
        item.batchKey = static_cast<std::uint64_t>(id) + 1;
        item.sortKey.renderQueue = material.renderQueue;
        item.sortKey.stateKey = item.batchKey;
        applyFilter(item, filter);
        m_items.push_back(item);
    }

    if (!hasTransparent) {
        return;
    }

    for (std::uint32_t slot = 0; slot < m_renderWorld->slotCount(); ++slot) {
        if (!m_renderWorld->validSlot(slot)) {
            continue;
        }

        const BatchId batchId = m_renderWorld->batchId(slot);
        const RenderBatch* batch = m_table->batch(batchId);
        if (batch == nullptr || batch->gpuAllocation.empty() ||
            batch->gpuStride != m_store->stride() ||
            batch->key.materialId >= m_scene->materials.size()) {
            continue;
        }

        const asset::Material& material = m_scene->materials[batch->key.materialId];
        const render::RenderQueueType queueType = render::renderQueueType(material.renderQueue);
        const BatchFilterSettings* filter = m_table->filter(batch->key.filterIndex);
        if (!render::isTransparentQueue(queueType)) {
            continue;
        }

        const std::uint32_t slotInBatch = m_renderWorld->slotInBatch(slot);
        if (slotInBatch == kInvalidBatchSlot || slotInBatch >= batch->capacity ||
            batch->used[slotInBatch] == 0) {
            continue;
        }

        const std::uint32_t meshView = m_bridge->findMeshView(
            batch->key.meshId, batch->key.materialId, static_cast<std::int32_t>(batch->key.submesh));
        if (meshView >= m_scene->meshes.size()) {
            continue;
        }

        const asset::Mesh& mesh = m_scene->meshes[meshView];
        if (mesh.submeshes.empty() || mesh.submeshes.front().indexCount == 0) {
            continue;
        }

        const std::uint64_t firstInstance =
            m_table->gpuInstanceIndex(BatchSlot{batchId, slotInBatch});
        if (firstInstance > UINT32_MAX) {
            continue;
        }

        const asset::SubMesh& submesh = mesh.submeshes.front();

        render::DrawItem item;
        item.meshIndex = meshView;
        item.subMeshIndex = 0;
        item.materialIndex = batch->key.materialId;
        item.indexOffset = submesh.indexOffset;
        item.indexCount = submesh.indexCount;
        item.world = m_renderWorld->localToWorld()[slot];
        item.prevWorld = m_renderWorld->previousLocalToWorld()[slot];
        item.worldBounds = m_renderWorld->worldBounds()[slot];
        item.queueType = queueType;
        item.passMask = render::defaultShaderPassMask(material);
        if (m_store->previousTransformOffset() == 0) {
            item.passMask &= ~render::kMotionVectorsPassMask;
        }
        item.transparent = true;
        item.persistentInstances = true;
        item.firstInstance = static_cast<std::uint32_t>(firstInstance);
        item.instanceCount = 1;
        item.batchKey = static_cast<std::uint64_t>(batchId) + 1;
        item.sortKey.renderQueue = material.renderQueue;
        item.sortKey.stateKey = item.batchKey;
        applyFilter(item, filter);
        m_items.push_back(item);
    }
}

gfx::BufferHandle EcsBatchDrawSource::instanceBuffer() const {
    return m_store != nullptr ? m_store->buffer() : gfx::BufferHandle{};
}

} // namespace hbg::ecs_render
