#pragma once

#include "ecs/components.h"

#include <cstddef>

#include <entt/entt.hpp>

namespace hbg::ecs {

std::size_t freezeStaticRenderScene(entt::registry& registry,
                                    const FrozenRenderSceneTag& tag = {});
std::size_t freezeStaticLODObjects(entt::registry& registry);

} // namespace hbg::ecs
