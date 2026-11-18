#pragma once

#include <cstddef>

#include <entt/entt.hpp>

namespace hbg::ecs {

class World {
public:
    World() = default;
    World(const World&) = delete;
    World& operator=(const World&) = delete;
    World(World&&) = default;
    World& operator=(World&&) = default;
    ~World() = default;

    entt::registry& registry() noexcept { return m_registry; }
    const entt::registry& registry() const noexcept { return m_registry; }

    entt::entity create() {
        ++m_size;
        return m_registry.create();
    }

    void destroy(entt::entity entity) {
        if (m_registry.valid(entity)) {
            m_registry.destroy(entity);
            --m_size;
        }
    }

    void clear() noexcept;

    std::size_t size() const noexcept { return m_size; }
    bool empty() const noexcept { return m_size == 0; }

private:
    entt::registry m_registry;
    std::size_t m_size = 0;
};

} // namespace hbg::ecs
