#include "ecs/components.h"
#include "ecs/systems/bounds.h"
#include "ecs/world.h"
#include "ecs_render/extraction.h"
#include "ecs_render/render_world.h"

#include <doctest/doctest.h>

using namespace hbg;
using namespace hbg::ecs;
using namespace hbg::ecs_render;

TEST_CASE("extractAll copies render data into RenderWorld") {
    World world;
    RenderWorld renderWorld;

    const entt::entity entity = world.create();
    LocalToWorld localToWorld;
    localToWorld.value.values[12] = 4.0f;
    world.registry().emplace<LocalToWorld>(entity, localToWorld);

    RenderBounds bounds;
    bounds.value.min = Vec3(-1.0f, -1.0f, -1.0f);
    bounds.value.max = Vec3(1.0f, 1.0f, 1.0f);
    world.registry().emplace<RenderBounds>(entity, bounds);
    world.registry().emplace<MaterialMeshInfo>(entity, MaterialMeshInfo::fromArrayIndices(2, 1, 0));

    RenderFilterSettings filter;
    filter.motionMode = MotionVectorGenerationMode::Camera;
    world.registry().emplace<RenderFilterSettings>(entity, filter);
    world.registry().emplace<StaticTag>(entity);

    updateWorldRenderBounds(world.registry());
    extractAll(world.registry(), renderWorld);

    REQUIRE(renderWorld.liveCount() == 1);
    const std::uint32_t slot = renderWorld.find(entity);
    REQUIRE(slot != RenderWorld::kInvalidSlot);

    CHECK(renderWorld.localToWorld()[slot].values[12] == doctest::Approx(4.0f));
    CHECK(renderWorld.materialMeshInfo()[slot].materialArrayIndex() == 2);
    CHECK(renderWorld.materialMeshInfo()[slot].meshArrayIndex() == 1);
    CHECK(renderWorld.worldBounds()[slot].min.x == doctest::Approx(3.0f));
    CHECK(renderWorld.filterSettings()[slot].motionMode == MotionVectorGenerationMode::Camera);
    CHECK((renderWorld.flags()[slot] & static_cast<std::uint32_t>(RenderEntityFlag::Static)) != 0);
    CHECK((renderWorld.flags()[slot] & static_cast<std::uint32_t>(RenderEntityFlag::Motion)) == 0);
}

TEST_CASE("extractAll removes stale slots") {
    World world;
    RenderWorld renderWorld;

    const entt::entity first = world.create();
    const entt::entity second = world.create();
    for (const entt::entity entity : {first, second}) {
        world.registry().emplace<LocalToWorld>(entity);
        world.registry().emplace<MaterialMeshInfo>(entity, MaterialMeshInfo::fromArrayIndices(0, 0));
    }

    extractAll(world.registry(), renderWorld);
    CHECK(renderWorld.liveCount() == 2);

    world.destroy(second);
    extractAll(world.registry(), renderWorld);
    CHECK(renderWorld.liveCount() == 1);
    CHECK(renderWorld.find(second) == RenderWorld::kInvalidSlot);

    const entt::entity third = world.create();
    world.registry().emplace<LocalToWorld>(third);
    world.registry().emplace<MaterialMeshInfo>(third, MaterialMeshInfo::fromArrayIndices(1, 1));
    extractAll(world.registry(), renderWorld);

    CHECK(renderWorld.liveCount() == 2);
    CHECK(renderWorld.find(third) != RenderWorld::kInvalidSlot);
}
