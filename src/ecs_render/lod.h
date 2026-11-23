#pragma once

#include "core/math.h"
#include "ecs/components.h"

#include <cstdint>
#include <limits>

namespace hbg::ecs_render {

struct LODParams {
    float distanceScale = 1.0f;
    Vec3 cameraPos{};
    bool isOrtho = false;
    float orthoSize = 1.0f;

    bool operator==(const LODParams&) const = default;
};

struct Fixed16CamDistance {
    static constexpr float kResolution = 100.0f;

    static std::uint16_t fromFloatCeil(float value) noexcept;
    static std::uint16_t fromFloatFloor(float value) noexcept;
    static float toFloat(std::uint16_t value) noexcept;
};

LODParams calculateLODParams(float fieldOfViewDegrees, float lodBias, bool isOrtho,
                             float orthoSize, const Vec3& cameraPos);
float calculateLODDistance(float distanceScale, bool isOrtho, const Vec3& cameraPos,
                           const Vec3& worldReferencePoint);

bool lodRangeContains(float distance, const ecs::LODRange& range);
bool selectLODForInstance(const LODParams& params, const Vec3& rootReferencePoint,
                          const ecs::LODRange& rootRange, const Vec3& instanceReferencePoint,
                          const ecs::LODRange& instanceRange, bool forceLowLOD);
float lodGraceDistance(const LODParams& params, const Vec3& rootReferencePoint,
                       const ecs::LODRange& rootRange, const Vec3& instanceReferencePoint,
                       const ecs::LODRange& instanceRange, bool forceLowLOD);

std::uint16_t cameraMoveDistanceFixed16(float cameraMoveDistance, float distanceScale) noexcept;

} // namespace hbg::ecs_render
