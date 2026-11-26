#include "ecs/systems/editor_actions.h"

#include "core/bounds.h"

#include <cmath>
#include <utility>

namespace hbg::ecs {
namespace {

bool setError(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

bool finite(const Vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

} // namespace

bool setEntityTranslation(World& world, const entt::entity entity, const Vec3 position,
                          std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    entt::registry& registry = world.registry();
    if (!registry.valid(entity)) {
        return setError(error, "editor action targets an invalid entity");
    }
    if (!finite(position)) {
        return setError(error, "entity position contains a non-finite value");
    }
    LocalToWorld* transform = registry.try_get<LocalToWorld>(entity);
    if (transform == nullptr) {
        return setError(error, "entity has no LocalToWorld");
    }

    transform->value.values[12] = position.x;
    transform->value.values[13] = position.y;
    transform->value.values[14] = position.z;
    registry.patch<LocalToWorld>(entity);

    const RenderBounds* localBounds = registry.try_get<RenderBounds>(entity);
    if (localBounds != nullptr) {
        WorldRenderBounds& worldBounds =
            registry.get_or_emplace<WorldRenderBounds>(entity);
        worldBounds.value = transformBounds(transform->value, localBounds->value);
        registry.patch<WorldRenderBounds>(entity);
    }
    return true;
}

bool setEntityFilter(World& world, const entt::entity entity,
                     const RenderFilterSettings& settings, std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    entt::registry& registry = world.registry();
    if (!registry.valid(entity)) {
        return setError(error, "editor action targets an invalid entity");
    }
    RenderFilterSettings* filter = registry.try_get<RenderFilterSettings>(entity);
    if (filter == nullptr) {
        return setError(error, "entity has no RenderFilterSettings");
    }
    if (settings.layer < 0 || settings.layer > 255) {
        return setError(error, "RenderFilterSettings.layer must be in [0, 255]");
    }
    const auto motion = static_cast<std::int32_t>(settings.motionMode);
    if (motion < 0 || motion > 2) {
        return setError(error, "RenderFilterSettings.motionMode is invalid");
    }
    const auto shadow = static_cast<std::int32_t>(settings.shadowCastingMode);
    if (shadow < 0 || shadow > 3) {
        return setError(error, "RenderFilterSettings.shadowCastingMode is invalid");
    }
    *filter = settings;
    registry.patch<RenderFilterSettings>(entity);
    return true;
}

bool setEntityRenderingEnabled(World& world, const entt::entity entity,
                               const bool enabled, std::string* error) {
    if (error != nullptr) {
        error->clear();
    }
    entt::registry& registry = world.registry();
    if (!registry.valid(entity)) {
        return setError(error, "editor action targets an invalid entity");
    }
    const bool disabled = registry.all_of<DisableRendering>(entity);
    if (enabled == !disabled) {
        return true;
    }
    if (enabled) {
        registry.remove<DisableRendering>(entity);
    } else {
        registry.emplace<DisableRendering>(entity);
    }
    return true;
}

} // namespace hbg::ecs
