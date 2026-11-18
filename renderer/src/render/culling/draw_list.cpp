#include "render/culling/draw_list.h"

#include "render/culling/draw_source.h"
#include "render/culling/frustum.h"

#include <algorithm>
#include <cstdint>
#include <limits>

namespace hbg::render {
namespace {

uint64_t makeDrawStateKey(uint32_t materialIndex, uint32_t meshIndex, uint32_t subMeshIndex) {
    return (static_cast<uint64_t>(materialIndex) << 40) | ((static_cast<uint64_t>(meshIndex) & 0xffffffu) << 16) |
           (static_cast<uint64_t>(subMeshIndex) & 0xffffu);
}

uint64_t makeFilterStateKey(const RenderObject& object) {
    uint64_t hash = 1469598103934665603ull;
    const auto mix = [&hash](const uint64_t value) {
        hash ^= value;
        hash *= 1099511628211ull;
    };

    mix(object.lightLayerMask);
    mix(static_cast<std::uint8_t>(object.shadowCastingMode));
    mix(static_cast<std::uint8_t>(object.motionMode));
    mix(object.receiveShadows ? 1u : 0u);
    mix(object.staticShadowCaster ? 1u : 0u);
    return hash;
}

float itemDistance(const Vec3& cameraPosition, const Mat4& world, const Bounds& bounds) {
    const Vec3 center = bounds.valid() ? bounds.center() : Vec3(world.values[12], world.values[13], world.values[14]);
    return length(cameraPosition - center);
}

} // namespace

void DrawList::clear() {
    m_items.clear();
    m_batches.clear();
    m_filteredCount = 0;
    m_culledCount = 0;
}

void DrawList::buildCulled(const DrawList& source, const std::array<Vec4, 6>& planes) {
    clear();
    m_items.reserve(source.m_items.size());
    for (const DrawItem& item : source.m_items) {
        if (intersectsFrustum(planes, item.worldBounds)) {
            m_items.push_back(item);
        }
    }
    m_filteredCount = source.m_filteredCount;
    m_culledCount = static_cast<uint32_t>(source.m_items.size() - m_items.size());

    m_batches.reserve(m_items.size());
    for (std::size_t index = 0; index < m_items.size(); ++index) {
        const DrawItem& item = m_items[index];
        if (m_batches.empty() || m_batches.back().stateKey != item.batchKey ||
            m_batches.back().filterKey != item.filterKey) {
            DrawBatch batch;
            batch.firstItem = static_cast<uint32_t>(index);
            batch.itemCount = 1;
            batch.stateKey = item.batchKey;
            batch.filterKey = item.filterKey;
            batch.meshIndex = item.meshIndex;
            batch.materialIndex = item.materialIndex;
            m_batches.push_back(batch);
        } else {
            ++m_batches.back().itemCount;
        }
    }
}

void DrawList::buildFromSource(const EcsDrawSource& source, const ViewState& viewState,
                               const DrawListDesc& desc) {
    clear();
    const auto sourceItems = source.items();
    m_items.reserve(sourceItems.size());

    const Vec3 cameraPosition = viewState.cameraPosition();
    const std::array<Vec4, 6>& planes = viewState.constants().frustumPlanes;

    for (const DrawItem& sourceItem : sourceItems) {
        if (sourceItem.meshIndex == UINT32_MAX || sourceItem.indexCount == 0) {
            ++m_filteredCount;
            continue;
        }
        if ((sourceItem.passMask & desc.passTags) == 0 ||
            !desc.queueRange.contains(sourceItem.sortKey.renderQueue)) {
            ++m_filteredCount;
            continue;
        }
        if (desc.frustumCull && !intersectsFrustum(planes, sourceItem.worldBounds)) {
            ++m_culledCount;
            continue;
        }

        DrawItem item = sourceItem;
        item.distance = itemDistance(cameraPosition, item.world, item.worldBounds);
        item.sortKey.distance = item.distance;
        item.sortKey.quantizedDistance = quantizeDrawDistance(item.distance);
        item.sortKey.stateKey = item.batchKey;
        item.sortKey.sequence = static_cast<uint32_t>(m_items.size());
        m_items.push_back(item);
    }

    std::stable_sort(m_items.begin(), m_items.end(), [&desc](const DrawItem& lhs, const DrawItem& rhs) {
        return drawSortKeyLess(lhs.sortKey, rhs.sortKey, desc.sortingCriteria);
    });

    m_batches.reserve(m_items.size());
    for (std::size_t index = 0; index < m_items.size(); ++index) {
        const DrawItem& item = m_items[index];
        bool newBatch = m_batches.empty() || m_batches.back().stateKey != item.batchKey ||
                        m_batches.back().filterKey != item.filterKey;
        if (!newBatch && item.persistentInstances) {
            const DrawItem& first = m_items[m_batches.back().firstItem];
            newBatch = first.firstInstance + first.instanceCount != item.firstInstance;
        }
        if (newBatch) {
            DrawBatch batch;
            batch.firstItem = static_cast<uint32_t>(index);
            batch.itemCount = 1;
            batch.stateKey = item.batchKey;
            batch.filterKey = item.filterKey;
            batch.meshIndex = item.meshIndex;
            batch.materialIndex = item.materialIndex;
            m_batches.push_back(batch);
        } else {
            ++m_batches.back().itemCount;
        }
    }
}

void DrawList::build(const RenderScene& scene, const ViewState& viewState, const DrawListDesc& desc) {
    clear();
    m_items.reserve(scene.objects.size());

    const Vec3 cameraPosition = viewState.cameraPosition();
    const std::array<Vec4, 6>& planes = viewState.constants().frustumPlanes;

    for (uint32_t objectIndex = 0; objectIndex < scene.objects.size(); ++objectIndex) {
        const RenderObject& object = scene.objects[objectIndex];
        if (object.meshIndex >= scene.meshes.size()) {
            ++m_filteredCount;
            continue;
        }
        const asset::Mesh& mesh = scene.meshes[object.meshIndex];
        for (uint32_t subMeshIndex = 0; subMeshIndex < mesh.submeshes.size(); ++subMeshIndex) {
            const asset::SubMesh& subMesh = mesh.submeshes[subMeshIndex];
            if (subMesh.materialIndex >= scene.materials.size()) {
                ++m_filteredCount;
                continue;
            }

            const asset::Material& material = scene.materials[subMesh.materialIndex];
            ShaderPassMask passMask = defaultShaderPassMask(material);
            if (object.shadowCastingMode == ShadowCastingMode::Off) {
                passMask &= ~shaderPassMask(ShaderPass::ShadowCaster);
            } else if (object.shadowCastingMode == ShadowCastingMode::ShadowsOnly) {
                passMask &= shaderPassMask(ShaderPass::ShadowCaster);
            }
            if (object.motionMode == MotionVectorGenerationMode::Camera) {
                passMask &= ~kMotionVectorsPassMask;
            }
            if ((passMask & desc.passTags) == 0) {
                ++m_filteredCount;
                continue;
            }

            const int renderQueue = material.renderQueue;
            if (!desc.queueRange.contains(renderQueue)) {
                ++m_filteredCount;
                continue;
            }

            const Bounds worldBounds =
                subMesh.bounds.valid() ? transformBounds(object.world, subMesh.bounds) : object.worldBounds;
            if (desc.frustumCull && !intersectsFrustum(planes, worldBounds)) {
                ++m_culledCount;
                continue;
            }

            const RenderQueueType queueType = renderQueueType(renderQueue);
            const uint64_t stateKey = makeDrawStateKey(subMesh.materialIndex, object.meshIndex, subMeshIndex);
            const uint64_t filterKey = makeFilterStateKey(object);

            DrawItem item;
            item.objectIndex = objectIndex;
            item.meshIndex = object.meshIndex;
            item.subMeshIndex = subMeshIndex;
            item.materialIndex = subMesh.materialIndex;
            item.indexOffset = subMesh.indexOffset;
            item.indexCount = subMesh.indexCount;
            item.world = object.world;
            item.prevWorld = object.prevWorld;
            item.worldBounds = worldBounds;
            item.distance = itemDistance(cameraPosition, object.world, worldBounds);
            item.queueType = queueType;
            item.passMask = passMask;
            item.lightLayerMask = object.lightLayerMask;
            item.shadowCastingMode = object.shadowCastingMode;
            item.motionMode = object.motionMode;
            item.receiveShadows = object.receiveShadows;
            item.staticShadowCaster = object.staticShadowCaster;
            item.transparent = isTransparentQueue(queueType);
            item.batchKey = stateKey;
            item.filterKey = filterKey;
            item.sortKey.sortingLayer = object.sortingLayer;
            item.sortKey.renderQueue = renderQueue;
            item.sortKey.rendererPriority = object.rendererPriority;
            item.sortKey.sortingOrder = object.sortingOrder;
            item.sortKey.distance = item.distance;
            item.sortKey.quantizedDistance = quantizeDrawDistance(item.distance);
            item.sortKey.stateKey = stateKey;
            item.sortKey.sequence = static_cast<uint32_t>(m_items.size());
            m_items.push_back(item);
        }
    }

    std::stable_sort(m_items.begin(), m_items.end(), [&desc](const DrawItem& lhs, const DrawItem& rhs) {
        return drawSortKeyLess(lhs.sortKey, rhs.sortKey, desc.sortingCriteria);
    });

    m_batches.reserve(m_items.size());
    for (std::size_t index = 0; index < m_items.size(); ++index) {
        const DrawItem& item = m_items[index];
        if (m_batches.empty() || m_batches.back().stateKey != item.batchKey ||
            m_batches.back().filterKey != item.filterKey) {
            DrawBatch batch;
            batch.firstItem = static_cast<uint32_t>(index);
            batch.itemCount = 1;
            batch.stateKey = item.batchKey;
            batch.filterKey = item.filterKey;
            batch.meshIndex = item.meshIndex;
            batch.materialIndex = item.materialIndex;
            m_batches.push_back(batch);
        } else {
            ++m_batches.back().itemCount;
        }
    }
}

} // namespace hbg::render
