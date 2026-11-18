#include "ecs_render/extraction.h"

#include "ecs/components.h"

#include <vector>

namespace hbg::ecs_render {
namespace {

std::uint32_t flagsFor(const entt::registry& registry, const entt::entity entity,
                       const ecs::RenderFilterSettings& filter) {
    std::uint32_t flags = static_cast<std::uint32_t>(RenderEntityFlag::None);

    if (registry.all_of<ecs::StaticTag>(entity)) {
        flags |= static_cast<std::uint32_t>(RenderEntityFlag::Static);
    }
    if (filter.isInMotionPass() || registry.all_of<ecs::MotionVectorsTag>(entity)) {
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

    if (const auto* range = registry.try_get<ecs::LODRange>(entity)) {
        renderWorld.lodRanges()[slot] = *range;
    } else {
        renderWorld.lodRanges()[slot] = ecs::LODRange{};
    }

    if (const auto* lod = registry.try_get<ecs::MeshLODComponent>(entity)) {
        renderWorld.lodMasks()[slot] = static_cast<std::uint16_t>(lod->lodMask);
    } else {
        renderWorld.lodMasks()[slot] = 0;
    }

    renderWorld.flags()[slot] = flagsFor(registry, entity, filter);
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
