#pragma once

#include "core/math.h"
#include "ecs_render/culling.h"
#include "ecs_render/culling_splits.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace hbg::ecs_render {

std::array<Vec4, 6> extractFrustumPlanesFromViewProj(const Mat4& viewProj,
                                                     bool homogeneousDepth);

CullingView makeCullingView(CullingViewType type, const Mat4& viewProj, bool isOrtho,
                            bool homogeneousDepth, const Vec3& position,
                            std::uint32_t cullingLayerMask = 0xffffffffu,
                            std::uint8_t splitMask = 1);

CullingView makeCullingViewFromPlanes(CullingViewType type, std::span<const Vec4> planes,
                                      const Vec3& position, bool isOrtho,
                                      std::uint32_t cullingLayerMask = 0xffffffffu,
                                      std::uint8_t splitMask = 1);

struct MultiViewCullingStats {
    std::uint32_t views = 0;
    std::uint32_t cameraViews = 0;
    std::uint32_t lightViews = 0;
    std::uint32_t probeViews = 0;
    std::uint64_t visibleInstances = 0;
    std::uint64_t instancesTested = 0;
    std::uint64_t batches = 0;
    std::uint64_t splitTests = 0;
    std::uint64_t lodRecomputedBatches = 0;
    std::uint64_t lodReusedBatches = 0;
    std::uint32_t uniformSplitViews = 0;
    std::uint32_t perInstanceSplitViews = 0;
    double cullMs = 0.0;
};

struct MultiViewCullingResult {
    std::vector<ViewVisibility> visibility;
    std::vector<CullingStats> stats;
    MultiViewCullingStats summary;
};

void cullViews(const RenderWorld& renderWorld, const BatchTable& table,
               std::span<const CullingView> views, const LODParams& lodParams,
               MultiViewCullingResult& result, const CullingOptions& options = {});

} // namespace hbg::ecs_render
