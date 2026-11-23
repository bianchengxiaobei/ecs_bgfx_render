#include "asset/mesh.h"
#include "ecs/components.h"
#include "ecs/world.h"
#include "ecs_render/batch_table.h"
#include "ecs_render/culling.h"
#include "ecs_render/culling_splits.h"
#include "ecs_render/draw_command.h"
#include "ecs_render/extraction.h"
#include "ecs_render/frustum_planes.h"
#include "ecs_render/lod.h"
#include "ecs_render/render_world.h"
#include "ecs_render/visibility.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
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
    const Mat4 worldMatrix = translation(x);
    world.registry().emplace<ecs::LocalToWorld>(entity, ecs::LocalToWorld{worldMatrix});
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
        if (!batchSlot.valid() ||
            !renderWorld.setBatch(slot, batchSlot.batch, batchSlot.slot)) {
            return kInvalidBatch;
        }
        table.updateBounds(batchSlot.batch, renderWorld.worldBounds()[slot]);
        assigned = batchSlot.batch;
    }
    return assigned;
}

CullingSplit splitFor(const Vec3& min, const Vec3& max, const std::uint8_t mask) {
    CullingSplit split;
    split.cullingPlanes = boxPlanes(min, max);
    split.mask = mask;
    return split;
}

} // namespace

TEST_CASE("frustum plane packets classify AABBs and honor padding") {
    const std::vector<Vec4> planes = boxPlanes(Vec3(-10.0f, -10.0f, -10.0f),
                                               Vec3(10.0f, 10.0f, 10.0f));
    const std::vector<PlanePacket4> packets = buildPlanePackets(planes);
    const Bounds partialBounds = boxBounds(Vec3(9.75f, 0.0f, 0.0f), 0.5f);
    CHECK(intersect2(packets, boxBounds(Vec3(0.0f, 0.0f, 0.0f))) ==
          IntersectResult::In);
    CHECK(intersect2(packets, boxBounds(Vec3(20.0f, 0.0f, 0.0f))) ==
          IntersectResult::Out);
    CHECK(intersect2(packets, partialBounds) == IntersectResult::Partial);
    CHECK(intersect2NoPartial(packets, partialBounds) == IntersectResult::In);

    Bounds invalid;
    CHECK(intersect2(packets, invalid) == IntersectResult::In);
}

TEST_CASE("LOD distance and grace follow Entities Graphics semantics") {
    const LODParams perspective = calculateLODParams(60.0f, 1.0f, false, 1.0f,
                                                     Vec3(0.0f, 0.0f, 0.0f));
    CHECK(perspective.distanceScale == doctest::Approx(1.1547005f));

    const ecs::LODRange rootRange{0.0f, 100.0f};
    const ecs::LODRange instanceRange{10.0f, 20.0f};
    CHECK(selectLODForInstance(perspective, Vec3(0.0f, 0.0f, 0.0f), rootRange,
                               Vec3(15.0f, 0.0f, 0.0f), instanceRange, false));
    CHECK_FALSE(selectLODForInstance(perspective, Vec3(0.0f, 0.0f, 0.0f), rootRange,
                                     Vec3(25.0f, 0.0f, 0.0f), instanceRange, false));

    const LODParams ortho = calculateLODParams(60.0f, 1.0f, true, 8.0f,
                                               Vec3(100.0f, 0.0f, 0.0f));
    CHECK(ortho.distanceScale == doctest::Approx(16.0f));
    CHECK(calculateLODDistance(ortho.distanceScale, true, ortho.cameraPos, Vec3(0.0f, 0.0f, 0.0f)) ==
          doctest::Approx(16.0f));

    const ecs::LODRange wideRootRange{-100.0f, 100.0f};
    const float grace = lodGraceDistance(
        perspective, Vec3(0.0f, 0.0f, 0.0f), wideRootRange, Vec3(15.0f, 0.0f, 0.0f),
        instanceRange, false);
    CHECK(grace == doctest::Approx(std::min(
        15.0f * perspective.distanceScale - 10.0f,
        20.0f - 15.0f * perspective.distanceScale)));

    const std::uint16_t fixed = Fixed16CamDistance::fromFloatCeil(1.234f);
    CHECK(fixed == 124);
    CHECK(Fixed16CamDistance::fromFloatFloor(1.239f) == 123);
    CHECK(Fixed16CamDistance::toFloat(fixed) == doctest::Approx(1.24f));
}

TEST_CASE("culling splits combine receiver planes and split masks") {
    CullingView view;
    view.isOrtho = true;
    view.splits.push_back(splitFor(Vec3(-10.0f, -10.0f, -10.0f),
                                   Vec3(0.0f, 10.0f, 10.0f), 1));
    view.splits.push_back(splitFor(Vec3(0.0f, -10.0f, -10.0f),
                                   Vec3(10.0f, 10.0f, 10.0f), 2));

    CullingSplits splits(view);
    REQUIRE(splits.splitCount() == 2);
    CHECK(splits.intersectBatch(0, boxBounds(Vec3(-5.0f, 0.0f, 0.0f))) ==
          IntersectResult::In);
    CHECK(splits.intersectBatch(0, boxBounds(Vec3(5.0f, 0.0f, 0.0f))) ==
          IntersectResult::Out);
    CHECK(splits.intersectInstance(1, boxBounds(Vec3(5.0f, 0.0f, 0.0f))) ==
          IntersectResult::In);

    const std::vector<Vec4> receiverPlanes = {
        Vec4(0.0f, 0.0f, -1.0f, 0.0f),
        Vec4(0.0f, 0.0f, 1.0f, -10.0f),
    };
    const std::vector<Vec4> backfacing =
        filterBackfacingReceiverPlanes(receiverPlanes, true, Vec3(0.0f, 0.0f, 1.0f),
                                       Vec3(0.0f, 0.0f, 0.0f));
    CHECK(backfacing.size() == 1);
    CHECK(backfacing.front().z == doctest::Approx(-1.0f));
}

TEST_CASE("CullingPipeline culls batches and instances into split masks") {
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
    const BatchId batch = assignBatch(renderWorld, table, key, 8);
    REQUIRE(batch != kInvalidBatch);

    CullingView view;
    view.splits.push_back(splitFor(Vec3(-10.0f, -10.0f, -10.0f),
                                   Vec3(0.0f, 10.0f, 10.0f), 1));
    view.splits.push_back(splitFor(Vec3(0.0f, -10.0f, -10.0f),
                                   Vec3(10.0f, 10.0f, 10.0f), 2));
    const CullingSplits splits(view);
    const LODParams params = calculateLODParams(60.0f, 1.0f, false, 1.0f,
                                                Vec3(0.0f, 0.0f, 10.0f));

    ViewVisibility visibility;
    CullingPipeline pipeline;
    CullingStats stats;
    pipeline.cull(renderWorld, table, splits, view, params, visibility, &stats);

    CHECK(visibility.visibleCount() == 3);
    CHECK(stats.instancesTested > 0);
    for (std::uint32_t slot = 0; slot < renderWorld.slotCount(); ++slot) {
        if (!renderWorld.validSlot(slot)) {
            continue;
        }
        const float x = renderWorld.localToWorld()[slot].values[12];
        const std::uint32_t instance = renderWorld.slotInBatch(slot);
        const std::uint8_t expected = x < 0.0f ? 1 : (x > 0.0f ? 2 : 3);
        CHECK(visibility.visible(batch, instance));
        CHECK(visibility.splitMasks(batch)[instance] == expected);
    }
}

TEST_CASE("single split culling uses a uniform split mask") {
    ecs::World world;
    makeEntity(world, -5.0f);
    makeEntity(world, 5.0f);

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    BatchTable table(BatchTableConfig{8, 2});
    BatchKey key;
    key.meshId = 0;
    key.materialId = 0;
    const BatchId batch = assignBatch(renderWorld, table, key, 8);
    REQUIRE(batch != kInvalidBatch);

    CullingView view;
    view.splits.push_back(splitFor(Vec3(-10.0f, -10.0f, -10.0f),
                                   Vec3(10.0f, 10.0f, 10.0f), 4));
    const CullingSplits splits(view);
    const LODParams params = calculateLODParams(60.0f, 1.0f, false, 1.0f,
                                                Vec3(0.0f, 0.0f, 10.0f));
    ViewVisibility visibility;
    CullingPipeline pipeline;
    pipeline.cull(renderWorld, table, splits, view, params, visibility);

    CHECK_FALSE(visibility.usesPerInstanceSplitMasks());
    CHECK(visibility.splitMasks(batch).empty());
    CHECK(visibility.batch(batch)->uniformSplitMask == 4);
    const DrawCommandOutput output = generateDrawCommands(visibility, table, renderWorld);
    REQUIRE_FALSE(output.drawCommands.empty());
    CHECK(output.drawCommands.front().settings.splitMask == 4);
}

TEST_CASE("CullingPipeline applies LOD ranges and reports grace state") {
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
        renderWorld.rootLodRanges()[slot] = ecs::LODRange{0.0f, 100.0f};
        renderWorld.rootLodWorldReferencePoints()[slot] = Vec3(0.0f, 0.0f, 0.0f);
    }

    CullingView view;
    view.splits.push_back(splitFor(Vec3(-100.0f, -100.0f, -100.0f),
                                   Vec3(100.0f, 100.0f, 100.0f), 1));
    const CullingSplits splits(view);
    const LODParams params = calculateLODParams(60.0f, 1.0f, false, 1.0f,
                                                Vec3(0.0f, 0.0f, 0.0f));

    ViewVisibility visibility;
    CullingPipeline pipeline;
    CullingStats stats;
    pipeline.cull(renderWorld, table, splits, view, params, visibility, &stats);

    CHECK(visibility.visibleCount() == 2);
    for (std::uint32_t slot = 0; slot < renderWorld.slotCount(); ++slot) {
        if (!renderWorld.validSlot(slot)) {
            continue;
        }
        const float x = renderWorld.localToWorld()[slot].values[12];
        CHECK(visibility.visible(batch, renderWorld.slotInBatch(slot)) == (x < 20.0f));
    }
    CHECK(stats.lodBatchesTested == 1);
    CHECK(stats.lodInstancesTested == 3);
}

TEST_CASE("draw command generation bins visibility and applies command limits") {
    ecs::World world;
    for (std::uint32_t index = 0; index < 5000; ++index) {
        makeEntity(world, static_cast<float>(index % 100) * 0.01f);
    }

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    BatchTable table(BatchTableConfig{6000, 2});
    BatchKey key;
    key.meshId = 0;
    key.materialId = 0;
    const BatchId batch = assignBatch(renderWorld, table, key, 6000);
    REQUIRE(batch != kInvalidBatch);

    CullingView view;
    view.splits.push_back(splitFor(Vec3(-100.0f, -100.0f, -100.0f),
                                   Vec3(100.0f, 100.0f, 100.0f), 1));
    const CullingSplits splits(view);
    const LODParams params = calculateLODParams(60.0f, 1.0f, false, 1.0f,
                                                Vec3(0.0f, 0.0f, 10.0f));
    ViewVisibility visibility;
    CullingPipeline pipeline;
    pipeline.cull(renderWorld, table, splits, view, params, visibility);

    const DrawCommandOutput output = generateDrawCommands(visibility, table, renderWorld);
    CHECK(output.visibleInstanceCount() == 5000);
    CHECK(output.bins.size() == 1);
    CHECK(output.drawCommands.size() == 2);
    CHECK(output.drawCommands[0].visibleCount == 4096);
    CHECK(output.drawCommands[1].visibleCount == 904);
    CHECK(output.drawRanges.size() == 1);
    CHECK(output.drawRanges[0].drawCommandsCount == 2);
}

TEST_CASE("draw command generation emits sorting positions for depth sorted entities") {
    ecs::World world;
    makeEntity(world, -1.0f);
    makeEntity(world, 1.0f);
    for (const entt::entity entity : world.registry().view<ecs::LocalToWorld>()) {
        world.registry().emplace<ecs::DepthSortedTag>(entity);
    }

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    BatchTable table(BatchTableConfig{4, 2});
    BatchKey key;
    key.meshId = 0;
    key.materialId = 0;
    const BatchId batch = assignBatch(renderWorld, table, key, 4);
    REQUIRE(batch != kInvalidBatch);

    CullingView view;
    view.splits.push_back(splitFor(Vec3(-10.0f, -10.0f, -10.0f),
                                   Vec3(10.0f, 10.0f, 10.0f), 1));
    const CullingSplits splits(view);
    const LODParams params = calculateLODParams(60.0f, 1.0f, false, 1.0f,
                                                Vec3(0.0f, 0.0f, 10.0f));
    ViewVisibility visibility;
    CullingPipeline pipeline;
    pipeline.cull(renderWorld, table, splits, view, params, visibility);

    const DrawCommandOutput output = generateDrawCommands(visibility, table, renderWorld);
    CHECK(output.visibleInstanceCount() == 2);
    CHECK(output.drawCommands.size() == 2);
    CHECK(output.sortingPositions.size() == 2);
    CHECK(output.drawCommands[0].settings.hasSortingPosition());
    CHECK(output.drawCommands[0].visibleCount == 1);
}
TEST_CASE("CullingPipeline parallel path matches sequential output") {
    ecs::World world;
    constexpr std::uint32_t kBatchCount = 256;
    for (std::uint32_t index = 0; index < kBatchCount; ++index) {
        makeEntity(world, static_cast<float>(index) - 128.0f);
    }

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    BatchTable table(BatchTableConfig{1, 2});
    for (std::uint32_t slot = 0; slot < renderWorld.slotCount(); ++slot) {
        if (!renderWorld.validSlot(slot)) {
            continue;
        }
        BatchKey key;
        key.meshId = 0;
        key.materialId = slot + 1;
        const BatchSlot batchSlot = table.acquire(key, 1);
        REQUIRE(batchSlot.valid());
        REQUIRE(renderWorld.setBatch(slot, batchSlot.batch, batchSlot.slot));
        table.updateBounds(batchSlot.batch, renderWorld.worldBounds()[slot]);
    }

    CullingView view;
    view.splits.push_back(splitFor(Vec3(-200.0f, -10.0f, -10.0f),
                                   Vec3(0.0f, 10.0f, 10.0f), 1));
    view.splits.push_back(splitFor(Vec3(0.0f, -10.0f, -10.0f),
                                   Vec3(200.0f, 10.0f, 10.0f), 2));
    const CullingSplits splits(view);
    const LODParams params = calculateLODParams(60.0f, 1.0f, false, 1.0f,
                                                Vec3(0.0f, 0.0f, 10.0f));

    CullingOptions sequentialOptions;
    sequentialOptions.workerCount = 1;
    CullingOptions parallelOptions;
    parallelOptions.workerCount = 4;

    ViewVisibility sequential;
    ViewVisibility parallel;
    CullingStats sequentialStats;
    CullingStats parallelStats;
    CullingPipeline sequentialPipeline(1);
    CullingPipeline parallelPipeline(4);
    sequentialPipeline.cull(renderWorld, table, splits, view, params, sequential,
                            &sequentialStats, sequentialOptions);
    parallelPipeline.cull(renderWorld, table, splits, view, params, parallel,
                          &parallelStats, parallelOptions);

    CHECK(sequential.visibleCount() == parallel.visibleCount());
    CHECK(sequentialStats.batches == parallelStats.batches);
    CHECK(sequentialStats.batchesBatchIn == parallelStats.batchesBatchIn);
    CHECK(sequentialStats.batchesPartial == parallelStats.batchesPartial);
    CHECK(sequentialStats.batchesOut == parallelStats.batchesOut);
    CHECK(sequentialStats.instancesTested == parallelStats.instancesTested);
    CHECK(sequentialStats.splitTests == parallelStats.splitTests);
    CHECK(sequentialStats.workers == 1);
    CHECK(parallelStats.workers == 4);

    for (BatchId batch = 0; batch < static_cast<BatchId>(table.batchCount()); ++batch) {
        const BatchVisibility* sequentialBatch = sequential.batch(batch);
        const BatchVisibility* parallelBatch = parallel.batch(batch);
        REQUIRE(sequentialBatch != nullptr);
        REQUIRE(parallelBatch != nullptr);
        CHECK(sequentialBatch->visibleCount == parallelBatch->visibleCount);
        CHECK(sequentialBatch->hasLOD == parallelBatch->hasLOD);
        CHECK(sequentialBatch->lodGraceDistance == parallelBatch->lodGraceDistance);
        const std::span<const std::uint64_t> sequentialWords = sequential.words(batch);
        const std::span<const std::uint64_t> parallelWords = parallel.words(batch);
        const std::span<const std::uint8_t> sequentialMasks = sequential.splitMasks(batch);
        const std::span<const std::uint8_t> parallelMasks = parallel.splitMasks(batch);
        CHECK(sequentialWords.size() == parallelWords.size());
        CHECK(sequentialMasks.size() == parallelMasks.size());
        CHECK(std::equal(sequentialWords.begin(), sequentialWords.end(), parallelWords.begin()));
        CHECK(std::equal(sequentialMasks.begin(), sequentialMasks.end(), parallelMasks.begin()));
    }
}
TEST_CASE("draw command generation sorts bins by settings") {
    ecs::World world;
    constexpr std::uint32_t kCount = 64;
    for (std::uint32_t index = 0; index < kCount; ++index) {
        makeEntity(world, static_cast<float>(index) * 0.01f);
    }

    RenderWorld renderWorld;
    extractAll(world.registry(), renderWorld);

    BatchTable table(BatchTableConfig{1, 2});
    BatchFilterSettings filterA;
    filterA.layer = 0;
    BatchFilterSettings filterB = filterA;
    filterB.layer = 1;
    const std::uint16_t filterIndexA = table.internFilter(filterA);
    const std::uint16_t filterIndexB = table.internFilter(filterB);

    std::uint32_t slotIndex = 0;
    for (std::uint32_t slot = 0; slot < renderWorld.slotCount(); ++slot) {
        if (!renderWorld.validSlot(slot)) {
            continue;
        }
        BatchKey key;
        key.materialId = 100u + slotIndex;
        key.meshId = 200u + (slotIndex % 3u);
        key.filterIndex = (slotIndex % 2u) == 0 ? filterIndexA : filterIndexB;
        const BatchSlot batchSlot = table.acquire(key, 1);
        REQUIRE(batchSlot.valid());
        REQUIRE(renderWorld.setBatch(slot, batchSlot.batch, batchSlot.slot));
        table.updateBounds(batchSlot.batch, renderWorld.worldBounds()[slot]);
        ++slotIndex;
    }

    CullingView view;
    view.cullingLayerMask = 0x3u;
    view.splits.push_back(splitFor(Vec3(-100.0f, -100.0f, -100.0f),
                                   Vec3(100.0f, 100.0f, 100.0f), 1));
    const CullingSplits splits(view);
    const LODParams params = calculateLODParams(60.0f, 1.0f, false, 1.0f,
                                                Vec3(0.0f, 0.0f, 10.0f));
    ViewVisibility visibility;
    CullingPipeline pipeline;
    pipeline.cull(renderWorld, table, splits, view, params, visibility);

    const DrawCommandOutput output = generateDrawCommands(visibility, table, renderWorld);
    CHECK(output.visibleInstanceCount() == kCount);
    CHECK(std::is_sorted(output.drawCommands.begin(), output.drawCommands.end(),
                         [](const DrawCommand& lhs, const DrawCommand& rhs) {
                             return lhs.settings < rhs.settings;
                         }));
    CHECK(output.drawRanges.size() == 2);
    CHECK(output.drawRanges[0].filterSettings.layer == 0);
    CHECK(output.drawRanges[1].filterSettings.layer == 1);
}

