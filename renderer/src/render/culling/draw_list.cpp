#include "render/culling/draw_list.h"

#include "render/culling/draw_source.h"
#include "render/culling/frustum.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <vector>

namespace hbg::render {
namespace {

uint64_t makeDrawStateKey(uint32_t materialIndex, uint32_t meshIndex, uint32_t subMeshIndex,
                          bool flipWinding) {
    uint64_t key = (static_cast<uint64_t>(materialIndex) << 40) |
                   ((static_cast<uint64_t>(meshIndex) & 0xffffffu) << 16) |
                   (static_cast<uint64_t>(subMeshIndex) & 0xffffu);
    if (flipWinding) {
        key ^= kWindingStateKeyBit;
    }
    return key;
}

uint64_t effectiveDrawStateKey(const DrawItem& item) {
    return item.batchStateKey != 0 ? item.batchStateKey : item.batchKey;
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

struct SortItem {
    const DrawItem* item = nullptr;
    DrawSortKey key;
};

} // namespace

void DrawList::clear() {
    m_ownedItems.clear();
    m_itemPointers.clear();
    m_batches.clear();
    m_filteredCount = 0;
    m_culledCount = 0;
}

void DrawList::buildBatches() {
    m_batches.reserve(m_itemPointers.size());
    for (std::size_t index = 0; index < m_itemPointers.size(); ++index) {
        const DrawItem& item = *m_itemPointers[index];
        const DrawItem* previous =
            m_batches.empty() ? nullptr : m_itemPointers[m_batches.back().firstItem];
        const DrawItem* last = index == 0 ? nullptr : m_itemPointers[index - 1];
        bool newBatch = m_batches.empty() ||
                        m_batches.back().stateKey != effectiveDrawStateKey(item) ||
                        m_batches.back().filterKey != item.filterKey ||
                        item.forceSeparateBatch ||
                        (previous != nullptr && previous->forceSeparateBatch);
        if (!newBatch && item.persistentInstances) {
            const DrawItem& first = *previous;
            newBatch = first.firstInstance + first.instanceCount != item.firstInstance;
        }
        if (!newBatch && item.skin != nullptr) {
            newBatch = last == nullptr || last->skin == nullptr || last->transparent ||
                        item.transparent || last->meshIndex != item.meshIndex ||
                        item.firstInstance == UINT32_MAX ||
                        last->firstInstance + last->instanceCount != item.firstInstance;
        }
        if (newBatch) {
            DrawBatch batch;
            batch.firstItem = static_cast<uint32_t>(index);
            batch.itemCount = 1;
            batch.stateKey = effectiveDrawStateKey(item);
            batch.filterKey = item.filterKey;
            batch.meshIndex = item.meshIndex;
            batch.materialIndex = item.materialIndex;
            m_batches.push_back(batch);
        } else {
            ++m_batches.back().itemCount;
        }
    }
}

void DrawList::buildCulled(const DrawList& source, const std::array<Vec4, 6>& planes) {
    clear();
    m_itemPointers.reserve(source.m_itemPointers.size());
    for (const DrawItem* item : source.m_itemPointers) {
        if (intersectsFrustum(planes, item->worldBounds)) {
            m_itemPointers.push_back(item);
        }
    }
    m_filteredCount = source.m_filteredCount;
    m_culledCount = static_cast<uint32_t>(source.m_itemPointers.size() - m_itemPointers.size());
    buildBatches();
}

void DrawList::buildFromSource(const EcsDrawSource& source, const ViewState& viewState,
                               const DrawListDesc& desc) {
    clear();
    const auto sourceItems = source.items();
    std::vector<SortItem> sortItems;
    sortItems.reserve(sourceItems.size());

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

        const uint32_t sequence = static_cast<uint32_t>(sortItems.size());
        const float distance = itemDistance(cameraPosition, sourceItem.world, sourceItem.worldBounds);
        SortItem sortItem;
        sortItem.item = &sourceItem;
        sortItem.key = sourceItem.sortKey;
        sortItem.key.distance = distance;
        sortItem.key.quantizedDistance = quantizeDrawDistance(distance);
        sortItem.key.stateKey = effectiveDrawStateKey(sourceItem);
        sortItem.key.sequence = sequence;
        sortItems.push_back(sortItem);
    }

    std::stable_sort(sortItems.begin(), sortItems.end(), [&desc](const SortItem& lhs, const SortItem& rhs) {
        return drawSortKeyLess(lhs.key, rhs.key, desc.sortingCriteria);
    });

    m_itemPointers.reserve(sortItems.size());
    for (const SortItem& sortItem : sortItems) {
        m_itemPointers.push_back(sortItem.item);
    }
    buildBatches();
}

void DrawList::buildFromCommands(const EcsDrawSource& source, const ViewState& viewState,
                                 const DrawListDesc& desc) {
    clear();
    const auto sourceItems = source.items();
    const auto commands = source.commands();
    m_ownedItems.reserve(commands.size());
    m_itemPointers.reserve(commands.size());

    const Vec3 cameraPosition = viewState.cameraPosition();
    for (std::size_t commandIndex = 0; commandIndex < commands.size(); ++commandIndex) {
        const EcsDrawCommand& command = commands[commandIndex];
        if (command.itemIndex >= sourceItems.size() || command.instanceCount == 0) {
            ++m_filteredCount;
            continue;
        }
        const DrawItem& sourceItem = sourceItems[command.itemIndex];
        if (sourceItem.meshIndex == UINT32_MAX || sourceItem.indexCount == 0) {
            ++m_filteredCount;
            continue;
        }
        if ((sourceItem.passMask & desc.passTags) == 0 ||
            !desc.queueRange.contains(sourceItem.sortKey.renderQueue)) {
            ++m_filteredCount;
            continue;
        }

        DrawItem item = sourceItem;
        item.persistentInstances = true;
        item.compactedInstances = command.compactedInstances;
        item.forceSeparateBatch = true;
        item.commandIndex = static_cast<uint32_t>(commandIndex);
        item.firstInstance = command.firstInstance;
        item.instanceCount = command.instanceCount;
        item.distance = itemDistance(cameraPosition, item.world, item.worldBounds);
        item.sortKey.distance = item.distance;
        item.sortKey.quantizedDistance = quantizeDrawDistance(item.distance);
        item.sortKey.stateKey = effectiveDrawStateKey(item);
        item.sortKey.sequence = static_cast<uint32_t>(m_ownedItems.size());
        m_ownedItems.push_back(item);
    }

    for (const DrawItem& item : m_ownedItems) {
        m_itemPointers.push_back(&item);
    }
    std::stable_sort(m_itemPointers.begin(), m_itemPointers.end(),
                     [&desc](const DrawItem* lhs, const DrawItem* rhs) {
                         return drawSortKeyLess(lhs->sortKey, rhs->sortKey, desc.sortingCriteria);
                     });
    buildBatches();
}

void DrawList::build(const RenderScene& scene, const ViewState& viewState, const DrawListDesc& desc) {
    clear();
    m_ownedItems.reserve(scene.objects.size());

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
            const bool flipWinding = hasNegativeDeterminant(object.world);
            const uint64_t stateKey =
                makeDrawStateKey(subMesh.materialIndex, object.meshIndex, subMeshIndex, flipWinding);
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
            item.localBounds = subMesh.bounds;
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
            if (object.skin.valid()) {
                item.skin = &object.skin;
                item.forceSeparateBatch = true;
            }
            item.batchKey = stateKey;
            item.batchStateKey = stateKey;
            item.flipWinding = flipWinding;
            item.filterKey = filterKey;
            item.sortKey.sortingLayer = object.sortingLayer;
            item.sortKey.renderQueue = renderQueue;
            item.sortKey.rendererPriority = object.rendererPriority;
            item.sortKey.sortingOrder = object.sortingOrder;
            item.sortKey.distance = item.distance;
            item.sortKey.quantizedDistance = quantizeDrawDistance(item.distance);
            item.sortKey.stateKey = stateKey;
            item.sortKey.sequence = static_cast<uint32_t>(m_ownedItems.size());
            m_ownedItems.push_back(item);
        }
    }

    m_itemPointers.reserve(m_ownedItems.size());
    for (const DrawItem& item : m_ownedItems) {
        m_itemPointers.push_back(&item);
    }
    std::stable_sort(m_itemPointers.begin(), m_itemPointers.end(),
                     [&desc](const DrawItem* lhs, const DrawItem* rhs) {
                         return drawSortKeyLess(lhs->sortKey, rhs->sortKey, desc.sortingCriteria);
                     });
    buildBatches();
}

} // namespace hbg::render
