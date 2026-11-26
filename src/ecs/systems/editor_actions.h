#pragma once

#include "core/math.h"
#include "ecs/components.h"
#include "ecs/world.h"

#include <string>

namespace hbg::ecs {

bool setEntityTranslation(World& world, entt::entity entity, Vec3 position,
                          std::string* error = nullptr);
bool setEntityFilter(World& world, entt::entity entity,
                     const RenderFilterSettings& settings,
                     std::string* error = nullptr);
bool setEntityRenderingEnabled(World& world, entt::entity entity, bool enabled,
                               std::string* error = nullptr);

} // namespace hbg::ecs
