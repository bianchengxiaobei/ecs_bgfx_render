#include "ecs/components.h"
#include "ecs/world.h"
#include "ecs_render/batch_table.h"
#include "ecs_render/culling_views.h"
#include "ecs_render/extraction.h"
#include "ecs_render/lod.h"
#include "ecs_render/render_world.h"

#include <doctest/doctest.h>

#include <array>
#include <vector>

using namespace hbg;
using namespace hbg::ecs_render;

namespace {

Bounds boxBounds(const Vec3& center, const float extent = 0.5f) {
    Bounds bounds;
    bounds.min = Vec3(center.x - extent, center.y - extent, center.z - extent);
    bounds.max = Vec3(center.x + extent, center.y + extent, center.z + extent);
    return bounds;
}

std::vector<Vec4> boxPlanes(const Vec3& min, const Vec3& max) {
    return {
        Vec4(1.0f, 0.0f, 0.0f, -min.x),
        Vec4(-1.0f, 0.0f, 0.0f, max.x),
        Vec4(0.0f, 1.0f, 0.0f, -min.y),
        Vec4(0.0f, -1.0f, 0.0f, max.y),
        Vec4(0.0f, 0.0f, 1.0f, -min.z),
        Vec4(0.0f, 0.0f, -1.0f, max.z),
    };
}

Mat4 translation(const float x, const float z = 0.0f) {
    Mat4 result = Mat4::identity();
    result.values[12] = x;
    result.values[14] = z;
    return result;
}

entt::entity makeEntity(ecs::World& world, const float x) {
    const entt::entity entity = world.create();
    world.registry().emplace<ecs::LocalToWorld>(entity, ecs::LocalToWorld{translation(x)});
    world.registry().emplace<ecs::WorldRenderBounds>(
        entity, ecs::WorldRenderBounds{boxBounds(Vec3(x, 0.0f, 0.0f))});
    world.registry().emplace<ecs::MaterialMeshInfo>(
        entity, ecs::MaterialMeshInfo::fromArrayIndices(0, 0));
    return entity;
}

BatchId assignBatch(RenderWorld& renderWorld, BatchTable& table, const BatchKey& key,
                    const std::uint32_t maxEntities) {
    BatchId assigned = kInvalidBatch;
    for (std::uint32_t slot = 0; slot < renderWorld.slotCount(); ++slot) {
        if (!renderWorld.validSlot(slot)) {
            continue;
        }
        const BatchSlot batchSlot = table.acquire(key, maxEntities);
        if (!batchSlot.valid() || !renderWorld.setBatch(slot, batchSlot.batch, batchSlot.slot)) {
            return kInvalidBatch;
        }
        table.updateBounds(batchSlot.batch, renderWorld.worldBounds()[slot]);
        assigned = batchSlot.batch;
    }
    return assigned;
}

CullingView planeView(const CullingViewType type, const Vec3& min, const Vec3& max,
                      const std::uint8_t mask = 1) {
    const std::vector<Vec4> planes = boxPlanes(min, max);
    return makeCullingViewFromPlanes(type, planes, Vec3(0.0f, 0.0f, 10.0f), false,
                                     0xffffffffu, mask);
}

}

TEST_CASE("culling view extracts planes from a view-projection matrix") {
    const std::array<Vec4, 6> planes =
        extractFrustumPlanesFromViewProj(Mat4::identity(), false);
    CullingView view = makeCullingView(CullingViewType::Camera, Mat4::identity(), true, false,
                                       Vec3(0.0f, 0.0f, 0.0f));
    const CullingSplits splits(view);
    CHECK(view.type == CullingViewType::Camera);
    CHECK(view.isOrtho);
    CHECK(planes[4].z == doctest::Approx(1.0f));
    CHECK(splits.intersectBatch(0, boxBounds(Vec3(0.0f, 0.0f, 0.0f))) ==
          IntersectResult::In);
    CHECK(splits.intersectBatch(0, boxBounds(Vec3(0.0f, 0.0f, 4.0f))) ==
          IntersectResult::Out);

    const Mat4 viewMatrix = lookAtRH(Vec3(0.0f, 0.0f, 5.0f), Vec3(0.0f, 0.0f, 0.0f),
                                    Vec3(0.0f, 1.0f, 0.0f));
    const Mat4 projection = perspectiveRH(60.0f, 1.0f, 0.1f, 100.0f, false);
    const CullingView perspectiveView =
        makeCullingView(CullingViewType::Camera, projection * viewMatrix, false, false,
                        Vec3(0.0f, 0.0f, 5.0f));
    const CullingSplits perspectiveSplits(perspectiveView);
    CHECK(perspectiveSplits.intersectBatch(0, boxBounds(Vec3(0.0f, 0.0f, 0.0f))) ==
          IntersectResult::In);
    CHECK(perspectiveSplits.intersectBatch(0, boxBounds(Vec3(0.0f, 0.0f, 10.0f))) ==
          IntersectResult::Out);
}

TEST_CASE("culling view copies request planes and view metadata") {
    CullingView view = planeView(CullingViewType::Probe, Vec3(-10.0f, -10.0f, -10.0f),
                                 Vec3(10.0f, 10.0f, 10.0f), 4);
    REQUIRE(view.splits.size() == 1);
    CHECK(view.type == CullingViewType::Probe);
    CHECK(view.cameraPosition.x == doctest::Approx(0.0f));
    CHECK(view.cameraPosition.z == doctest::Approx(10.0f));
    CHECK(view.splits.front().cullingPlanes.size() == 6);
    CHECK(view.splits.front().mask == 4);
}

TEST_CASE("receiver sphere culling rejects casters outside a cascade sphere") {
    CullingView view = planeView(CullingViewType::Light, Vec3(-100.0f, -100.0f, -100.0f),
                                 Vec3(100.0f, 100.0f, 100.0f), 1);
    CullingSplit& split = view.splits.front();
    split.sphereCenter = Vec3(0.0f, 0.0f, 0.0f);
    split.sphereRadius = 10.0f;
    split.shadowCascadeBlendCullingFactor = 0.6f;

    const CullingSplits splits(view);
    REQUIRE(splits.hasReceiverSpheres());
    CHECK(splits.receiverSphereMask(boxBounds(Vec3(0.0f, 0.0f, 0.0f))) == 1);
    CHECK(splits.receiverSphereMask(boxBounds(Vec3(100.0f, 0.0f, 0.0f))) == 0);
    CHECK(splits.receiverSphereMask(boxBounds(Vec3(0.0f, 0.0f, 100.0f))) == 0);
}

TEST_CASE("cascade blend factor stops sphere testing after a containing split") {
    CullingView view;
    view.type = CullingViewType::Light;
    view.lightForward = Vec3(0.0f, 0.0f, 1.0f);

    const std::vector<Vec4> planes =
        boxPlanes(Vec3(-100.0f, -100.0f, -100.0f), Vec3(100.0f, 100.0f, 2.0f));
    for (std::uint32_t index = 0; index < 2; ++index) {
        CullingSplit split;
        split.cullingPlanes = planes;
        split.sphereCenter = Vec3(0.0f, 0.0f, 0.0f);
        split.sphereRadius = index == 0 ? 5.0f : 10.0f;
        split.shadowCascadeBlendCullingFactor = 0.6f;
        split.mask = static_cast<std::uint8_t>(1u << index);
        view.splits.push_back(std::move(split));
    }

    const CullingSplits splits(view);
    REQUIRE(splits.hasReceiverSpheres());
    CHECK(splits.receiverSphereMask(boxBounds(Vec3(0.0f, 0.0f, 0.0f), 0.1f)) == 1);
}

TEST_CASE("receiver sphere culling filters light-view instances") {
    ecs::World world;
    makeEntity(world, 0.0f);
    makeEntity(world, 20.0f);

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    BatchTable table(BatchTableConfig{8, 2});
    BatchKey key;
    key.meshId = 0;
    key.materialId = 0;
    REQUIRE(assignBatch(renderWorld, table, key, 8) != kInvalidBatch);

    CullingView view = planeView(CullingViewType::Light, Vec3(-100.0f, -100.0f, -100.0f),
                                 Vec3(100.0f, 100.0f, 100.0f), 1);
    CullingSplit& split = view.splits.front();
    split.sphereCenter = Vec3(0.0f, 0.0f, 0.0f);
    split.sphereRadius = 5.0f;

    const CullingSplits splits(view);
    REQUIRE(splits.hasReceiverSpheres());
    const LODParams params =
        calculateLODParams(60.0f, 1.0f, false, 1.0f, Vec3(0.0f, 0.0f, 10.0f));
    CullingPipeline pipeline;
    ViewVisibility visibility;
    CullingStats stats;
    pipeline.cull(renderWorld, table, splits, view, params, visibility, &stats);
    CHECK(visibility.visibleCount() == 1);
    CHECK(stats.instancesTested == 2);
}

TEST_CASE("multi-view culling reuses LOD state across views") {
    ecs::World world;
    makeEntity(world, 5.0f);
    makeEntity(world, 15.0f);
    makeEntity(world, 25.0f);

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    BatchTable table(BatchTableConfig{8, 2});
    BatchKey key;
    key.meshId = 0;
    key.materialId = 0;
    const BatchId batch = assignBatch(renderWorld, table, key, 8);
    REQUIRE(batch != kInvalidBatch);

    for (std::uint32_t slot = 0; slot < renderWorld.slotCount(); ++slot) {
        if (!renderWorld.validSlot(slot)) {
            continue;
        }
        const float x = renderWorld.localToWorld()[slot].values[12];
        renderWorld.lodMasks()[slot] = 1;
        renderWorld.lodWorldReferencePoints()[slot] = Vec3(x, 0.0f, 0.0f);
        renderWorld.lodRanges()[slot] =
            x < 10.0f ? ecs::LODRange{0.0f, 10.0f}
                      : (x < 20.0f ? ecs::LODRange{10.0f, 20.0f}
                                   : ecs::LODRange{20.0f, 25.0f});
        renderWorld.rootLodRanges()[slot] = ecs::LODRange{-10.0f, 100.0f};
        renderWorld.rootLodWorldReferencePoints()[slot] = Vec3(0.0f, 0.0f, 0.0f);
    }

    std::vector<CullingView> views;
    views.push_back(planeView(CullingViewType::Camera, Vec3(-100.0f, -100.0f, -100.0f),
                              Vec3(100.0f, 100.0f, 100.0f), 1));
    views.push_back(planeView(CullingViewType::Light, Vec3(0.0f, -100.0f, -100.0f),
                              Vec3(100.0f, 100.0f, 100.0f), 2));
    views.push_back(planeView(CullingViewType::Probe, Vec3(-100.0f, -100.0f, -100.0f),
                              Vec3(10.0f, 100.0f, 100.0f), 4));

    const LODParams params =
        calculateLODParams(60.0f, 1.0f, false, 1.0f, Vec3(0.0f, 0.0f, 0.0f));
    MultiViewCullingResult result;
    cullViews(renderWorld, table, views, params, result);

    REQUIRE(result.visibility.size() == 3);
    REQUIRE(result.stats.size() == 3);
    CHECK(result.summary.views == 3);
    CHECK(result.summary.cameraViews == 1);
    CHECK(result.summary.lightViews == 1);
    CHECK(result.summary.probeViews == 1);
    CHECK(result.visibility[0].visibleCount() == 2);
    CHECK(result.visibility[1].visibleCount() == 2);
    CHECK(result.visibility[2].visibleCount() == 1);
    CHECK(result.summary.lodRecomputedBatches == 1);
    CHECK(result.summary.lodReusedBatches == 2);
    CHECK(result.summary.uniformSplitViews == 3);
    CHECK(result.summary.perInstanceSplitViews == 0);
}

TEST_CASE("multi-view culling can share one batch table across many views") {
    ecs::World world;
    makeEntity(world, -5.0f);
    makeEntity(world, 0.0f);
    makeEntity(world, 5.0f);

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    BatchTable table(BatchTableConfig{8, 2});
    BatchKey key;
    key.meshId = 0;
    key.materialId = 0;
    REQUIRE(assignBatch(renderWorld, table, key, 8) != kInvalidBatch);

    std::vector<CullingView> views;
    views.push_back(planeView(CullingViewType::Camera, Vec3(-10.0f, -10.0f, -10.0f),
                              Vec3(10.0f, 10.0f, 10.0f), 1));
    for (std::uint32_t face = 0; face < 4; ++face) {
        views.push_back(planeView(CullingViewType::Light, Vec3(-10.0f, -10.0f, -10.0f),
                                  Vec3(10.0f, 10.0f, 10.0f),
                                  static_cast<std::uint8_t>(1u << (face + 1u))));
    }
    views.push_back(planeView(CullingViewType::Probe, Vec3(0.0f, -10.0f, -10.0f),
                              Vec3(10.0f, 10.0f, 10.0f), 0x20));

    const LODParams params =
        calculateLODParams(60.0f, 1.0f, false, 1.0f, Vec3(0.0f, 0.0f, 10.0f));
    MultiViewCullingResult result;
    cullViews(renderWorld, table, views, params, result);

    REQUIRE(result.visibility.size() == 6);
    REQUIRE(result.stats.size() == 6);
    CHECK(result.summary.views == 6);
    CHECK(result.summary.cameraViews == 1);
    CHECK(result.summary.lightViews == 4);
    CHECK(result.summary.probeViews == 1);
    CHECK(result.summary.visibleInstances == 17);
    CHECK(result.summary.uniformSplitViews == 6);
    CHECK(result.summary.perInstanceSplitViews == 0);
    for (std::size_t index = 0; index < result.stats.size(); ++index) {
        CHECK(result.stats[index].batches == 1);
        CHECK(result.visibility[index].visibleCount() == (index == 5 ? 2 : 3));
    }
}
