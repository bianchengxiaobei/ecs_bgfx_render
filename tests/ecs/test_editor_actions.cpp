#include "ecs/components.h"
#include "ecs/systems/editor_actions.h"
#include "ecs/world.h"

#include <doctest/doctest.h>

#include <limits>
#include <string>

TEST_CASE("editor actions update transform and world bounds") {
    hbg::ecs::World world;
    const entt::entity entity = world.create();
    hbg::ecs::LocalToWorld transform;
    hbg::ecs::RenderBounds bounds;
    bounds.value.min = hbg::Vec3(-1.0f, -1.0f, -1.0f);
    bounds.value.max = hbg::Vec3(1.0f, 1.0f, 1.0f);
    world.registry().emplace<hbg::ecs::LocalToWorld>(entity, transform);
    world.registry().emplace<hbg::ecs::RenderBounds>(entity, bounds);
    world.registry().emplace<hbg::ecs::MaterialMeshInfo>(entity);
    world.registry().emplace<hbg::ecs::RenderFilterSettings>(entity);

    std::string error;
    INFO(error);
    REQUIRE(hbg::ecs::setEntityTranslation(world, entity, hbg::Vec3(2.0f, 3.0f, 4.0f),
                                           &error));
    const hbg::ecs::LocalToWorld& updated =
        world.registry().get<hbg::ecs::LocalToWorld>(entity);
    CHECK(updated.value.values[12] == doctest::Approx(2.0f));
    CHECK(updated.value.values[13] == doctest::Approx(3.0f));
    CHECK(updated.value.values[14] == doctest::Approx(4.0f));
    const hbg::ecs::WorldRenderBounds& worldBounds =
        world.registry().get<hbg::ecs::WorldRenderBounds>(entity);
    CHECK(worldBounds.value.min.x == doctest::Approx(1.0f));
    CHECK(worldBounds.value.min.y == doctest::Approx(2.0f));
    CHECK(worldBounds.value.max.z == doctest::Approx(5.0f));

    CHECK_FALSE(hbg::ecs::setEntityTranslation(
        world, entity,
        hbg::Vec3(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f), &error));
    CHECK(error.find("finite") != std::string::npos);
    CHECK(world.registry().get<hbg::ecs::LocalToWorld>(entity).value.values[12] ==
          doctest::Approx(2.0f));
}

TEST_CASE("editor actions validate and update render filter and rendering tag") {
    hbg::ecs::World world;
    const entt::entity entity = world.create();
    world.registry().emplace<hbg::ecs::LocalToWorld>(entity);
    world.registry().emplace<hbg::ecs::MaterialMeshInfo>(entity);
    hbg::ecs::RenderFilterSettings filter;
    filter.layer = 2;
    world.registry().emplace<hbg::ecs::RenderFilterSettings>(entity, filter);

    std::string error;
    filter.layer = 7;
    filter.motionMode = hbg::ecs::MotionVectorGenerationMode::ForceNoMotion;
    filter.shadowCastingMode = hbg::ecs::ShadowCastingMode::TwoSided;
    filter.receiveShadows = false;
    REQUIRE(hbg::ecs::setEntityFilter(world, entity, filter, &error));
    const hbg::ecs::RenderFilterSettings& updated =
        world.registry().get<hbg::ecs::RenderFilterSettings>(entity);
    CHECK(updated.layer == 7);
    CHECK(updated.motionMode == hbg::ecs::MotionVectorGenerationMode::ForceNoMotion);
    CHECK(updated.shadowCastingMode == hbg::ecs::ShadowCastingMode::TwoSided);
    CHECK_FALSE(updated.receiveShadows);

    hbg::ecs::RenderFilterSettings invalid = filter;
    invalid.layer = 256;
    CHECK_FALSE(hbg::ecs::setEntityFilter(world, entity, invalid, &error));
    CHECK(error.find("layer") != std::string::npos);
    CHECK(world.registry().get<hbg::ecs::RenderFilterSettings>(entity).layer == 7);

    CHECK_FALSE(world.registry().all_of<hbg::ecs::DisableRendering>(entity));
    REQUIRE(hbg::ecs::setEntityRenderingEnabled(world, entity, false, &error));
    CHECK(world.registry().all_of<hbg::ecs::DisableRendering>(entity));
    REQUIRE(hbg::ecs::setEntityRenderingEnabled(world, entity, true, &error));
    CHECK_FALSE(world.registry().all_of<hbg::ecs::DisableRendering>(entity));
}
