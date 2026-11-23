#pragma once

#include "ecs_render/batch_table.h"
#include "ecs_render/culling.h"
#include "ecs_render/instance_store.h"
#include "ecs_render/upload.h"

#include <cstdint>
#include <string>

namespace hbg::ecs_debug {

struct PerThreadStats {
    std::uint64_t chunksTotal = 0;
    std::uint64_t chunksAnyLod = 0;
    std::uint64_t chunksInstancesProcessed = 0;
    std::uint64_t chunksFullyIn = 0;
    std::uint64_t instanceTests = 0;
    std::uint64_t lodTotal = 0;
    std::uint64_t lodNoRequirements = 0;
    std::uint64_t lodChanged = 0;
    std::uint64_t lodChunksTested = 0;
    std::uint64_t renderedEntityCount = 0;
    std::uint64_t drawCommandCount = 0;
    std::uint64_t drawRangeCount = 0;
};

struct RenderStats {
    PerThreadStats totals;
    std::uint32_t batchCount = 0;
    std::uint64_t bytesGpuMemoryUsed = 0;
    std::uint64_t bytesGpuUploadedCurrent = 0;
    std::uint64_t bytesGpuUploadedMax = 0;
    std::uint64_t uploadRangeCount = 0;
    float cameraMoveDistance = 0.0f;
    std::uint32_t viewCount = 0;
    std::uint64_t visibleInstances = 0;
    std::uint64_t culledInstances = 0;
    std::uint64_t occludedInstances = 0;
    double extractionMs = 0.0;
    double cullingMs = 0.0;
    double sortMs = 0.0;
    double uploadMs = 0.0;
    double drawSubmitMs = 0.0;
};

struct StatsInput {
    ecs_render::CullingStats culling;
    ecs_render::BatchTableStats batches;
    ecs_render::InstanceStoreStats store;
    ecs_render::UploadStats upload;
    std::uint64_t renderedInstanceCount = 0;
    std::uint64_t drawCommandCount = 0;
    std::uint64_t drawRangeCount = 0;
    std::uint64_t visibleInstances = 0;
    std::uint64_t culledInstances = 0;
    std::uint64_t occludedInstances = 0;
    std::uint32_t viewCount = 0;
    float cameraMoveDistance = 0.0f;
    double extractionMs = 0.0;
    double cullingMs = 0.0;
    double sortMs = 0.0;
    double uploadMs = 0.0;
    double drawSubmitMs = 0.0;
};

RenderStats computeRenderStats(const StatsInput& input);
std::string formatRenderStats(const RenderStats& stats);
std::string formatRenderStatsCsv(const RenderStats& stats);

} // namespace hbg::ecs_debug
