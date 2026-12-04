#include "ecs_render/ecs_batch_draw_source.h"

#include "ecs_asset/asset_registry.h"
#include "ecs_asset/ecs_render_scene.h"
#include "ecs_deform/buffers.h"
#include "ecs_render/batch_builder.h"
#include "ecs_render/culling_splits.h"
#include "ecs_render/draw_command.h"
#include "ecs_render/instance_store.h"
#include "ecs_render/material_property_registry.h"
#include "ecs_render/render_world.h"
#include "gfx/resource_manager.h"
#include "render/material/render_queue.h"
#include "render/material/shader_pass.h"
#include "render/scene/render_scene.h"
#include "render/camera/view_state.h"
#include "render/culling/sort_key.h"

#include <algorithm>
#include <string>
#include <unordered_map>
#include <utility>

namespace hbg::ecs_render {
namespace {

const asset::Skin& morphOnlySkin() {
    static const asset::Skin skin = [] {
        asset::Skin result;
        result.boneCount = 1;
        result.jointWorld = {Mat4::identity()};
        result.inverseBindMatrices = {Mat4::identity()};
        result.matrices = {Mat4::identity()};
        return result;
    }();
    return skin;
}



void classifyBatchWinding(const RenderWorld& renderWorld, const BatchId batchId,
                          render::DrawItem& item) {
    bool negative = false;
    bool positive = false;
    const auto worldMatrices = renderWorld.localToWorld();
    for (const std::uint32_t slot : renderWorld.slotsForBatch(batchId)) {
        if (!renderWorld.validSlot(slot)) {
            continue;
        }
        if (render::hasNegativeDeterminant(worldMatrices[slot])) {
            negative = true;
        } else {
            positive = true;
        }
        if (negative && positive) {
            break;
        }
    }
    item.flipWinding = negative && !positive;
    item.forceNoCull = negative && positive;
}

void applyFrozenMotion(render::DrawItem& item, const std::uint32_t flags) {
    if ((flags & static_cast<std::uint32_t>(RenderEntityFlag::Frozen)) != 0) {
        item.passMask &= ~render::kMotionVectorsPassMask;
    }
}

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

void installMaterialAlphaRemapLookup(EcsBatchBuilder& builder,
                                     const render::RenderScene& scene) {
    builder.setMaterialAlphaRemapLookup(
        [&scene](const std::uint32_t materialId) {
            EcsBatchBuilder::MaterialAlphaRemap remap;
            if (materialId >= scene.materials.size()) {
                return remap;
            }
            const asset::Material& material = scene.materials[materialId];
            remap.alphaClip = material.alphaMode == asset::AlphaMode::Mask;
            remap.baseAlpha = material.baseColorFactor.w;
            remap.alphaCutoff = material.alphaCutoff;
            remap.remapMin = std::min(material.alphaRemapMin, material.alphaRemapMax);
            remap.remapMax = std::max(material.alphaRemapMin, material.alphaRemapMax);
            return remap;
        });
}

EcsBatchDrawSource::EcsBatchDrawSource(const BatchTable& table, const InstanceStore& store,
                                       const RenderWorld& renderWorld,
                                       const ecs_asset::EcsRenderSceneBridge& bridge,
                                       const render::RenderScene& scene,
                                       EcsBatchBuilder* builder,
                                       const ecs_asset::AssetRegistry* assets)
    : m_table(&table),
      m_store(&store),
      m_renderWorld(&renderWorld),
      m_bridge(&bridge),
      m_scene(&scene),
      m_builder(builder),
      m_assets(assets) {
    if (m_builder != nullptr && m_scene != nullptr) {
        installMaterialAlphaRemapLookup(*m_builder, *m_scene);
    }
}

void EcsBatchDrawSource::rebuild() {
    m_items.clear();
    if (m_table == nullptr || m_store == nullptr || m_renderWorld == nullptr ||
        m_bridge == nullptr || m_scene == nullptr) {
        return;
    }
    m_items.reserve(m_table->batchCount());

    bool hasTransparent = false;
    bool hasSkinned = false;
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

        const std::uint32_t meshView = m_bridge->findMeshView(
            batch->key.meshId, batch->key.materialId, static_cast<std::int32_t>(batch->key.submesh));
        if (meshView >= m_scene->meshes.size()) {
            continue;
        }

        const asset::Mesh& mesh = m_scene->meshes[meshView];
        if (mesh.submeshes.empty() || mesh.submeshes.front().indexCount == 0) {
            continue;
        }

        if ((mesh.hasSkin && (batch->key.pipelineState & 1u) != 0) ||
            mesh.hasMorphTargets()) {
            hasSkinned = true;
            continue;
        }
        if (render::isTransparentQueue(queueType)) {
            hasTransparent = true;
            continue;
        }

        const asset::SubMesh& submesh = mesh.submeshes.front();

        render::DrawItem item;
        item.meshIndex = meshView;
        item.subMeshIndex = 0;
        item.materialIndex = batch->key.materialId;
        item.lightmapSet = batch->key.lightmapSet;
        item.indexOffset = submesh.indexOffset;
        item.indexCount = submesh.indexCount;
        item.world = Mat4::identity();
        item.prevWorld = Mat4::identity();
        item.localBounds = submesh.bounds;
        item.worldBounds = batch->bounds;
        item.queueType = queueType;
        item.passMask = render::defaultShaderPassMask(material);
        if (m_store->previousTransformOffset() == 0 || batch->instancePropertyMask != 0) {
            item.passMask &= ~render::kMotionVectorsPassMask;
        }
        item.transparent = false;
        item.persistentInstances = true;
        item.instancePropertyMask = batch->instancePropertyMask;
        item.instancePropertyTexture = batch->instancePropertyTexture;
        item.instancePropertyParams = Vec4(
            static_cast<float>(batch->instancePropertyTextureWidth),
            static_cast<float>(batch->instancePropertyTextureTexels),
            static_cast<float>(batch->instancePropertyTextureHeight),
            static_cast<float>(batch->instancePropertyMask));
        item.firstInstance = static_cast<std::uint32_t>(batch->gpuAllocation.begin / batch->gpuStride);
        item.instanceCount = batch->highWater;
        item.batchKey = static_cast<std::uint64_t>(id) + 1;
        classifyBatchWinding(*m_renderWorld, id, item);
        item.batchStateKey =
            item.batchKey | (item.flipWinding ? render::kWindingStateKeyBit : 0);
        item.sortKey.renderQueue = material.renderQueue;
        if (filter != nullptr) {
            item.sortKey.sortingLayer = filter->sortingLayer;
            item.sortKey.sortingOrder = filter->sortingOrder;
            item.sortKey.rendererPriority = filter->rendererPriority;
        }
        item.sortKey.stateKey = item.batchStateKey;
        applyFilter(item, filter);
        m_items.push_back(item);
    }

    if (!hasTransparent && !hasSkinned) {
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
        if (mesh.hasSkin || mesh.hasMorphTargets()) {
            hasSkinned = true;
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
        item.lightmapSet = batch->key.lightmapSet;
        item.indexOffset = submesh.indexOffset;
        item.indexCount = submesh.indexCount;
        item.world = m_renderWorld->localToWorld()[slot];
        item.prevWorld = m_renderWorld->previousLocalToWorld()[slot];
        item.localBounds = submesh.bounds;
        item.worldBounds = m_renderWorld->worldBounds()[slot];
        item.queueType = queueType;
        item.passMask = render::defaultShaderPassMask(material);
        if (m_store->previousTransformOffset() == 0 || batch->instancePropertyMask != 0) {
            item.passMask &= ~render::kMotionVectorsPassMask;
        }
        item.transparent = true;
        item.persistentInstances = true;
        item.instancePropertyMask = batch->instancePropertyMask;
        item.instancePropertyTexture = batch->instancePropertyTexture;
        item.instancePropertyParams = Vec4(
            static_cast<float>(batch->instancePropertyTextureWidth),
            static_cast<float>(batch->instancePropertyTextureTexels),
            static_cast<float>(batch->instancePropertyTextureHeight),
            static_cast<float>(batch->instancePropertyMask));
        item.firstInstance = static_cast<std::uint32_t>(firstInstance);
        item.instanceCount = 1;
        item.batchKey = static_cast<std::uint64_t>(batchId) + 1;
        item.flipWinding = render::hasNegativeDeterminant(item.world);
        item.batchStateKey =
            item.batchKey | (item.flipWinding ? render::kWindingStateKeyBit : 0);
        item.sortKey.renderQueue = material.renderQueue;
        if (filter != nullptr) {
            item.sortKey.sortingLayer = filter->sortingLayer;
            item.sortKey.sortingOrder = filter->sortingOrder;
            item.sortKey.rendererPriority = filter->rendererPriority;
        }
        item.sortKey.stateKey = item.batchStateKey;
        applyFilter(item, filter);
        applyFrozenMotion(item, m_renderWorld->flags()[slot]);
        m_items.push_back(item);
    }

    if (hasSkinned) {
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
            const std::uint32_t slotInBatch = m_renderWorld->slotInBatch(slot);
            if (slotInBatch == kInvalidBatchSlot || slotInBatch >= batch->capacity ||
                batch->used[slotInBatch] == 0) {
                continue;
            }
            const std::uint64_t gpuInstance =
                m_table->gpuInstanceIndex(BatchSlot{batchId, slotInBatch});
            if (gpuInstance > UINT32_MAX) {
                continue;
            }
            const std::uint32_t meshView = m_bridge->findMeshView(
                batch->key.meshId, batch->key.materialId,
                static_cast<std::int32_t>(batch->key.submesh));
            if (meshView >= m_scene->meshes.size()) {
                continue;
            }
            const asset::Mesh& mesh = m_scene->meshes[meshView];
            if ((!mesh.hasSkin && !mesh.hasMorphTargets()) || mesh.submeshes.empty() ||
                mesh.submeshes.front().indexCount == 0) {
                continue;
            }

            const asset::Skin* skin = nullptr;
            if (mesh.hasSkin) {
                const std::uint32_t skinHandle = m_renderWorld->skinHandles()[slot];
                if (m_assets == nullptr ||
                    !m_assets->isSkinRegistered(ecs_asset::SkinHandle{skinHandle})) {
                    continue;
                }
                skin = &m_assets->skin(ecs_asset::SkinHandle{skinHandle});
                if (!skin->valid()) {
                    continue;
                }
            }

            const asset::Material& material = m_scene->materials[batch->key.materialId];
            const render::RenderQueueType queueType =
                render::renderQueueType(material.renderQueue);
            const BatchFilterSettings* filter = m_table->filter(batch->key.filterIndex);
            const asset::SubMesh& submesh = mesh.submeshes.front();

            render::DrawItem item;
            item.objectIndex = slot;
            item.meshIndex = meshView;
            item.subMeshIndex = 0;
            item.materialIndex = batch->key.materialId;
            item.lightmapSet = batch->key.lightmapSet;
            item.indexOffset = submesh.indexOffset;
            item.indexCount = submesh.indexCount;
            item.world = m_renderWorld->localToWorld()[slot];
            item.prevWorld = m_renderWorld->previousLocalToWorld()[slot];
            item.localBounds = submesh.bounds;
            item.worldBounds = m_renderWorld->worldBounds()[slot];
            item.queueType = queueType;
            item.passMask = render::defaultShaderPassMask(material);
            if (m_store->previousTransformOffset() == 0 || batch->instancePropertyMask != 0) {
                item.passMask &= ~render::kMotionVectorsPassMask;
            }
            item.transparent = render::isTransparentQueue(queueType);
            item.persistentInstances = false;
            item.skin = skin;
            item.forceSeparateBatch = true;
            item.instancePropertyMask = batch->instancePropertyMask;
            item.instancePropertyTexture = batch->instancePropertyTexture;
            item.instancePropertyParams = Vec4(
                static_cast<float>(batch->instancePropertyTextureWidth),
                static_cast<float>(batch->instancePropertyTextureTexels),
                static_cast<float>(batch->instancePropertyTextureHeight),
                static_cast<float>(batch->instancePropertyMask));
            item.firstInstance = 0;
            item.instanceCount = 1;
            item.batchKey = static_cast<std::uint64_t>(batchId) + 1;
            item.flipWinding = render::hasNegativeDeterminant(item.world);
            item.batchStateKey =
                item.batchKey | (item.flipWinding ? render::kWindingStateKeyBit : 0);
            item.sortKey.renderQueue = material.renderQueue;
            if (filter != nullptr) {
                item.sortKey.sortingLayer = filter->sortingLayer;
                item.sortKey.sortingOrder = filter->sortingOrder;
                item.sortKey.rendererPriority = filter->rendererPriority;
            }
            item.sortKey.stateKey = item.batchStateKey;
            applyFilter(item, filter);
            applyFrozenMotion(item, m_renderWorld->flags()[slot]);
            m_items.push_back(item);
        }
    }
    m_hasWideSkin = false;
    std::vector<std::uint8_t> wideMesh(m_scene->meshes.size(), 0);
    for (const render::DrawItem& item : m_items) {
        if (item.skin == nullptr || item.meshIndex >= m_scene->meshes.size()) {
            continue;
        }
        if (item.skin->boneCount > 64) {
            m_hasWideSkin = true;
            break;
        }
        std::uint8_t& cached = wideMesh[item.meshIndex];
        if (cached == 0) {
            cached = ecs_deform::maxSkinInfluences(m_scene->meshes[item.meshIndex]) > 4 ? 2 : 1;
        }
        if (cached == 2) {
            m_hasWideSkin = true;
            break;
        }
    }
}

void EcsBatchDrawSource::setOcclusionData(const render::EcsOcclusionSnapshot& snapshot,
                                          const std::span<const float> depth) const {
    if (snapshot.sequence == 0 || snapshot.width == 0 || snapshot.height == 0 ||
        depth.empty() ||
        std::none_of(depth.begin(), depth.end(), [](float value) { return value > 0.0f; })) {
        clearOcclusionData();
        return;
    }
    if (m_hiZOcclusionActive && snapshot.sequence == m_hiZOcclusionSequence) {
        return;
    }

    ecs_occlusion::HiZBuffer next;
    std::string error;
    if (!next.build(depth, snapshot.width, snapshot.height, &error)) {
        clearOcclusionData();
        return;
    }

    m_hiZ = std::move(next);
    m_hiZView = {};
    m_hiZView.viewProjection = snapshot.viewProjection;
    m_hiZView.projection = snapshot.orthographic
                               ? ecs_occlusion::ProjectionType::Orthographic
                               : ecs_occlusion::ProjectionType::Perspective;
    m_hiZView.nearPlane = snapshot.nearPlane;
    m_hiZView.homogeneousDepth = snapshot.homogeneousDepth;
    m_hiZView.originBottomLeft = snapshot.originBottomLeft;
    m_hiZOcclusionSequence = snapshot.sequence;
    m_hiZOcclusionActive = true;
    m_occlusionStats.active = true;
    m_occlusionStats.width = snapshot.width;
    m_occlusionStats.height = snapshot.height;
}

void EcsBatchDrawSource::clearOcclusionData() const {
    m_hiZ.clear();
    m_hiZOcclusionSequence = 0;
    m_hiZOcclusionActive = false;
    m_occlusionStats = {};
}

render::EcsOcclusionStats EcsBatchDrawSource::occlusionStats() const {
    return m_occlusionStats;
}

void EcsBatchDrawSource::setPickIncludeSlots(
    const std::span<const std::uint32_t> slots) {
    m_pickIncludeEnabled = true;
    m_pickIncludeSlots.clear();
    m_pickIncludeSlots.reserve(slots.size());
    m_pickIncludeSlots.insert(slots.begin(), slots.end());
}

void EcsBatchDrawSource::setPickExcludeSlots(
    const std::span<const std::uint32_t> slots) {
    m_pickExcludeEnabled = true;
    m_pickExcludeSlots.clear();
    m_pickExcludeSlots.reserve(slots.size());
    m_pickExcludeSlots.insert(slots.begin(), slots.end());
}

void EcsBatchDrawSource::setPickIncludeEntities(
    const std::span<const std::uint32_t> entityIndices) {
    m_pickIncludeEntitiesEnabled = true;
    m_pickIncludeEntities.clear();
    m_pickIncludeEntities.reserve(entityIndices.size());
    m_pickIncludeEntities.insert(entityIndices.begin(), entityIndices.end());
}

void EcsBatchDrawSource::setPickExcludeEntities(
    const std::span<const std::uint32_t> entityIndices) {
    m_pickExcludeEntitiesEnabled = true;
    m_pickExcludeEntities.clear();
    m_pickExcludeEntities.reserve(entityIndices.size());
    m_pickExcludeEntities.insert(entityIndices.begin(), entityIndices.end());
}

void EcsBatchDrawSource::clearPickFilters() noexcept {
    m_pickIncludeEnabled = false;
    m_pickExcludeEnabled = false;
    m_pickIncludeEntitiesEnabled = false;
    m_pickExcludeEntitiesEnabled = false;
    m_pickIncludeSlots.clear();
    m_pickExcludeSlots.clear();
    m_pickIncludeEntities.clear();
    m_pickExcludeEntities.clear();
}

bool EcsBatchDrawSource::passesPickFilter(const std::uint32_t slot,
                                          const PickFilterMode mode) const noexcept {
    if (m_pickIncludeEnabled && m_pickIncludeSlots.find(slot) == m_pickIncludeSlots.end()) {
        return false;
    }
    if (m_pickExcludeEnabled && m_pickExcludeSlots.find(slot) != m_pickExcludeSlots.end()) {
        return false;
    }
    if (m_renderWorld != nullptr &&
        (m_pickIncludeEntitiesEnabled || m_pickExcludeEntitiesEnabled)) {
        const bool includeEmpty =
            m_pickIncludeEntitiesEnabled && m_pickIncludeEntities.empty();
        if (includeEmpty && mode == PickFilterMode::SelectionOutline) {
            return false;
        }
        const std::uint32_t entityIndex =
            static_cast<std::uint32_t>(entt::to_entity(m_renderWorld->entity(slot)));
        if (m_pickIncludeEntitiesEnabled && !includeEmpty &&
            m_pickIncludeEntities.find(entityIndex) == m_pickIncludeEntities.end()) {
            return false;
        }
        if (m_pickExcludeEntitiesEnabled &&
            m_pickExcludeEntities.find(entityIndex) != m_pickExcludeEntities.end()) {
            return false;
        }
    }
    return true;
}

bool EcsBatchDrawSource::buildPickInstance(const std::uint32_t slot,
                                           render::EcsPickInstance& out,
                                           const PickFilterMode mode) const {
    out = {};
    if (m_renderWorld == nullptr || m_table == nullptr || m_bridge == nullptr ||
        m_scene == nullptr || !m_renderWorld->validSlot(slot)) {
        return false;
    }
    if (!passesPickFilter(slot, mode)) {
        return false;
    }
    const std::uint32_t flags = m_renderWorld->flags()[slot];
    if ((flags & static_cast<std::uint32_t>(RenderEntityFlag::Disabled)) != 0) {
        return false;
    }

    const BatchId batchId = m_renderWorld->batchId(slot);
    const RenderBatch* batch = m_table->batch(batchId);
    if (batch == nullptr || batch->gpuAllocation.empty() || !batch->alive) {
        return false;
    }
    const std::uint32_t slotInBatch = m_renderWorld->slotInBatch(slot);
    if (slotInBatch == kInvalidBatchSlot || slotInBatch >= batch->capacity ||
        slotInBatch >= batch->used.size() || batch->used[slotInBatch] == 0) {
        return false;
    }
    const BatchFilterSettings* filter = m_table->filter(batch->key.filterIndex);
    if (filter != nullptr && filter->shadowCastingMode == BatchShadowMode::ShadowsOnly) {
        return false;
    }
    if (batch->key.materialId >= m_scene->materials.size()) {
        return false;
    }

    const std::uint32_t meshView = m_bridge->findMeshView(
        batch->key.meshId, batch->key.materialId,
        static_cast<std::int32_t>(batch->key.submesh));
    if (meshView >= m_scene->meshes.size()) {
        return false;
    }
    const asset::Mesh& mesh = m_scene->meshes[meshView];
    if (mesh.submeshes.empty() || mesh.submeshes.front().indexCount == 0) {
        return false;
    }
    const asset::SubMesh& submesh = mesh.submeshes.front();

    const asset::Material& material = m_scene->materials[batch->key.materialId];
    out.slot = slot;
    out.meshIndex = meshView;
    out.materialIndex = batch->key.materialId;
    out.subMeshIndex = 0;
    out.indexOffset = submesh.indexOffset;
    out.indexCount = submesh.indexCount;
    out.world = m_renderWorld->localToWorld()[slot];
    out.baseColorFactor = material.baseColorFactor;
    out.alphaCutoff = material.alphaCutoff;
    out.alphaRemapMin = material.alphaRemapMin;
    out.alphaRemapMax = material.alphaRemapMax;
    out.cullMode = material.cullMode;
    out.alphaClip = material.alphaMode == asset::AlphaMode::Mask;
    out.skinned = mesh.hasSkin || mesh.hasMorphTargets();
    if (m_builder != nullptr && batch->instancePropertyMask != 0) {
        Vec4 instanceBaseColor;
        float instanceAlphaCutoff = 0.0f;
        std::uint32_t instancePropertyMask = 0;
        if (m_builder->readPickInstanceProperties(*m_renderWorld, slot, instanceBaseColor,
                                                  instanceAlphaCutoff,
                                                  instancePropertyMask)) {
            if ((instancePropertyMask & kInstanceBaseColorPropertyMask) != 0) {
                out.baseColorFactor = instanceBaseColor;
            }
            if ((instancePropertyMask & kInstanceAlphaCutoffPropertyMask) != 0) {
                out.alphaCutoff = instanceAlphaCutoff;
            }
        }
    }
    for (const render::DrawItem& item : m_items) {
        if (item.objectIndex == slot && item.meshIndex == meshView &&
            item.deformedVertexOffset != UINT32_MAX && item.deformedVertexCount != 0) {
            out.deformedVertexOffset = item.deformedVertexOffset;
            out.deformedVertexCount = item.deformedVertexCount;
            break;
        }
    }
    out.transparent =
        render::isTransparentQueue(render::renderQueueType(material.renderQueue));
    return true;
}

void EcsBatchDrawSource::collectPickInstances(
    std::vector<render::EcsPickInstance>& out) const {
    out.clear();
    if (m_renderWorld == nullptr) {
        return;
    }
    out.reserve(m_renderWorld->liveCount());
    for (std::uint32_t slot = 0; slot < m_renderWorld->slotCount(); ++slot) {
        render::EcsPickInstance instance;
        if (buildPickInstance(slot, instance)) {
            out.push_back(instance);
        }
    }
}

bool EcsBatchDrawSource::fillPickInstance(const std::uint32_t slot,
                                          render::EcsPickInstance& out) const {
    return buildPickInstance(slot, out, PickFilterMode::SelectionOutline);
}

void EcsBatchDrawSource::updateDeformation() const {
    m_deformation.beginFrame();
    m_deformedBoundsActive = false;
    m_deformedBoundsCount = 0;
    std::vector<PreviousDeformation> next;
    if (m_renderWorld != nullptr) {
        next.resize(m_renderWorld->slotCount());
    }
    if (m_scene == nullptr) {
        m_previousDeformations.clear();
        return;
    }
    for (render::DrawItem& item : m_items) {
        item.deformedVertexOffset = UINT32_MAX;
        item.sourceVertexOffset = UINT32_MAX;
        item.deformedVertexCount = 0;
        item.previousDeformedVertexOffset = UINT32_MAX;
        item.previousDeformedVertexCount = 0;
        item.skinInfluenceCount = 0;
        item.skinMatrixOffset = UINT32_MAX;
        item.skinBoneCount = 0;
        item.sparseRangeOffset = UINT32_MAX;
        item.morphRangeOffset = UINT32_MAX;
        item.morphWeightOffset = UINT32_MAX;
        item.morphTargetCount = 0;
        item.cpuSkinned = false;
        if (item.meshIndex >= m_scene->meshes.size()) {
            continue;
        }
        const asset::Mesh& mesh = m_scene->meshes[item.meshIndex];
        if (m_renderWorld != nullptr && item.objectIndex < m_renderWorld->slotCount()) {
            item.worldBounds = m_renderWorld->worldBounds()[item.objectIndex];
        }
        if (!mesh.submeshes.empty()) {
            item.localBounds = mesh.submeshes.front().bounds;
        }
        const bool hasSkin = mesh.hasSkin && item.skin != nullptr && item.skin->valid();
        if (!hasSkin && !mesh.hasMorphTargets()) {
            continue;
        }
        const std::uint32_t owner =
            m_renderWorld != nullptr ? static_cast<std::uint32_t>(m_renderWorld->entity(item.objectIndex))
                                     : UINT32_MAX;
        if (item.objectIndex < m_previousDeformations.size()) {
            const PreviousDeformation& previous = m_previousDeformations[item.objectIndex];
            if (previous.owner == owner && previous.meshIndex == item.meshIndex &&
                previous.vertexCount == static_cast<std::uint32_t>(mesh.vertices.size())) {
                item.previousDeformedVertexOffset = previous.deformedVertexOffset;
                item.previousDeformedVertexCount = previous.vertexCount;
            }
        }
        std::span<const float> morphWeights(mesh.morphWeights);
        const std::uint32_t morphTargetCount = static_cast<std::uint32_t>(
            std::min<std::size_t>(mesh.morphTargets.size(), asset::kMaxMorphTargets));
        if (m_renderWorld != nullptr && item.objectIndex < m_renderWorld->slotCount()) {
            const ecs::BlendShapeWeights& weights =
                m_renderWorld->blendShapeWeights()[item.objectIndex];
            if (weights.count == morphTargetCount && weights.count != 0) {
                morphWeights = std::span<const float>(weights.values.data(), weights.count);
            }
        }
        const asset::Skin& skin = hasSkin ? *item.skin : morphOnlySkin();
        const ecs_deform::DeformationAllocation allocation = m_deformation.push(
            mesh, skin, static_cast<std::uint64_t>(item.meshIndex) + 1u, morphWeights,
            m_cpuSkinningEnabled, m_deformedBoundsEnabled);
        if (!allocation.valid()) {
            continue;
        }
        item.deformedVertexOffset = allocation.deformedVertexOffset;
        item.sourceVertexOffset = allocation.sourceVertexOffset;
        item.deformedVertexCount = allocation.vertexCount;
        item.skinInfluenceCount = allocation.influenceCount;
        item.skinMatrixOffset = allocation.skinMatrixOffset;
        item.skinBoneCount = allocation.boneCount;
        item.sparseRangeOffset = allocation.sparseRangeOffset;
        item.morphRangeOffset = allocation.morphRangeOffset;
        item.morphWeightOffset = allocation.morphWeightOffset;
        item.morphTargetCount = allocation.morphTargetCount;
        item.cpuSkinned = allocation.cpuSkinning;
        if (allocation.boundsValid) {
            item.localBounds = allocation.localBounds;
            item.worldBounds = transformBounds(item.world, allocation.localBounds);
            m_deformedBoundsActive = true;
            ++m_deformedBoundsCount;
        }

        if (item.objectIndex < next.size()) {
            next[item.objectIndex] = PreviousDeformation{allocation.deformedVertexOffset,
                                                          allocation.vertexCount, item.meshIndex,
                                                          owner};
        }
    }
    m_previousDeformations = std::move(next);
}

void EcsBatchDrawSource::resetDeformationHistory() const {
    m_previousDeformations.clear();
    for (render::DrawItem& item : m_items) {
        item.previousDeformedVertexOffset = UINT32_MAX;
        item.previousDeformedVertexCount = 0;
    }
}

bool EcsBatchDrawSource::deformationFrame(render::DeformationFrameView& frame) const {
    const auto vertices = m_deformation.sourceVertices();
    const auto matrices = m_deformation.skinMatrices();
    if (vertices.empty() || matrices.empty()) {
        return false;
    }
    frame.sourceVertices = vertices;
    frame.skinMatrices = matrices;
    frame.morphRanges = m_deformation.morphRanges();
    frame.morphDeltas = m_deformation.morphDeltas();
    frame.morphWeights = m_deformation.morphWeights();
    frame.sparseSkin = m_deformation.sparseSkin();
    frame.cpuDeformedVertices = m_deformation.cpuDeformedVertices();
    frame.cpuDeformedPositions = m_deformation.cpuDeformedPositions();
    frame.cpuSkinning = m_cpuSkinningEnabled;
    frame.deformedVertexCount = m_deformation.activeLayout().deformedVertexCount();
    frame.activeIndex = m_deformation.activeIndex();
    return frame.valid();
}

void EcsBatchDrawSource::applyGpuDeformedBounds(
    const std::span<const render::GpuDeformedBoundsKey> keys,
    const std::span<const Bounds> bounds) const {
    if (keys.size() != bounds.size() || keys.empty()) {
        return;
    }
    std::unordered_map<std::uint64_t, Bounds> byObject;
    byObject.reserve(keys.size());
    for (std::size_t index = 0; index < keys.size(); ++index) {
        if (!bounds[index].valid()) {
            continue;
        }
        const std::uint64_t key =
            (static_cast<std::uint64_t>(keys[index].objectIndex) << 32) |
            static_cast<std::uint64_t>(keys[index].meshIndex);
        byObject.emplace(key, bounds[index]);
    }
    if (byObject.empty()) {
        return;
    }

    for (render::DrawItem& item : m_items) {
        if (item.cpuSkinned || item.deformedVertexOffset == UINT32_MAX) {
            continue;
        }
        const std::uint64_t key =
            (static_cast<std::uint64_t>(item.objectIndex) << 32) |
            static_cast<std::uint64_t>(item.meshIndex);
        const auto it = byObject.find(key);
        if (it == byObject.end()) {
            continue;
        }
        item.localBounds = it->second;
        item.worldBounds = transformBounds(item.world, it->second);
        m_deformedBoundsActive = true;
        ++m_deformedBoundsCount;
    }
}

bool EcsBatchDrawSource::buildShadowGpuData(const render::DrawItemView& shadowItems,
                                            std::vector<std::uint32_t>& casterIndices,
                                            std::vector<render::EcsShadowBatch>& batches) const {
    casterIndices.clear();
    batches.clear();
    if (m_table == nullptr || m_renderWorld == nullptr || m_store == nullptr) {
        return false;
    }

    for (const render::DrawItem& item : shadowItems) {
        if (item.batchKey == 0 || item.skin != nullptr) {
            return false;
        }
        const BatchId batchId = static_cast<BatchId>(item.batchKey - 1u);
        const RenderBatch* batch = m_table->batch(batchId);
        if (batch == nullptr || batch->gpuAllocation.empty() ||
            batch->gpuStride != m_store->stride()) {
            return false;
        }
        if (casterIndices.size() > UINT32_MAX) {
            return false;
        }

        render::EcsShadowBatch output;
        output.firstCaster = static_cast<std::uint32_t>(casterIndices.size());
        const auto slotInBatch = m_renderWorld->slotInBatch();
        for (const std::uint32_t slot : m_renderWorld->slotsForBatch(batchId)) {
            if (!m_renderWorld->validSlot(slot)) {
                continue;
            }
            const std::uint32_t localSlot = slotInBatch[slot];
            if (localSlot == kInvalidBatchSlot || localSlot >= batch->highWater ||
                batch->used[localSlot] == 0) {
                continue;
            }
            const std::uint64_t gpuInstance =
                m_table->gpuInstanceIndex(BatchSlot{batchId, localSlot});
            if (gpuInstance > UINT32_MAX) {
                return false;
            }
            casterIndices.push_back(static_cast<std::uint32_t>(gpuInstance));
        }

        output.casterCount =
            static_cast<std::uint32_t>(casterIndices.size()) - output.firstCaster;
        output.indexOffset = item.indexOffset;
        output.indexCount = item.indexCount;
        if (item.localBounds.valid()) {
            const Vec3 center = item.localBounds.center();
            const Vec3 extents = item.localBounds.extents();
            output.localCenter = Vec4(center.x, center.y, center.z, 0.0f);
            output.localExtents = Vec4(extents.x, extents.y, extents.z, 1.0f);
        } else {
            output.localCenter = Vec4();
            output.localExtents = Vec4(0.0f, 0.0f, 0.0f, 0.0f);
        }
        batches.push_back(output);
    }
    return true;
}

EcsBatchDrawSource::~EcsBatchDrawSource() {
    releaseCompactionIndexBuffers();
    for (InstanceStore& store : m_compactedStores) {
        store.shutdown();
    }
}

void EcsBatchDrawSource::setGpuCompactionEnabled(const bool enabled) const {
    if (m_compactedStoresInitialized) {
        return;
    }
    m_gpuCompactionEnabled = enabled && m_store != nullptr && m_store->gpuBacked();
}

void EcsBatchDrawSource::releaseCompactionIndexBuffers() const {
    gfx::ResourceManager* resources = m_store != nullptr ? m_store->resourceManager() : nullptr;
    if (resources != nullptr) {
        for (gfx::BufferHandle& buffer : m_compactionIndexBuffers) {
            if (buffer.valid()) {
                resources->destroyBuffer(buffer);
            }
        }
    }
    m_compactionIndexBuffers = {};
    m_compactionIndexCapacities = {};
    m_compactionBufferIndex = 0;
    m_gpuCompactionCount = 0;
}

bool EcsBatchDrawSource::ensureCompactionIndexBuffer(const std::uint32_t count) const {
    if (count == 0 || m_store == nullptr) {
        return false;
    }
    gfx::ResourceManager* resources = m_store->resourceManager();
    const std::uint32_t stride = m_store->stride();
    if (resources == nullptr || stride == 0 || stride % 16 != 0 || count > UINT32_MAX - 2u) {
        return false;
    }

    const std::uint32_t required = count + 2u;
    if (required > UINT32_MAX / sizeof(std::uint32_t)) {
        return false;
    }
    const std::uint32_t writeIndex =
        (m_compactionBufferIndex + 1u) % static_cast<std::uint32_t>(m_compactionIndexBuffers.size());
    gfx::BufferHandle& buffer = m_compactionIndexBuffers[writeIndex];
    if (!buffer.valid() || m_compactionIndexCapacities[writeIndex] < required) {
        if (buffer.valid()) {
            resources->destroyBuffer(buffer);
        }
        gfx::BufferDesc desc;
        desc.type = gfx::BufferType::Storage;
        desc.count = required;
        desc.flags = BGFX_BUFFER_COMPUTE_READ;
        desc.name = "ecs.compactionIndices";
        buffer = resources->createBuffer(desc);
        m_compactionIndexCapacities[writeIndex] = buffer.valid() ? required : 0u;
        if (!buffer.valid()) {
            return false;
        }
    }

    m_compactionUploadData.resize(required);
    m_compactionUploadData[0] = count;
    m_compactionUploadData[1] = stride / 16u;
    std::copy(m_compactedSourceIndices.begin(), m_compactedSourceIndices.end(),
              m_compactionUploadData.begin() + 2);
    if (!resources->updateBuffer(buffer, m_compactionUploadData.data(),
                                static_cast<std::uint32_t>(m_compactionUploadData.size() *
                                                           sizeof(std::uint32_t)))) {
        return false;
    }
    m_compactionBufferIndex = writeIndex;
    m_gpuCompactionCount = count;
    return true;
}

bool EcsBatchDrawSource::ensureCompactedStore() const {
    if (m_compactedStoresInitialized) {
        return true;
    }
    m_compactedStoresInitialized = true;
    if (m_store == nullptr) {
        return false;
    }

    for (InstanceStore& store : m_compactedStores) {
        InstanceStoreConfig config;
        config.allocatorBytes = 1ull << 30;
        config.initialBufferBytes = 1ull << 20;
        config.maxBufferBytes = 1ull << 30;
        config.copyChunkBytes = 4ull << 20;
        config.bufferFlags =
            m_gpuCompactionEnabled ? BGFX_BUFFER_COMPUTE_READ_WRITE : BGFX_BUFFER_NONE;
        config.name = "ecs.compactedInstances";
        if (!store.initialize(m_store->resourceManager(), m_store->layout(), config)) {
            return false;
        }
    }
    if (!m_store->gpuBacked()) {
        return true;
    }
    for (const InstanceStore& store : m_compactedStores) {
        if (!store.buffer().valid()) {
            return false;
        }
    }
    return true;
}

void EcsBatchDrawSource::prepare(const render::ViewState& viewState) const {
    const bool occlusionActive = m_hiZOcclusionActive && m_hiZ.valid();
    m_occlusionStats = {};
    m_occlusionStats.active = occlusionActive;
    if (occlusionActive) {
        m_occlusionStats.width = m_hiZ.width();
        m_occlusionStats.height = m_hiZ.height();
    }

    const Vec3 cameraPosition = viewState.cameraPosition();
    for (render::DrawItem& item : m_items) {
        const Vec3 center = item.worldBounds.valid()
                                ? item.worldBounds.center()
                                : Vec3(item.world.values[12], item.world.values[13],
                                       item.world.values[14]);
        item.distance = length(cameraPosition - center);
        item.sortKey.distance = item.distance;
        item.sortKey.quantizedDistance = render::quantizeDrawDistance(item.distance);
        item.sortKey.stateKey =
            item.batchStateKey != 0 ? item.batchStateKey : item.batchKey;
    }

    m_renderCommands.clear();
    m_compactedData.clear();
    m_compactedSourceIndices.clear();
    m_gpuCompactionCount = 0;
    m_drawRangeCount = 0;
    m_commandPathActive = false;
    if (!m_commandPathEnabled || m_table == nullptr || m_renderWorld == nullptr ||
        m_store == nullptr || m_items.empty() || m_deformedBoundsActive) {
        return;
    }
    // Skinned entities are emitted as per-instance draws because their bone
    // palettes are per draw; the batch command path cannot represent them.
    for (const render::DrawItem& item : m_items) {
        if (item.skin != nullptr) {
            return;
        }
    }

    CullingSplit split;
    const auto& frustumPlanes = viewState.constants().frustumPlanes;
    split.cullingPlanes.assign(frustumPlanes.begin(), frustumPlanes.end());
    split.mask = 1;

    CullingView view;
    view.type = CullingViewType::Camera;
    view.splits.push_back(std::move(split));
    view.cameraPosition = cameraPosition;
    const CullingSplits splits(view);

    struct ItemPlan {
        std::uint32_t itemIndex = 0;
        BatchId batch = kInvalidBatch;
        bool compact = false;
        bool batchInside = false;
    };

    std::vector<ItemPlan> plans;
    std::vector<std::uint32_t> transparentItems;
    bool hasCompacted = false;
    for (std::size_t itemIndex = 0; itemIndex < m_items.size(); ++itemIndex) {
        const render::DrawItem& item = m_items[itemIndex];
        if (item.batchKey == 0 || item.skin != nullptr) {
            continue;
        }
        if (item.transparent) {
            if (!item.worldBounds.valid() || item.instanceCount == 0) {
                continue;
            }
            if (splits.intersectInstance(0, item.worldBounds) == IntersectResult::Out) {
                continue;
            }
            transparentItems.push_back(static_cast<std::uint32_t>(itemIndex));
            continue;
        }

        const BatchId batchId = static_cast<BatchId>(item.batchKey - 1);
        const RenderBatch* batch = m_table->batch(batchId);
        if (batch == nullptr || !item.worldBounds.valid()) {
            return;
        }

        const IntersectResult result = splits.intersectBatch(0, item.worldBounds);
        if (result == IntersectResult::Out) {
            continue;
        }

        ItemPlan plan;
        plan.itemIndex = static_cast<std::uint32_t>(itemIndex);
        plan.batch = batchId;
        plan.batchInside = result == IntersectResult::In;
        plan.compact = result == IntersectResult::Partial ||
                       batch->liveCount != item.instanceCount ||
                       (occlusionActive && item.instanceCount != 0);
        hasCompacted = hasCompacted || plan.compact;
        plans.push_back(plan);
    }
    if (plans.empty() && transparentItems.empty()) {
        m_commandPathActive = true;
        return;
    }
    m_drawRangeCount = static_cast<std::uint32_t>(plans.size() + transparentItems.size());

    std::vector<std::uint32_t> compactBegin(plans.size(), UINT32_MAX);
    std::vector<std::uint32_t> compactCount(plans.size(), 0u);
    if (hasCompacted) {
        if (!ensureCompactedStore()) {
            return;
        }

        const auto slotInBatch = m_renderWorld->slotInBatch();
        const auto worldBounds = m_renderWorld->worldBounds();
        for (std::size_t planIndex = 0; planIndex < plans.size(); ++planIndex) {
            const ItemPlan& plan = plans[planIndex];
            if (!plan.compact) {
                continue;
            }
            const RenderBatch* batch = m_table->batch(plan.batch);
            if (batch == nullptr) {
                return;
            }
            const std::uint32_t begin = static_cast<std::uint32_t>(m_compactedSourceIndices.size());
            for (const std::uint32_t slot : m_renderWorld->slotsForBatch(plan.batch)) {
                if (!m_renderWorld->validSlot(slot)) {
                    continue;
                }
                const std::uint32_t batchSlot = slotInBatch[slot];
                if (batchSlot == kInvalidBatchSlot || batchSlot >= batch->highWater ||
                    batch->used[batchSlot] == 0) {
                    continue;
                }
                if (!plan.batchInside &&
                    splits.intersectInstance(0, worldBounds[slot]) == IntersectResult::Out) {
                    continue;
                }
                if (occlusionActive) {
                    ++m_occlusionStats.tested;
                    if (m_hiZ.test(worldBounds[slot], m_hiZView) ==
                        ecs_occlusion::HiZResult::Occluded) {
                        ++m_occlusionStats.occluded;
                        continue;
                    }
                }
                const std::uint64_t gpuInstance =
                    m_table->gpuInstanceIndex(BatchSlot{plan.batch, batchSlot});
                if (gpuInstance > UINT32_MAX || m_compactedSourceIndices.size() >= UINT32_MAX) {
                    return;
                }
                m_compactedSourceIndices.push_back(static_cast<std::uint32_t>(gpuInstance));
            }
            compactBegin[planIndex] = begin;
            compactCount[planIndex] =
                static_cast<std::uint32_t>(m_compactedSourceIndices.size()) - begin;
        }
    }

    const std::uint32_t stride = m_store->stride();
    const std::span<const std::byte> sourceData = m_store->cpuData();
    const bool gpuCompaction = m_gpuCompactionEnabled;
    std::vector<render::EcsDrawCommand> commands;
    commands.reserve(plans.size());

    for (std::size_t planIndex = 0; planIndex < plans.size(); ++planIndex) {
        const ItemPlan& plan = plans[planIndex];
        const render::DrawItem& item = m_items[plan.itemIndex];
        if (!plan.compact) {
            std::uint32_t remaining = item.instanceCount;
            std::uint32_t firstInstance = item.firstInstance;
            while (remaining != 0) {
                const std::uint32_t count = std::min(remaining, kMaxInstancesPerDrawCommand);
                commands.push_back(render::EcsDrawCommand{plan.itemIndex, firstInstance, count,
                                                           false});
                firstInstance += count;
                remaining -= count;
            }
            continue;
        }

        const std::uint32_t begin = compactBegin[planIndex];
        const std::uint32_t compacted = compactCount[planIndex];
        std::uint32_t processed = 0;
        while (processed < compacted) {
            const std::uint32_t count =
                std::min<std::uint32_t>(compacted - processed, kMaxInstancesPerDrawCommand);
            const std::uint64_t compactVertex =
                gpuCompaction ? static_cast<std::uint64_t>(begin) + processed
                              : m_compactedData.size() / stride;
            if (compactVertex > UINT32_MAX) {
                m_compactedData.clear();
                m_compactedSourceIndices.clear();
                return;
            }
            if (!gpuCompaction) {
                for (std::uint32_t index = 0; index < count; ++index) {
                    const std::uint32_t sourceIndex =
                        m_compactedSourceIndices[begin + processed + index];
                    const std::uint64_t sourceOffset =
                        static_cast<std::uint64_t>(sourceIndex) * stride;
                    if (sourceOffset > sourceData.size() ||
                        stride > sourceData.size() - sourceOffset) {
                        m_compactedData.clear();
                        m_compactedSourceIndices.clear();
                        return;
                    }
                    const std::byte* source = sourceData.data() + sourceOffset;
                    m_compactedData.insert(m_compactedData.end(), source, source + stride);
                }
            }
            commands.push_back(render::EcsDrawCommand{
                plan.itemIndex, static_cast<std::uint32_t>(compactVertex), count, true});
            processed += count;
        }
    }

    for (const std::uint32_t itemIndex : transparentItems) {
        const render::DrawItem& item = m_items[itemIndex];
        for (std::uint32_t offset = 0; offset < item.instanceCount; ++offset) {
            if (item.firstInstance > UINT32_MAX - offset) {
                m_compactedData.clear();
                m_compactedSourceIndices.clear();
                return;
            }
            commands.push_back(render::EcsDrawCommand{
                itemIndex, item.firstInstance + offset, 1, false});
        }
    }

    if (commands.empty()) {
        m_compactedData.clear();
        m_compactedSourceIndices.clear();
        m_commandPathActive = true;
        return;
    }
    if (gpuCompaction && !m_compactedSourceIndices.empty()) {
        const std::uint32_t writeIndex =
            (m_compactedStoreIndex + 1u) % static_cast<std::uint32_t>(m_compactedStores.size());
        InstanceStore& store = m_compactedStores[writeIndex];
        const std::uint64_t compactBytes =
            static_cast<std::uint64_t>(m_compactedSourceIndices.size()) * stride;
        const std::uint32_t count = static_cast<std::uint32_t>(m_compactedSourceIndices.size());
        if (compactBytes > UINT32_MAX || !store.ensureCapacity(compactBytes) ||
            !ensureCompactionIndexBuffer(count)) {
            m_compactedData.clear();
            m_compactedSourceIndices.clear();
            return;
        }
        m_compactedStoreIndex = writeIndex;
    } else if (!m_compactedData.empty()) {
        const std::uint32_t writeIndex =
            (m_compactedStoreIndex + 1u) % static_cast<std::uint32_t>(m_compactedStores.size());
        InstanceStore& store = m_compactedStores[writeIndex];
        if (m_compactedData.size() > UINT32_MAX ||
            !store.ensureCapacity(m_compactedData.size()) ||
            !store.writeGpu(0, m_compactedData.data(), m_compactedData.size())) {
            m_compactedData.clear();
            m_compactedSourceIndices.clear();
            return;
        }
        m_compactedStoreIndex = writeIndex;
    }

    m_renderCommands = std::move(commands);
    m_commandPathActive = true;
}

std::uint32_t EcsBatchDrawSource::compactedInstanceCount() const {
    return static_cast<std::uint32_t>(m_compactedSourceIndices.size());
}

gfx::BufferHandle EcsBatchDrawSource::instanceBuffer() const {
    return m_store != nullptr ? m_store->buffer() : gfx::BufferHandle{};
}

gfx::TextureHandle EcsBatchDrawSource::instancePropertyTexture(
    const std::uint64_t batchKey) const {
    if (m_builder == nullptr || batchKey == 0 || batchKey > static_cast<std::uint64_t>(UINT32_MAX)) {
        return {};
    }
    return m_builder->instancePropertyTexture(static_cast<BatchId>(batchKey - 1u));
}

std::uint32_t EcsBatchDrawSource::instanceStride() const {
    return m_store != nullptr ? m_store->stride() : 0;
}

gfx::BufferHandle EcsBatchDrawSource::commandInstanceBuffer() const {
    return m_compactedStores[m_compactedStoreIndex].buffer();
}

bool EcsBatchDrawSource::gpuCompactionActive() const {
    return m_gpuCompactionEnabled && m_gpuCompactionCount != 0 &&
           m_compactionIndexBuffers[m_compactionBufferIndex].valid() &&
           commandInstanceBuffer().valid();
}

gfx::BufferHandle EcsBatchDrawSource::compactionIndexBuffer() const {
    return m_compactionIndexBuffers[m_compactionBufferIndex];
}

} // namespace hbg::ecs_render
