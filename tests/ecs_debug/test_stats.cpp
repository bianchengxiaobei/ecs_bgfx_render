#include "ecs_debug/stats.h"

#include <doctest/doctest.h>

using namespace hbg;
using namespace hbg::ecs_debug;

TEST_CASE("Entities Graphics stats aggregate culling, rendering and upload data") {
    StatsInput input;
    input.culling.batches = 5;
    input.culling.batchesBatchIn = 2;
    input.culling.batchesPartial = 2;
    input.culling.instancesTested = 17;
    input.culling.lodBatchesTested = 4;
    input.culling.cullMs = 1.25;
    input.batches.activeBatches = 3;
    input.store.usedBytes = 1000;
    input.store.shadowBytes = 200;
    input.upload.inFlightBytes = 300;
    input.upload.uploadedBytes = 400;
    input.upload.uploadedRanges = 6;
    input.upload.maxFrameBytes = 500;
    input.renderedInstanceCount = 80;
    input.drawCommandCount = 7;
    input.drawRangeCount = 3;
    input.visibleInstances = 70;
    input.culledInstances = 10;
    input.occludedInstances = 2;
    input.cameraMoveDistance = 0.5f;

    const RenderStats stats = computeRenderStats(input);
    CHECK(stats.totals.chunksTotal == 5);
    CHECK(stats.totals.chunksAnyLod == 4);
    CHECK(stats.totals.chunksInstancesProcessed == 2);
    CHECK(stats.totals.chunksFullyIn == 2);
    CHECK(stats.totals.instanceTests == 17);
    CHECK(stats.totals.lodTotal == 4);
    CHECK(stats.totals.lodChunksTested == 4);
    CHECK(stats.totals.renderedEntityCount == 80);
    CHECK(stats.totals.drawCommandCount == 7);
    CHECK(stats.totals.drawRangeCount == 3);
    CHECK(stats.batchCount == 3);
    CHECK(stats.bytesGpuMemoryUsed == 1500);
    CHECK(stats.bytesGpuUploadedCurrent == 400);
    CHECK(stats.bytesGpuUploadedMax == 500);
    CHECK(stats.uploadRangeCount == 6);
    CHECK(stats.visibleInstances == 70);
    CHECK(stats.culledInstances == 10);
    CHECK(stats.occludedInstances == 2);
    CHECK(stats.cullingMs == doctest::Approx(1.25));

    const std::string text = formatRenderStats(stats);
    CHECK(text.find("Batches: 3") != std::string::npos);
    CHECK(text.find("Rendered: 80") != std::string::npos);
    CHECK(text.find("commands=7 ranges=3") != std::string::npos);

    const std::string csv = formatRenderStatsCsv(stats);
    CHECK(csv.find("chunks_total=5") != std::string::npos);
    CHECK(csv.find("rendered_instances=80") != std::string::npos);
    CHECK(csv.find("gpu_memory_used=1500") != std::string::npos);
}

TEST_CASE("Entities Graphics stats fall back to active batches without culling data") {
    StatsInput input;
    input.batches.activeBatches = 6;
    input.renderedInstanceCount = 12;

    const RenderStats stats = computeRenderStats(input);
    CHECK(stats.totals.chunksTotal == 6);
    CHECK(stats.totals.chunksAnyLod == 0);
    CHECK(stats.totals.renderedEntityCount == 12);
    CHECK(stats.batchCount == 6);
    CHECK(stats.bytesGpuMemoryUsed == 0);
}
