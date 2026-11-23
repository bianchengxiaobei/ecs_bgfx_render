#pragma once

#include "ecs_render/batch_table.h"
#include "ecs_render/culling_splits.h"
#include "ecs_render/lod.h"
#include "ecs_render/parallel_for.h"
#include "ecs_render/render_world.h"
#include "ecs_render/visibility.h"

#include <cstdint>
#include <span>
#include <vector>

namespace hbg::ecs_render {

struct CullingStats {
    std::uint64_t batches = 0;
    std::uint64_t batchesBatchIn = 0;
    std::uint64_t batchesPartial = 0;
    std::uint64_t batchesOut = 0;
    std::uint64_t instancesTested = 0;
    std::uint64_t visibleInstances = 0;
    std::uint64_t lodBatchesTested = 0;
    std::uint64_t lodInstancesTested = 0;
    std::uint64_t lodRecomputedBatches = 0;
    std::uint64_t lodReusedBatches = 0;
    std::uint64_t splitTests = 0;
    std::uint32_t workers = 0;
    double lodMs = 0.0;
    double cullMs = 0.0;
};

struct CullingOptions {
    bool perInstanceCulling = true;
    bool resetLOD = false;
    bool distanceScaleChanged = false;
    float cameraMoveDistance = 0.0f;
    std::uint8_t forceLowLOD = 0;
    std::uint32_t workerCount = 0;
};

class CullingPipeline {
public:
    explicit CullingPipeline(unsigned workerCount = 0) : m_executor(workerCount) {}

    void cull(const RenderWorld& renderWorld, const BatchTable& table,
              const CullingSplits& splits, const CullingView& view, const LODParams& lodParams,
              ViewVisibility& visibility, CullingStats* stats = nullptr,
              const CullingOptions& options = {});

    void resetLOD() noexcept { m_lodStates.clear(); }

private:
    struct LODState {
        std::vector<std::uint64_t> enabled;
        std::vector<std::uint64_t> lastUsed;
        std::uint32_t instanceCapacity = 0;
        std::uint16_t movementGraceFixed16 = 0;
        std::uint8_t forceLowLODPrevious = 0;
        bool initialized = false;
    };

    struct WorkerScratch {
        std::vector<std::uint64_t> candidates;
        std::vector<std::uint32_t> slotMap;
        CullingStats stats;
    };

    void cullBatch(const RenderWorld& renderWorld, const BatchTable& table,
                   const CullingSplits& splits, const CullingView& view,
                   const LODParams& lodParams, ViewVisibility& visibility,
                   const CullingOptions& options, BatchId batchId,
                   std::vector<std::uint64_t>& candidates,
                   std::vector<std::uint32_t>& slotMap, CullingStats& stats);
    bool computeLOD(const RenderWorld& renderWorld, const BatchTable& table, BatchId batch,
                    const LODParams& params, const CullingOptions& options,
                    std::span<std::uint64_t> enabled, std::span<const std::uint32_t> slotMap,
                    float& graceDistance, std::uint64_t& instancesTested,
                    bool& recomputed);

    ParallelExecutor m_executor;
    std::vector<LODState> m_lodStates;
    std::vector<WorkerScratch> m_scratch;
};

} // namespace hbg::ecs_render
