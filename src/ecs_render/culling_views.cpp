#include "ecs_render/culling_views.h"

#include <chrono>
#include <cmath>
#include <utility>

namespace hbg::ecs_render {
namespace {

Vec4 matrixRow(const Mat4& matrix, std::size_t row) {
    return Vec4(matrix.values[row], matrix.values[4 + row], matrix.values[8 + row],
                matrix.values[12 + row]);
}

Vec4 normalizePlane(const Vec4& plane) {
    const float magnitude = std::sqrt(plane.x * plane.x + plane.y * plane.y + plane.z * plane.z);
    if (magnitude <= 1.0e-8f) {
        return plane;
    }
    const float inverseMagnitude = 1.0f / magnitude;
    return Vec4(plane.x * inverseMagnitude, plane.y * inverseMagnitude, plane.z * inverseMagnitude,
                plane.w * inverseMagnitude);
}

Vec4 planeAdd(const Vec4& lhs, const Vec4& rhs) {
    return Vec4(lhs.x + rhs.x, lhs.y + rhs.y, lhs.z + rhs.z, lhs.w + rhs.w);
}

Vec4 planeSub(const Vec4& lhs, const Vec4& rhs) {
    return Vec4(lhs.x - rhs.x, lhs.y - rhs.y, lhs.z - rhs.z, lhs.w - rhs.w);
}

}

std::array<Vec4, 6> extractFrustumPlanesFromViewProj(const Mat4& viewProj,
                                                      const bool homogeneousDepth) {
    const Vec4 row0 = matrixRow(viewProj, 0);
    const Vec4 row1 = matrixRow(viewProj, 1);
    const Vec4 row2 = matrixRow(viewProj, 2);
    const Vec4 row3 = matrixRow(viewProj, 3);
    const Vec4 nearPlane = homogeneousDepth ? row2 : planeAdd(row3, row2);
    const Vec4 farPlane = planeSub(row3, row2);
    return {
        normalizePlane(planeAdd(row3, row0)),
        normalizePlane(planeSub(row3, row0)),
        normalizePlane(planeAdd(row3, row1)),
        normalizePlane(planeSub(row3, row1)),
        normalizePlane(nearPlane),
        normalizePlane(farPlane),
    };
}

CullingView makeCullingView(const CullingViewType type, const Mat4& viewProj,
                            const bool isOrtho, const bool homogeneousDepth,
                            const Vec3& position, const std::uint32_t cullingLayerMask,
                            const std::uint8_t splitMask) {
    const std::array<Vec4, 6> planes =
        extractFrustumPlanesFromViewProj(viewProj, homogeneousDepth);
    return makeCullingViewFromPlanes(type, std::span<const Vec4>(planes), position, isOrtho,
                                     cullingLayerMask, splitMask);
}

CullingView makeCullingViewFromPlanes(const CullingViewType type,
                                      const std::span<const Vec4> planes,
                                      const Vec3& position, const bool isOrtho,
                                      const std::uint32_t cullingLayerMask,
                                      const std::uint8_t splitMask) {
    CullingView view;
    view.type = type;
    view.isOrtho = isOrtho;
    view.cameraPosition = position;
    view.cullingLayerMask = cullingLayerMask;
    CullingSplit split;
    split.cullingPlanes.assign(planes.begin(), planes.end());
    split.mask = splitMask;
    view.splits.push_back(std::move(split));
    return view;
}

void cullViews(const RenderWorld& renderWorld, const BatchTable& table,
               const std::span<const CullingView> views, const LODParams& lodParams,
               MultiViewCullingResult& result, const CullingOptions& options) {
    const auto begin = std::chrono::steady_clock::now();
    result.visibility.resize(views.size());
    result.stats.resize(views.size());
    result.summary = {};
    result.summary.views = static_cast<std::uint32_t>(views.size());

    const auto accumulateView = [&](const std::size_t index) {
        const CullingView& view = views[index];
        const CullingStats& stats = result.stats[index];
        result.summary.visibleInstances += stats.visibleInstances;
        result.summary.instancesTested += stats.instancesTested;
        result.summary.batches += stats.batches;
        result.summary.splitTests += stats.splitTests;
        result.summary.lodRecomputedBatches += stats.lodRecomputedBatches;
        result.summary.lodReusedBatches += stats.lodReusedBatches;
        switch (view.type) {
        case CullingViewType::Camera:
            ++result.summary.cameraViews;
            break;
        case CullingViewType::Light:
            ++result.summary.lightViews;
            break;
        case CullingViewType::Probe:
            ++result.summary.probeViews;
            break;
        case CullingViewType::Picking:
        case CullingViewType::SelectionOutline:
            break;
        }
    };

    CullingPipeline pipeline(options.workerCount);
    for (std::size_t index = 0; index < views.size(); ++index) {
        const CullingView& view = views[index];
        const CullingSplits splits(view);
        pipeline.cull(renderWorld, table, splits, view, lodParams,
                      result.visibility[index], &result.stats[index], options);
    }

    for (std::size_t index = 0; index < views.size(); ++index) {
        if (result.visibility[index].usesPerInstanceSplitMasks()) {
            ++result.summary.perInstanceSplitViews;
        } else {
            ++result.summary.uniformSplitViews;
        }
        accumulateView(index);
    }
    result.summary.cullMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin)
            .count();
}

} // namespace hbg::ecs_render
