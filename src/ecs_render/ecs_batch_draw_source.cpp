#include "ecs_render/ecs_batch_draw_source.h"

#include "ecs_asset/ecs_render_scene.h"
#include "ecs_render/instance_store.h"
#include "render/material/render_queue.h"
#include "render/material/shader_pass.h"
#include "render/scene/render_scene.h"

namespace hbg::ecs_render {

EcsBatchDrawSource::EcsBatchDrawSource(const BatchTable& table, const InstanceStore& store,
                                       const ecs_asset::EcsRenderSceneBridge& bridge,
                                       const render::RenderScene& scene)
    : m_table(&table), m_store(&store), m_bridge(&bridge), m_scene(&scene) {}

void EcsBatchDrawSource::rebuild() {
    m_items.clear();
    if (m_table == nullptr || m_store == nullptr || m_bridge == nullptr || m_scene == nullptr) {
        return;
    }
    m_items.reserve(m_table->batchCount());

    for (BatchId id = 0; id < static_cast<BatchId>(m_table->batchCount()); ++id) {
        const RenderBatch* batch = m_table->batch(id);
        if (batch == nullptr || batch->liveCount == 0 || batch->highWater == 0 ||
            batch->gpuAllocation.empty() || batch->gpuStride == 0 ||
            batch->key.materialId >= m_scene->materials.size()) {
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
        const asset::Material& material = m_scene->materials[batch->key.materialId];

        render::DrawItem item;
        item.meshIndex = meshView;
        item.subMeshIndex = 0;
        item.materialIndex = batch->key.materialId;
        item.indexOffset = submesh.indexOffset;
        item.indexCount = submesh.indexCount;
        item.world = Mat4::identity();
        item.prevWorld = Mat4::identity();
        item.worldBounds = batch->bounds;
        item.queueType = render::renderQueueType(material.renderQueue);
        item.passMask = render::defaultShaderPassMask(material);
        if (m_store->previousTransformOffset() == 0) {
            item.passMask &= ~render::kMotionVectorsPassMask;
        }
        item.transparent = render::isTransparentQueue(item.queueType);
        item.persistentInstances = true;
        item.firstInstance = static_cast<std::uint32_t>(batch->gpuAllocation.begin / batch->gpuStride);
        item.instanceCount = batch->highWater;
        item.batchKey = static_cast<std::uint64_t>(id) + 1;
        item.sortKey.renderQueue = material.renderQueue;
        item.sortKey.stateKey = item.batchKey;
        m_items.push_back(item);
    }
}

gfx::BufferHandle EcsBatchDrawSource::instanceBuffer() const {
    return m_store != nullptr ? m_store->buffer() : gfx::BufferHandle{};
}

} // namespace hbg::ecs_render
