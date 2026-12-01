#include "ecs_render/extraction.h"

#include "ecs/components.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace hbg::ecs_render {
namespace {

std::uint32_t flagsFor(const entt::registry& registry, const entt::entity entity,
                       const ecs::RenderFilterSettings& filter) {
    std::uint32_t flags = static_cast<std::uint32_t>(RenderEntityFlag::None);

    if (registry.all_of<ecs::StaticTag>(entity)) {
        flags |= static_cast<std::uint32_t>(RenderEntityFlag::Static);
    }
    const bool frozen = registry.all_of<ecs::FrozenRenderSceneTag>(entity);
    if (frozen) {
        flags |= static_cast<std::uint32_t>(RenderEntityFlag::Frozen);
    }
    if (!frozen &&
        (filter.isInMotionPass() || registry.all_of<ecs::MotionVectorsTag>(entity))) {
        flags |= static_cast<std::uint32_t>(RenderEntityFlag::Motion);
    }
    if (registry.all_of<ecs::DepthSortedTag>(entity)) {
        flags |= static_cast<std::uint32_t>(RenderEntityFlag::DepthSorted);
    }
    if (registry.all_of<ecs::DisableRendering>(entity)) {
        flags |= static_cast<std::uint32_t>(RenderEntityFlag::Disabled);
    }

    return flags;
}

void extractEntity(const entt::registry& registry, RenderWorld& renderWorld,
                   const entt::entity entity, const std::uint32_t slot) {
    const auto& localToWorld = registry.get<ecs::LocalToWorld>(entity);
    renderWorld.localToWorld()[slot] = localToWorld.value;
    renderWorld.materialMeshInfo()[slot] = registry.get<ecs::MaterialMeshInfo>(entity);

    if (const auto* previous =
            registry.try_get<ecs::BuiltinMaterialPropertyUnity_MatrixPreviousM>(entity)) {
        renderWorld.previousLocalToWorld()[slot] = previous->value;
    } else {
        renderWorld.previousLocalToWorld()[slot] = localToWorld.value;
    }

    if (const auto* bounds = registry.try_get<ecs::WorldRenderBounds>(entity)) {
        renderWorld.worldBounds()[slot] = bounds->value;
    } else if (const auto* localBounds = registry.try_get<ecs::RenderBounds>(entity)) {
        renderWorld.worldBounds()[slot] = transformBounds(localToWorld.value, localBounds->value);
    } else {
        renderWorld.worldBounds()[slot] = Bounds{};
    }

    ecs::RenderFilterSettings filter;
    if (const auto* settings = registry.try_get<ecs::RenderFilterSettings>(entity)) {
        filter = *settings;
    }
    renderWorld.filterSettings()[slot] = filter;

    const Vec3 instancePosition(localToWorld.value.values[12], localToWorld.value.values[13],
                                localToWorld.value.values[14]);
    const ecs::MeshLODComponent* lod = registry.try_get<ecs::MeshLODComponent>(entity);
    if (const auto* range = registry.try_get<ecs::LODRange>(entity)) {
        renderWorld.lodRanges()[slot] = *range;
    } else {
        renderWorld.lodRanges()[slot] = ecs::LODRange{};
    }

    Vec3 lodReferencePoint = instancePosition;
    if (const auto* reference = registry.try_get<ecs::LODWorldReferencePoint>(entity)) {
        lodReferencePoint = reference->value;
    } else if (lod != nullptr && registry.valid(lod->group)) {
        if (const auto* groupReference =
                registry.try_get<ecs::LODGroupWorldReferencePoint>(lod->group)) {
            lodReferencePoint = groupReference->value;
        }
    }
    renderWorld.lodWorldReferencePoints()[slot] = lodReferencePoint;

    if (const auto* range = registry.try_get<ecs::RootLODRange>(entity)) {
        renderWorld.rootLodRanges()[slot] = range->lod;
    } else {
        renderWorld.rootLodRanges()[slot] =
            ecs::LODRange{0.0f, 1048576.0f};
    }

    if (const auto* reference = registry.try_get<ecs::RootLODWorldReferencePoint>(entity)) {
        renderWorld.rootLodWorldReferencePoints()[slot] = reference->value;
    } else if (lod != nullptr && registry.valid(lod->parentGroup)) {
        if (const auto* groupReference =
                registry.try_get<ecs::LODGroupWorldReferencePoint>(lod->parentGroup)) {
            renderWorld.rootLodWorldReferencePoints()[slot] = groupReference->value;
        } else {
            renderWorld.rootLodWorldReferencePoints()[slot] = Vec3{};
        }
    } else {
        renderWorld.rootLodWorldReferencePoints()[slot] = Vec3{};
    }

    renderWorld.lodMasks()[slot] =
        lod != nullptr ? static_cast<std::uint16_t>(lod->lodMask) : 0;

    renderWorld.flags()[slot] = flagsFor(registry, entity, filter);
    if (const auto* skin = registry.try_get<ecs::SkinAssetHandle>(entity)) {
        renderWorld.skinHandles()[slot] = skin->value;
    } else {
        renderWorld.skinHandles()[slot] = UINT32_MAX;
    }
    if (const auto* weights = registry.try_get<ecs::BlendShapeWeights>(entity)) {
        renderWorld.blendShapeWeights()[slot] = *weights;
    } else {
        renderWorld.blendShapeWeights()[slot] = {};
    }
    if (const auto* lightmap = registry.try_get<ecs::BuiltinMaterialPropertyUnity_LightmapIndex>(
            entity)) {
        renderWorld.lightmapSets()[slot] = static_cast<std::uint32_t>(
            std::max(0.0f, std::floor(lightmap->value.y + 0.5f)));
    } else {
        renderWorld.lightmapSets()[slot] = 0;
    }
}

bool renderable(const entt::registry& registry, const entt::entity entity) {
    return registry.valid(entity) && registry.all_of<ecs::LocalToWorld, ecs::MaterialMeshInfo>(entity);
}

} // namespace

void extractAll(entt::registry& registry, RenderWorld& renderWorld, const bool removeStale) {
    auto view = registry.view<ecs::LocalToWorld, ecs::MaterialMeshInfo>();
    view.each([&renderWorld, &registry](const entt::entity entity,
                                        const ecs::LocalToWorld&,
                                        const ecs::MaterialMeshInfo&) {
        const std::uint32_t slot = renderWorld.add(entity);
        extractEntity(registry, renderWorld, entity, slot);
    });

    if (removeStale) {
        std::vector<entt::entity> stale;
        for (const entt::entity entity : renderWorld.entities()) {
            if (entity != entt::null &&
                (!registry.valid(entity) || !registry.all_of<ecs::MaterialMeshInfo>(entity))) {
                stale.push_back(entity);
            }
        }
        for (const entt::entity entity : stale) {
            renderWorld.remove(entity);
        }
    }
}

void extractDirty(entt::registry& registry, RenderWorld& renderWorld, DirtyTracker& dirty,
                  const bool removeStale) {
    for (const entt::entity entity : dirty.removed()) {
        const std::uint32_t slot = renderWorld.find(entity);
        if (slot != RenderWorld::kInvalidSlot) {
            renderWorld.remove(entity);
            dirty.clearSlot(slot);
        }
    }
    dirty.clearRemoved();

    for (const entt::entity entity : dirty.added()) {
        if (!renderable(registry, entity)) {
            continue;
        }
        const std::uint32_t slot = renderWorld.add(entity);
        extractEntity(registry, renderWorld, entity, slot);
        dirty.mark(slot, DirtyFlags::All);
    }
    dirty.clearAdded();

    for (const std::uint32_t slot : dirty.dirtySlots()) {
        if (!renderWorld.validSlot(slot)) {
            dirty.clearSlot(slot);
            continue;
        }

        const entt::entity entity = renderWorld.entity(slot);
        if (!renderable(registry, entity)) {
            renderWorld.remove(entity);
            dirty.clearSlot(slot);
            continue;
        }

        extractEntity(registry, renderWorld, entity, slot);
    }

    if (removeStale) {
        for (const entt::entity entity : renderWorld.entities()) {
            if (entity == entt::null || renderable(registry, entity)) {
                continue;
            }
            const std::uint32_t slot = renderWorld.find(entity);
            renderWorld.remove(entity);
            dirty.clearSlot(slot);
        }
    }

    dirty.compact();
}

} // namespace hbg::ecs_render
