#include "ecs/systems/bounds.h"

#include "core/bounds.h"
#include "ecs/components.h"

namespace hbg::ecs {

void updateWorldRenderBounds(entt::registry& registry) {
    auto view = registry.view<LocalToWorld, RenderBounds>(
        entt::exclude<DontUpdateWorldRenderBoundsTag, FrozenRenderSceneTag>);
    view.each([&registry](const entt::entity entity, const LocalToWorld& localToWorld, const RenderBounds& bounds) {
        WorldRenderBounds& worldBounds = registry.get_or_emplace<WorldRenderBounds>(entity);
        worldBounds.value = transformBounds(localToWorld.value, bounds.value);
    });
}

} // namespace hbg::ecs
