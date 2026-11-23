#include "ecs/systems/lod.h"

#include <algorithm>
#include <limits>

namespace hbg::ecs {
namespace {

float distanceAt(const MeshLODGroupComponent& group, std::uint32_t index) {
    const float distances[8] = {
        group.lodDistances0.x,
        group.lodDistances0.y,
        group.lodDistances0.z,
        group.lodDistances0.w,
        group.lodDistances1.x,
        group.lodDistances1.y,
        group.lodDistances1.z,
        group.lodDistances1.w,
    };
    return distances[index];
}

} // namespace

LODRange makeLODRange(const MeshLODGroupComponent& group, std::int32_t lodMask) {
    LODRange range{std::numeric_limits<float>::max(), 0.0f};

    for (std::uint32_t lod = 0; lod < 8; ++lod) {
        if ((static_cast<std::uint32_t>(lodMask) & (1u << lod)) == 0) {
            continue;
        }

        const float minDistance = lod == 0 ? 0.0f : distanceAt(group, lod - 1);
        const float maxDistance = distanceAt(group, lod);
        range.minDist = std::min(range.minDist, minDistance);
        range.maxDist = std::max(range.maxDist, maxDistance);
    }

    return range;
}

void updateLODRanges(entt::registry& registry) {
    auto view = registry.view<MeshLODComponent, LODRange>(
        entt::exclude<DontUpdateLODRangeTag, FrozenRenderSceneTag>);
    view.each([&registry](const entt::entity, const MeshLODComponent& lod, LODRange& range) {
        if (const MeshLODGroupComponent* group = registry.try_get<MeshLODGroupComponent>(lod.group)) {
            range = makeLODRange(*group, lod.lodMask);
        }
    });
}

void updateLODGroupWorldReferencePoints(entt::registry& registry) {
    auto view = registry.view<LocalToWorld, MeshLODGroupComponent>(
        entt::exclude<DontUpdateLODGroupWorldReferencePointTag, FrozenRenderSceneTag>);
    view.each([&registry](const entt::entity entity,
                          const LocalToWorld& localToWorld,
                          const MeshLODGroupComponent& group) {
        LODGroupWorldReferencePoint& reference =
            registry.get_or_emplace<LODGroupWorldReferencePoint>(entity);
        reference.value = transformPoint(localToWorld.value, group.localReferencePoint);
    });
}

} // namespace hbg::ecs
