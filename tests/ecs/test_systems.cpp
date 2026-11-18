#include "ecs/components.h"
#include "ecs/systems/bounds.h"
#include "ecs/systems/lod.h"
#include "ecs/systems/motion.h"
#include "ecs/world.h"

#include <doctest/doctest.h>

using namespace hbg;
using namespace hbg::ecs;

TEST_CASE("updateWorldRenderBounds transforms local bounds") {
    World world;
    const entt::entity entity = world.create();

    LocalToWorld localToWorld;
    localToWorld.value.values[12] = 10.0f;
    localToWorld.value.values[13] = 20.0f;
    localToWorld.value.values[14] = 30.0f;
    world.registry().emplace<LocalToWorld>(entity, localToWorld);

    RenderBounds bounds;
    bounds.value.min = Vec3(-1.0f, -2.0f, -3.0f);
    bounds.value.max = Vec3(1.0f, 2.0f, 3.0f);
    world.registry().emplace<RenderBounds>(entity, bounds);

    updateWorldRenderBounds(world.registry());

    const WorldRenderBounds& worldBounds = world.registry().get<WorldRenderBounds>(entity);
    CHECK(worldBounds.value.min.x == doctest::Approx(9.0f));
    CHECK(worldBounds.value.min.y == doctest::Approx(18.0f));
    CHECK(worldBounds.value.min.z == doctest::Approx(27.0f));
    CHECK(worldBounds.value.max.x == doctest::Approx(11.0f));
    CHECK(worldBounds.value.max.y == doctest::Approx(22.0f));
    CHECK(worldBounds.value.max.z == doctest::Approx(33.0f));
}

TEST_CASE("makeLODRange uses the requested LOD mask") {
    MeshLODGroupComponent group;
    group.lodDistances0 = Vec4(10.0f, 20.0f, 30.0f, 40.0f);
    group.lodDistances1 = Vec4(50.0f, 60.0f, 70.0f, 80.0f);

    const LODRange firstTwo = makeLODRange(group, 0x03);
    CHECK(firstTwo.minDist == doctest::Approx(0.0f));
    CHECK(firstTwo.maxDist == doctest::Approx(20.0f));

    const LODRange middle = makeLODRange(group, 0x04);
    CHECK(middle.minDist == doctest::Approx(20.0f));
    CHECK(middle.maxDist == doctest::Approx(30.0f));

    const LODRange all = makeLODRange(group, 0xff);
    CHECK(all.minDist == doctest::Approx(0.0f));
    CHECK(all.maxDist == doctest::Approx(80.0f));
}

TEST_CASE("updateLODRanges reads the group component") {
    World world;
    const entt::entity groupEntity = world.create();
    const entt::entity instance = world.create();

    MeshLODGroupComponent group;
    group.lodDistances0 = Vec4(10.0f, 20.0f, 30.0f, 40.0f);
    group.lodDistances1 = Vec4(50.0f, 60.0f, 70.0f, 80.0f);
    world.registry().emplace<MeshLODGroupComponent>(groupEntity, group);

    MeshLODComponent lod;
    lod.group = groupEntity;
    lod.lodMask = 0x02;
    world.registry().emplace<MeshLODComponent>(instance, lod);
    world.registry().emplace<LODRange>(instance);

    updateLODRanges(world.registry());

    const LODRange& range = world.registry().get<LODRange>(instance);
    CHECK(range.minDist == doctest::Approx(10.0f));
    CHECK(range.maxDist == doctest::Approx(20.0f));
}

TEST_CASE("updateLODGroupWorldReferencePoints transforms the local reference point") {
    World world;
    const entt::entity entity = world.create();

    LocalToWorld localToWorld;
    localToWorld.value.values[12] = 100.0f;
    localToWorld.value.values[13] = 200.0f;
    localToWorld.value.values[14] = 300.0f;
    world.registry().emplace<LocalToWorld>(entity, localToWorld);

    MeshLODGroupComponent group;
    group.localReferencePoint = Vec3(1.0f, 2.0f, 3.0f);
    world.registry().emplace<MeshLODGroupComponent>(entity, group);

    updateLODGroupWorldReferencePoints(world.registry());

    const LODGroupWorldReferencePoint& reference =
        world.registry().get<LODGroupWorldReferencePoint>(entity);
    CHECK(reference.value.x == doctest::Approx(101.0f));
    CHECK(reference.value.y == doctest::Approx(202.0f));
    CHECK(reference.value.z == doctest::Approx(303.0f));
}

TEST_CASE("Matrix previous initializes from zero and updates from current") {
    World world;
    const entt::entity entity = world.create();

    LocalToWorld localToWorld;
    localToWorld.value.values[12] = 5.0f;
    world.registry().emplace<LocalToWorld>(entity, localToWorld);

    BuiltinMaterialPropertyUnity_MatrixPreviousM previous;
    previous.value = Mat4{};
    world.registry().emplace<BuiltinMaterialPropertyUnity_MatrixPreviousM>(entity, previous);

    initializeMatrixPrevious(world.registry());
    CHECK(world.registry().get<BuiltinMaterialPropertyUnity_MatrixPreviousM>(entity).value.values[12] ==
          doctest::Approx(5.0f));

    world.registry().get<LocalToWorld>(entity).value.values[12] = 7.0f;
    updateMatrixPrevious(world.registry());
    CHECK(world.registry().get<BuiltinMaterialPropertyUnity_MatrixPreviousM>(entity).value.values[12] ==
          doctest::Approx(7.0f));
}
