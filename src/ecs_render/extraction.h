#pragma once

#include "ecs_render/dirty_tracker.h"
#include "ecs_render/render_world.h"

#include <entt/entt.hpp>

namespace hbg::ecs_render {

void extractAll(entt::registry& registry, RenderWorld& renderWorld, bool removeStale = true);
void extractDirty(entt::registry& registry, RenderWorld& renderWorld, DirtyTracker& dirty,
                  bool removeStale = false);

} // namespace hbg::ecs_render
