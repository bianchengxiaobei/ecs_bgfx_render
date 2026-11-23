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
    CHECK(renderWorld.retiredBatchSlots().empty());

    const entt::entity c = world.create();
    CHECK(renderWorld.add(c) == slotA);
    CHECK(renderWorld.liveCount() == 2);

    renderWorld.clear();
    CHECK(renderWorld.empty());
    CHECK(renderWorld.slotCount() == 0);
    CHECK(renderWorld.retiredBatchSlots().empty());
}

TEST_CASE("RenderWorld stores and clears batch mappings") {
    ecs::World world;
    RenderWorld renderWorld;

    const entt::entity a = world.create();
    const entt::entity b = world.create();
    const std::uint32_t slotA = renderWorld.add(a);
    const std::uint32_t slotB = renderWorld.add(b);

    CHECK(renderWorld.batchId(slotA) == kInvalidBatch);
    CHECK(renderWorld.slotInBatch(slotA) == kInvalidBatchSlot);
    CHECK(!renderWorld.setBatch(slotA, kInvalidBatch, 0));
    CHECK(!renderWorld.setBatch(slotA, 3, kInvalidBatchSlot));
    REQUIRE(renderWorld.setBatch(slotA, 3, 7));
    REQUIRE(renderWorld.setBatch(slotB, 4, 2));
    CHECK(renderWorld.batchId(slotA) == 3);
    CHECK(renderWorld.slotInBatch(slotA) == 7);
    CHECK(renderWorld.slotToBatch()[slotB] == 4);
    CHECK(renderWorld.slotInBatch()[slotB] == 2);
    REQUIRE(renderWorld.slotsForBatch(3).size() == 1);
    CHECK(renderWorld.slotsForBatch(3)[0] == slotA);
    REQUIRE(renderWorld.slotsForBatch(4).size() == 1);
    CHECK(renderWorld.slotsForBatch(4)[0] == slotB);

    REQUIRE(renderWorld.setBatch(slotA, 4, 9));
    CHECK(renderWorld.slotsForBatch(3).empty());
    REQUIRE(renderWorld.slotsForBatch(4).size() == 2);

    renderWorld.clearBatch(slotA);
    CHECK(renderWorld.batchId(slotA) == kInvalidBatch);
    CHECK(renderWorld.slotInBatch(slotA) == kInvalidBatchSlot);
    CHECK(renderWorld.batchId(slotB) == 4);
    REQUIRE(renderWorld.slotsForBatch(4).size() == 1);
    CHECK(renderWorld.slotsForBatch(4)[0] == slotB);

    CHECK(renderWorld.remove(b));
    REQUIRE(renderWorld.retiredBatchSlots().size() == 1);
    CHECK(renderWorld.retiredBatchSlots()[0].batch == 4);
    CHECK(renderWorld.retiredBatchSlots()[0].slot == 2);
    CHECK(renderWorld.retiredBatchSlots()[0].renderSlot == slotB);
    CHECK(renderWorld.batchId(slotB) == kInvalidBatch);
    CHECK(renderWorld.slotsForBatch(4).empty());

    CHECK(renderWorld.add(b) == slotB);
    CHECK(renderWorld.batchId(slotB) == kInvalidBatch);
    renderWorld.clearRetiredBatchSlots();
    CHECK(renderWorld.retiredBatchSlots().empty());
}
