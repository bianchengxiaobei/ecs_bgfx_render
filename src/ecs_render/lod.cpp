#include "ecs_render/lod.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace hbg::ecs_render {

std::uint16_t Fixed16CamDistance::fromFloatCeil(const float value) noexcept {
    const long long fixed = static_cast<long long>(std::ceil(value * kResolution));
    return static_cast<std::uint16_t>(std::clamp<long long>(fixed, 0, UINT16_MAX));
}

std::uint16_t Fixed16CamDistance::fromFloatFloor(const float value) noexcept {
    const long long fixed = static_cast<long long>(std::floor(value * kResolution));
    return static_cast<std::uint16_t>(std::clamp<long long>(fixed, 0, UINT16_MAX));
}

float Fixed16CamDistance::toFloat(const std::uint16_t value) noexcept {
    return static_cast<float>(value) / kResolution;
}

LODParams calculateLODParams(const float fieldOfViewDegrees, const float lodBias,
                             const bool isOrtho, const float orthoSize,
                             const Vec3& cameraPos) {
    LODParams params;
    params.cameraPos = cameraPos;
    params.isOrtho = isOrtho;
    params.orthoSize = orthoSize;

    const float bias = lodBias > 0.0f ? lodBias : 1.0f;
    if (isOrtho) {
        params.distanceScale = 2.0f * orthoSize / bias;
    } else {
        const float halfAngle = std::tan(fieldOfViewDegrees * 0.5f *
                                         (3.14159265358979323846f / 180.0f));
        params.distanceScale = (2.0f * halfAngle) / bias;
    }
    return params;
}

float calculateLODDistance(const float distanceScale, const bool isOrtho,
                           const Vec3& cameraPos, const Vec3& worldReferencePoint) {
    if (isOrtho) {
        return distanceScale;
    }
    return length(cameraPos - worldReferencePoint) * distanceScale;
}

bool lodRangeContains(const float distance, const ecs::LODRange& range) {
    return distance < range.maxDist && distance >= range.minDist;
}

bool selectLODForInstance(const LODParams& params, const Vec3& rootReferencePoint,
                          const ecs::LODRange& rootRange, const Vec3& instanceReferencePoint,
                          const ecs::LODRange& instanceRange, const bool forceLowLOD) {
    const float rootDistance =
        calculateLODDistance(params.distanceScale, params.isOrtho, params.cameraPos,
                             rootReferencePoint);
    const float rootMin = forceLowLOD ? 0.0f : rootRange.minDist;
    if (rootDistance >= rootRange.maxDist || rootDistance < rootMin) {
        return false;
    }

    const float instanceDistance =
        calculateLODDistance(params.distanceScale, params.isOrtho, params.cameraPos,
                             instanceReferencePoint);
    return instanceDistance < instanceRange.maxDist && instanceDistance >= instanceRange.minDist;
}

float lodGraceDistance(const LODParams& params, const Vec3& rootReferencePoint,
                       const ecs::LODRange& rootRange, const Vec3& instanceReferencePoint,
                       const ecs::LODRange& instanceRange, const bool forceLowLOD) {
    float grace = std::numeric_limits<float>::max();

    const float rootDistance =
        calculateLODDistance(params.distanceScale, params.isOrtho, params.cameraPos,
                             rootReferencePoint);
    const float rootMin = forceLowLOD ? 0.0f : rootRange.minDist;
    const float rootMax = rootRange.maxDist;
    grace = std::min(grace, std::abs(rootDistance - rootMin));
    grace = std::min(grace, std::abs(rootDistance - rootMax));

    if (rootDistance < rootMax && rootDistance >= rootMin) {
        const float instanceDistance =
            calculateLODDistance(params.distanceScale, params.isOrtho, params.cameraPos,
                                 instanceReferencePoint);
        grace = std::min(grace, std::abs(instanceDistance - instanceRange.minDist));
        grace = std::min(grace, std::abs(instanceDistance - instanceRange.maxDist));
    }

    return grace;
}

std::uint16_t cameraMoveDistanceFixed16(const float cameraMoveDistance,
                                        const float distanceScale) noexcept {
    return Fixed16CamDistance::fromFloatCeil(cameraMoveDistance * distanceScale);
}

} // namespace hbg::ecs_render
