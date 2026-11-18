#include "ecs/world.h"

#include <doctest/doctest.h>

using namespace hbg::ecs;

TEST_CASE("World creates and destroys entities") {
    World world;

    CHECK(world.empty());
    CHECK(world.size() == 0);

    const entt::entity entity = world.create();
    CHECK(world.registry().valid(entity));
    CHECK(world.size() == 1);

    world.destroy(entity);
    CHECK_FALSE(world.registry().valid(entity));
    CHECK(world.size() == 0);
}

TEST_CASE("World clears all entities") {
    World world;
    for (int i = 0; i < 32; ++i) {
        world.create();
    }

    CHECK(world.size() == 32);
    world.clear();
    CHECK(world.empty());
}

TEST_CASE("World creates 100k entities") {
    World world;
    for (int i = 0; i < 100000; ++i) {
        world.create();
    }

    CHECK(world.size() == 100000);
}
