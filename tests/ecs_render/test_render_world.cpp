#include "ecs/world.h"
#include "ecs_render/render_world.h"

#include <doctest/doctest.h>

using namespace hbg;
using namespace hbg::ecs_render;

TEST_CASE("RenderWorld reserves capacity and tracks entities") {
    ecs::World world;
    RenderWorld renderWorld;

    renderWorld.reserve(1000000);
    CHECK(renderWorld.slotCount() == 0);
    CHECK(renderWorld.empty());

    const entt::entity a = world.create();
    const entt::entity b = world.create();
    const std::uint32_t slotA = renderWorld.add(a);
    const std::uint32_t slotB = renderWorld.add(b);

    CHECK(slotA == 0);
    CHECK(slotB == 1);
    CHECK(renderWorld.liveCount() == 2);
    CHECK(renderWorld.entities()[0] == a);
    CHECK(renderWorld.entities()[1] == b);
    CHECK(renderWorld.find(a) == slotA);
    CHECK(renderWorld.find(b) == slotB);

    CHECK(renderWorld.remove(a));
    CHECK(renderWorld.find(a) == RenderWorld::kInvalidSlot);
    CHECK(renderWorld.liveCount() == 1);

    const entt::entity c = world.create();
    CHECK(renderWorld.add(c) == slotA);
    CHECK(renderWorld.liveCount() == 2);

    renderWorld.clear();
    CHECK(renderWorld.empty());
    CHECK(renderWorld.slotCount() == 0);
}
