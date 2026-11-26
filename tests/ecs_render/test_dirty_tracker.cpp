#include "ecs/components.h"
#include "ecs_render/dirty_tracker.h"
#include "ecs_render/extraction.h"
#include "ecs_render/render_world.h"

#include <doctest/doctest.h>

#include <entt/entt.hpp>

using namespace hbg;
using namespace hbg::ecs_render;

namespace {

Mat4 translationX(const float x) {
    Mat4 matrix = Mat4::identity();
    matrix.values[12] = x;
    return matrix;
}

entt::entity makeRenderable(entt::registry& registry, const float x) {
    const entt::entity entity = registry.create();
    ecs::LocalToWorld localToWorld;
    localToWorld.value = translationX(x);
    registry.emplace<ecs::LocalToWorld>(entity, localToWorld);
    registry.emplace<ecs::MaterialMeshInfo>(entity);
    return entity;
}

} // namespace

TEST_CASE("DirtyTracker coalesces ranges for each dirty kind") {
    DirtyTracker tracker;
    tracker.mark(5, DirtyFlags::Transform);
    tracker.mark(6, DirtyFlags::Transform);
    tracker.mark(8, DirtyFlags::Transform);
    tracker.mark(8, DirtyFlags::Bounds);
    tracker.mark(9, DirtyFlags::Property);

    CHECK(tracker.dirtySlots().size() == 4);
    CHECK(tracker.flags(5) == DirtyFlags::Transform);
    CHECK(tracker.flags(8) == (DirtyFlags::Transform | DirtyFlags::Bounds));

    const auto transform = tracker.ranges(DirtyFlags::Transform);
    REQUIRE(transform.size() == 2);
    CHECK(transform[0] == DirtyRange{5, 2});
    CHECK(transform[1] == DirtyRange{8, 1});

    const auto bounds = tracker.ranges(DirtyFlags::Bounds);
    REQUIRE(bounds.size() == 1);
    CHECK(bounds[0] == DirtyRange{8, 1});

    const auto property = tracker.ranges(DirtyFlags::Property);
    REQUIRE(property.size() == 1);
    CHECK(property[0] == DirtyRange{9, 1});

    const DirtyTrackerStats stats = tracker.stats();
    CHECK(stats.dirtySlots == 4);
    CHECK(stats.transformRanges == 2);
    CHECK(stats.boundsRanges == 1);
    CHECK(stats.propertyRanges == 1);

    tracker.endFrame();
    CHECK(tracker.stats().frame == 1);
}

TEST_CASE("DirtyTracker consumes one kind without clearing the others") {
    DirtyTracker tracker;
    tracker.mark(1, DirtyFlags::Transform | DirtyFlags::Property);
    tracker.mark(2, DirtyFlags::Transform);
    tracker.mark(3, DirtyFlags::Bounds);

    tracker.consume(DirtyFlags::Transform);
    CHECK(tracker.flags(1) == DirtyFlags::Property);
    CHECK(tracker.flags(2) == DirtyFlags::None);
    CHECK(tracker.flags(3) == DirtyFlags::Bounds);
    CHECK(tracker.dirtySlots().size() == 2);
    CHECK(!tracker.any(DirtyFlags::Transform));
    CHECK(tracker.any(DirtyFlags::Property));

    tracker.clearSlot(3);
    tracker.mark(3, DirtyFlags::Property);
    CHECK(tracker.dirtySlots().size() == 2);
    CHECK(tracker.flags(3) == DirtyFlags::Property);

    tracker.consume(DirtyFlags::All);
    CHECK(tracker.empty());
    CHECK(!tracker.any(DirtyFlags::All));
    CHECK(tracker.stats().dirtySlots == 0);
}

TEST_CASE("DirtyTracker queues structural additions and removals") {
    DirtyTracker tracker;
    const entt::entity added = static_cast<entt::entity>(42);
    const entt::entity removed = static_cast<entt::entity>(43);

    tracker.markAdded(added);
    tracker.markAdded(added);
    tracker.markRemoved(removed);

    CHECK(tracker.added().size() == 1);
    CHECK(tracker.removed().size() == 1);
    CHECK(tracker.any(DirtyFlags::Structural));
    CHECK(!tracker.any(DirtyFlags::Property));
    CHECK(tracker.stats().addedEntities == 1);
    CHECK(tracker.stats().removedEntities == 1);

    tracker.clearAdded();
    CHECK(tracker.any(DirtyFlags::Structural));
    tracker.clearRemoved();
    CHECK(!tracker.any(DirtyFlags::Structural));
}

TEST_CASE("DirtyObserver marks HDRP material property changes") {
    entt::registry registry;
    RenderWorld renderWorld;
    DirtyTracker tracker;
    DirtyObserver observer(registry, renderWorld, tracker);

    const entt::entity entity = makeRenderable(registry, 1.0f);
    extractDirty(registry, renderWorld, tracker, true);
    const std::uint32_t slot = renderWorld.find(entity);
    REQUIRE(slot != RenderWorld::kInvalidSlot);
    tracker.consume(DirtyFlags::All);

    registry.emplace<ecs::HDRPMaterialPropertyBaseColor>(entity);
    CHECK(hasFlag(tracker.flags(slot), DirtyFlags::Property));
    CHECK(hasFlag(tracker.flags(slot), DirtyFlags::Structural));

    tracker.consume(DirtyFlags::All);
    registry.get<ecs::HDRPMaterialPropertyBaseColor>(entity).value.x = 0.5f;
    registry.patch<ecs::HDRPMaterialPropertyBaseColor>(entity);
    CHECK(tracker.flags(slot) == DirtyFlags::Property);

    tracker.consume(DirtyFlags::All);
    registry.remove<ecs::HDRPMaterialPropertyBaseColor>(entity);
    CHECK(hasFlag(tracker.flags(slot), DirtyFlags::Property));
    CHECK(hasFlag(tracker.flags(slot), DirtyFlags::Structural));
}

TEST_CASE("DirtyObserver marks lightmap index edits") {
    entt::registry registry;
    RenderWorld renderWorld;
    DirtyTracker tracker;
    DirtyObserver observer(registry, renderWorld, tracker);

    const entt::entity entity = makeRenderable(registry, 1.0f);
    extractDirty(registry, renderWorld, tracker, true);
    const std::uint32_t slot = renderWorld.find(entity);
    REQUIRE(slot != RenderWorld::kInvalidSlot);
    tracker.consume(DirtyFlags::All);

    registry.emplace<ecs::BuiltinMaterialPropertyUnity_LightmapIndex>(entity);
    CHECK(hasFlag(tracker.flags(slot), DirtyFlags::Property));

    tracker.consume(DirtyFlags::All);
    registry.get<ecs::BuiltinMaterialPropertyUnity_LightmapIndex>(entity).value.x = 1.0f;
    registry.patch<ecs::BuiltinMaterialPropertyUnity_LightmapIndex>(entity);
    CHECK(tracker.flags(slot) == DirtyFlags::Property);
}

TEST_CASE("DirtyObserver marks filter edits and rendering enable changes") {
    entt::registry registry;
    RenderWorld renderWorld;
    DirtyTracker tracker;
    DirtyObserver observer(registry, renderWorld, tracker);

    const entt::entity entity = makeRenderable(registry, 1.0f);
    extractDirty(registry, renderWorld, tracker, true);
    const std::uint32_t slot = renderWorld.find(entity);
    REQUIRE(slot != RenderWorld::kInvalidSlot);
    tracker.consume(DirtyFlags::All);

    registry.emplace<ecs::DisableRendering>(entity);
    CHECK(hasFlag(tracker.flags(slot), DirtyFlags::Property));
    CHECK(hasFlag(tracker.flags(slot), DirtyFlags::Structural));

    tracker.consume(DirtyFlags::All);
    registry.remove<ecs::DisableRendering>(entity);
    CHECK(hasFlag(tracker.flags(slot), DirtyFlags::Property));
    CHECK(hasFlag(tracker.flags(slot), DirtyFlags::Structural));

    tracker.consume(DirtyFlags::All);
    registry.emplace<ecs::RenderFilterSettings>(entity);
    CHECK(hasFlag(tracker.flags(slot), DirtyFlags::Property));
    CHECK(hasFlag(tracker.flags(slot), DirtyFlags::Structural));

    tracker.consume(DirtyFlags::All);
    registry.get<ecs::RenderFilterSettings>(entity).layer = 3;
    registry.patch<ecs::RenderFilterSettings>(entity);
    CHECK(hasFlag(tracker.flags(slot), DirtyFlags::Property));
    CHECK(hasFlag(tracker.flags(slot), DirtyFlags::Structural));
}

TEST_CASE("DirtyTracker maps entities to slots and falls back to additions") {
    RenderWorld renderWorld;
    DirtyTracker tracker;
    const entt::entity entity = static_cast<entt::entity>(7);
    const entt::entity pending = static_cast<entt::entity>(8);
    const std::uint32_t slot = renderWorld.add(entity);

    tracker.markEntity(entity, renderWorld, DirtyFlags::Transform);
    tracker.markEntity(pending, renderWorld, DirtyFlags::Property);

    CHECK(tracker.flags(slot) == DirtyFlags::Transform);
    CHECK(tracker.added().size() == 1);
    CHECK(tracker.added()[0] == pending);
}

TEST_CASE("DirtyObserver feeds updates and extraction applies them incrementally") {
    entt::registry registry;
    RenderWorld renderWorld;
    DirtyTracker tracker;
    DirtyObserver observer(registry, renderWorld, tracker);

    const entt::entity first = makeRenderable(registry, 1.0f);
    const entt::entity second = makeRenderable(registry, 2.0f);

    REQUIRE(tracker.added().size() == 2);
    extractDirty(registry, renderWorld, tracker, true);
    REQUIRE(renderWorld.liveCount() == 2);

    const std::uint32_t firstSlot = renderWorld.find(first);
    const std::uint32_t secondSlot = renderWorld.find(second);
    REQUIRE(firstSlot != RenderWorld::kInvalidSlot);
    REQUIRE(secondSlot != RenderWorld::kInvalidSlot);
    CHECK(renderWorld.localToWorld()[firstSlot].values[12] == doctest::Approx(1.0f));
    CHECK(renderWorld.localToWorld()[secondSlot].values[12] == doctest::Approx(2.0f));
    CHECK(tracker.flags(firstSlot) == DirtyFlags::All);

    tracker.consume(DirtyFlags::All);
    CHECK(tracker.empty());

    registry.get<ecs::LocalToWorld>(second).value = translationX(20.0f);
    registry.patch<ecs::LocalToWorld>(second);

    CHECK(tracker.flags(secondSlot) ==
          (DirtyFlags::Transform | DirtyFlags::Bounds | DirtyFlags::Property));
    CHECK(tracker.flags(firstSlot) == DirtyFlags::None);

    extractDirty(registry, renderWorld, tracker);
    CHECK(renderWorld.localToWorld()[firstSlot].values[12] == doctest::Approx(1.0f));
    CHECK(renderWorld.localToWorld()[secondSlot].values[12] == doctest::Approx(20.0f));

    registry.remove<ecs::MaterialMeshInfo>(second);
    CHECK(tracker.removed().size() == 1);
    extractDirty(registry, renderWorld, tracker);

    CHECK(renderWorld.find(second) == RenderWorld::kInvalidSlot);
    CHECK(renderWorld.liveCount() == 1);
    CHECK(tracker.empty());
}
