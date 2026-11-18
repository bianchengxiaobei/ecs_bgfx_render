#include "ecs/world.h"

namespace hbg::ecs {

void World::clear() noexcept {
    m_registry.clear();
    m_size = 0;
}

} // namespace hbg::ecs
