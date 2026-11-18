#pragma once

#include "ecs_render/render_world.h"

#include <entt/entt.hpp>

namespace hbg::ecs_render {

void extractAll(entt::registry& registry, RenderWorld& renderWorld, bool removeStale = true);

} // namespace hbg::ecs_render
