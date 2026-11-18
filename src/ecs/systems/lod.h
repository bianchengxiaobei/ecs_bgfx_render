#pragma once

#include "ecs/components.h"

#include <cstdint>

#include <entt/entt.hpp>

namespace hbg::ecs {

LODRange makeLODRange(const MeshLODGroupComponent& group, std::int32_t lodMask);
void updateLODRanges(entt::registry& registry);
void updateLODGroupWorldReferencePoints(entt::registry& registry);

} // namespace hbg::ecs
