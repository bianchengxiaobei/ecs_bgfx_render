#include "ecs/components.h"
#include "ecs/world.h"

#include <doctest/doctest.h>

#include <type_traits>

using namespace hbg;
using namespace hbg::ecs;

static_assert(std::is_trivially_copyable_v<LocalToWorld>);
static_assert(std::is_trivially_copyable_v<RenderBounds>);
static_assert(std::is_trivially_copyable_v<MaterialMeshInfo>);
static_assert(std::is_trivially_copyable_v<RenderFilterSettings>);
static_assert(std::is_trivially_copyable_v<MeshLODGroupComponent>);
static_assert(std::is_trivially_copyable_v<MeshLODComponent>);
static_assert(std::is_trivially_copyable_v<FrozenRenderSceneTag>);
static_assert(sizeof(LocalToWorld) == sizeof(float) * 16);
static_assert(sizeof(MaterialMeshInfo) == 12);
static_assert(sizeof(RenderFilterSettings) <= 32);

TEST_CASE("MaterialMeshInfo converts array and static indices") {
    constexpr MaterialMeshInfo info = MaterialMeshInfo::fromArrayIndices(3, 2, 1);
    CHECK(info.material == -4);
    CHECK(info.mesh == -3);
    CHECK(info.submesh == 1);
    CHECK(info.materialArrayIndex() == 3);
    CHECK(info.meshArrayIndex() == 2);

    CHECK(MaterialMeshInfo::arrayIndexToStaticIndex(0) == -1);
    CHECK(MaterialMeshInfo::staticIndexToArrayIndex(-1) == 0);
    CHECK(MaterialMeshInfo::arrayIndexToStaticIndex(-2) == -2);
}

TEST_CASE("RenderFilterSettings defaults match Entities Graphics") {
    const RenderFilterSettings settings{};
    CHECK(settings.layer == 0);
    CHECK(settings.renderingLayerMask == 0xffffffffu);
    CHECK(settings.motionMode == MotionVectorGenerationMode::Object);
    CHECK(settings.shadowCastingMode == ShadowCastingMode::On);
    CHECK(settings.receiveShadows);
    CHECK_FALSE(settings.staticShadowCaster);
    CHECK(settings.isInMotionPass());
}

TEST_CASE("Components can be attached to an entity") {
    World world;
    const entt::entity entity = world.create();

    LocalToWorld localToWorld;
    localToWorld.value.values[12] = 1.0f;
    localToWorld.value.values[13] = 2.0f;
    localToWorld.value.values[14] = 3.0f;
    world.registry().emplace<LocalToWorld>(entity, localToWorld);

    RenderBounds bounds;
    bounds.value.min = Vec3(-1.0f, -1.0f, -1.0f);
    bounds.value.max = Vec3(1.0f, 1.0f, 1.0f);
    world.registry().emplace<RenderBounds>(entity, bounds);

    world.registry().emplace<RenderFilterSettings>(entity);
    world.registry().emplace<MaterialMeshInfo>(entity, MaterialMeshInfo::fromArrayIndices(0, 0));
    world.registry().emplace<MeshLODComponent>(entity);

    CHECK(world.registry().all_of<LocalToWorld, RenderBounds, RenderFilterSettings,
                                 MaterialMeshInfo, MeshLODComponent>(entity));
    CHECK(world.registry().get<LocalToWorld>(entity).value.values[12] == doctest::Approx(1.0f));
    CHECK(world.registry().get<MaterialMeshInfo>(entity).materialArrayIndex() == 0);
}
