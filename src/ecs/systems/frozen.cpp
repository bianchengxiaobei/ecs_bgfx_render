#include "ecs/systems/frozen.h"

#include <vector>

namespace hbg::ecs {

std::size_t freezeStaticRenderScene(entt::registry& registry,
                                    const FrozenRenderSceneTag& tag) {
    std::vector<entt::entity> entities;
    auto view = registry.view<LocalToWorld, MaterialMeshInfo, StaticTag>();
    view.each([&entities](const entt::entity entity, const LocalToWorld&,
                          const MaterialMeshInfo&) { entities.push_back(entity); });

    std::size_t added = 0;
    for (const entt::entity entity : entities) {
        if (!registry.all_of<FrozenRenderSceneTag>(entity)) {
            registry.emplace<FrozenRenderSceneTag>(entity, tag);
            ++added;
        }

        if (!registry.all_of<WorldRenderBounds>(entity)) {
            const LocalToWorld& localToWorld = registry.get<LocalToWorld>(entity);
            if (const auto* bounds = registry.try_get<RenderBounds>(entity)) {
                registry.emplace<WorldRenderBounds>(
                    entity, WorldRenderBounds{transformBounds(localToWorld.value, bounds->value)});
            }
        }

        RenderFilterSettings* filter = registry.try_get<RenderFilterSettings>(entity);
        if (filter == nullptr) {
            RenderFilterSettings settings;
            settings.motionMode = MotionVectorGenerationMode::Camera;
            registry.emplace<RenderFilterSettings>(entity, settings);
        } else if (filter->motionMode != MotionVectorGenerationMode::Camera) {
            filter->motionMode = MotionVectorGenerationMode::Camera;
            registry.patch<RenderFilterSettings>(entity);
        }
    }
    return added;
}

std::size_t freezeStaticLODObjects(entt::registry& registry) {
    std::vector<entt::entity> entities;
    for (const entt::entity entity : registry.view<StaticTag>()) {
        if (registry.all_of<MeshLODComponent>(entity) ||
            registry.all_of<MeshLODGroupComponent>(entity) ||
            registry.all_of<LODGroupWorldReferencePoint>(entity)) {
            entities.push_back(entity);
        }
    }

    for (const entt::entity entity : entities) {
        registry.remove<MeshLODComponent, MeshLODGroupComponent,
                        LODGroupWorldReferencePoint>(entity);
    }
    return entities.size();
}

} // namespace hbg::ecs
