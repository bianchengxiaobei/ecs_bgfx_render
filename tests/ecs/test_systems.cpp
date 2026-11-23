#include "ecs/components.h"
#include "ecs/systems/bounds.h"
#include "ecs/systems/frozen.h"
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

TEST_CASE("freezeStaticRenderScene marks static renderables and forces camera motion") {
    World world;
    const entt::entity staticEntity = world.create();
    const entt::entity dynamicEntity = world.create();
    const entt::entity staticWithoutMesh = world.create();

    for (const entt::entity entity : {staticEntity, dynamicEntity}) {
        world.registry().emplace<LocalToWorld>(entity);
        world.registry().emplace<MaterialMeshInfo>(entity,
                                                   MaterialMeshInfo::fromArrayIndices(0, 0));
        world.registry().emplace<RenderFilterSettings>(entity);
    }
    world.registry().emplace<LocalToWorld>(staticWithoutMesh);
    RenderBounds staticBounds;
    staticBounds.value.min = Vec3(-1.0f, -1.0f, -1.0f);
    staticBounds.value.max = Vec3(1.0f, 1.0f, 1.0f);
    world.registry().emplace<RenderBounds>(staticEntity, staticBounds);
    world.registry().emplace<StaticTag>(staticEntity);
    world.registry().emplace<StaticTag>(staticWithoutMesh);

    FrozenRenderSceneTag tag;
    tag.sceneGuid.low = 42;
    tag.sectionIndex = 3;
    tag.hasStreamedLOD = 1;

    CHECK(freezeStaticRenderScene(world.registry(), tag) == 1);
    CHECK(world.registry().all_of<FrozenRenderSceneTag>(staticEntity));
    CHECK(world.registry().all_of<WorldRenderBounds>(staticEntity));
    CHECK_FALSE(world.registry().all_of<FrozenRenderSceneTag>(dynamicEntity));
    CHECK_FALSE(world.registry().all_of<FrozenRenderSceneTag>(staticWithoutMesh));
    CHECK(world.registry().get<FrozenRenderSceneTag>(staticEntity).sceneGuid.low == 42);
    CHECK(world.registry().get<FrozenRenderSceneTag>(staticEntity).sectionIndex == 3);
    CHECK(world.registry().get<FrozenRenderSceneTag>(staticEntity).hasStreamedLOD == 1);
    CHECK(world.registry().get<RenderFilterSettings>(staticEntity).motionMode ==
          MotionVectorGenerationMode::Camera);
    CHECK(world.registry().get<RenderFilterSettings>(dynamicEntity).motionMode ==
          MotionVectorGenerationMode::Object);
    CHECK(freezeStaticRenderScene(world.registry(), tag) == 0);
}

TEST_CASE("frozen static entities skip bounds, LOD and motion updates") {
    World world;
    const entt::entity entity = world.create();

    LocalToWorld localToWorld;
    localToWorld.value.values[12] = 10.0f;
    world.registry().emplace<LocalToWorld>(entity, localToWorld);
    RenderBounds bounds;
    bounds.value.min = Vec3(-1.0f, -1.0f, -1.0f);
    bounds.value.max = Vec3(1.0f, 1.0f, 1.0f);
    world.registry().emplace<RenderBounds>(entity, bounds);
    world.registry().emplace<MaterialMeshInfo>(entity, MaterialMeshInfo::fromArrayIndices(0, 0));
    world.registry().emplace<StaticTag>(entity);
    updateWorldRenderBounds(world.registry());
    const WorldRenderBounds initialBounds = world.registry().get<WorldRenderBounds>(entity);

    MeshLODGroupComponent group;
    group.lodDistances0 = Vec4(10.0f, 20.0f, 30.0f, 40.0f);
    const entt::entity groupEntity = world.create();
    LocalToWorld groupWorld;
    world.registry().emplace<LocalToWorld>(groupEntity, groupWorld);
    world.registry().emplace<MeshLODGroupComponent>(groupEntity, group);
    world.registry().emplace<LODGroupWorldReferencePoint>(groupEntity, LODGroupWorldReferencePoint{});
    world.registry().emplace<StaticTag>(groupEntity);

    MeshLODComponent lod;
    lod.group = groupEntity;
    lod.lodMask = 0x02;
    world.registry().emplace<MeshLODComponent>(entity, lod);
    world.registry().emplace<LODRange>(entity);
    updateLODRanges(world.registry());
    updateLODGroupWorldReferencePoints(world.registry());
    const LODRange initialLOD = world.registry().get<LODRange>(entity);
    const LODGroupWorldReferencePoint initialReference =
        world.registry().get<LODGroupWorldReferencePoint>(groupEntity);

    FrozenRenderSceneTag tag;
    world.registry().emplace<FrozenRenderSceneTag>(entity, tag);
    world.registry().emplace<FrozenRenderSceneTag>(groupEntity, tag);

    world.registry().get<LocalToWorld>(entity).value.values[12] = 20.0f;
    updateWorldRenderBounds(world.registry());
    const WorldRenderBounds afterMove = world.registry().get<WorldRenderBounds>(entity);
    CHECK(afterMove.value.min.x == doctest::Approx(initialBounds.value.min.x));
    CHECK(afterMove.value.max.x == doctest::Approx(initialBounds.value.max.x));

    world.registry().get<MeshLODGroupComponent>(groupEntity).lodDistances0 =
        Vec4(100.0f, 200.0f, 300.0f, 400.0f);
    updateLODRanges(world.registry());
    CHECK(world.registry().get<LODRange>(entity).minDist == doctest::Approx(initialLOD.minDist));
    CHECK(world.registry().get<LODRange>(entity).maxDist == doctest::Approx(initialLOD.maxDist));

    world.registry().get<LocalToWorld>(groupEntity).value.values[12] = 50.0f;
    updateLODGroupWorldReferencePoints(world.registry());
    CHECK(world.registry().get<LODGroupWorldReferencePoint>(groupEntity).value.x ==
          doctest::Approx(initialReference.value.x));

    BuiltinMaterialPropertyUnity_MatrixPreviousM previous;
    previous.value.values[12] = 1.0f;
    world.registry().emplace<BuiltinMaterialPropertyUnity_MatrixPreviousM>(entity, previous);
    updateMatrixPrevious(world.registry());
    CHECK(world.registry().get<BuiltinMaterialPropertyUnity_MatrixPreviousM>(entity)
              .value.values[12] == doctest::Approx(1.0f));
}

TEST_CASE("freezeStaticLODObjects removes LOD data from static entities") {
    World world;
    const entt::entity staticEntity = world.create();
    const entt::entity dynamicEntity = world.create();

    for (const entt::entity entity : {staticEntity, dynamicEntity}) {
        world.registry().emplace<MeshLODComponent>(entity);
        world.registry().emplace<MeshLODGroupComponent>(entity);
        world.registry().emplace<LODGroupWorldReferencePoint>(entity);
    }
    world.registry().emplace<StaticTag>(staticEntity);

    CHECK(freezeStaticLODObjects(world.registry()) == 1);
    CHECK_FALSE(world.registry().all_of<MeshLODComponent, MeshLODGroupComponent,
                                       LODGroupWorldReferencePoint>(staticEntity));
    CHECK(world.registry().all_of<MeshLODComponent, MeshLODGroupComponent,
                                  LODGroupWorldReferencePoint>(dynamicEntity));
}
