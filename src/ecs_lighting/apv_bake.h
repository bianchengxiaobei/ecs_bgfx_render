#pragma once

#include "core/bounds.h"
#include "ecs_lighting/apv.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace hbg::ecs_lighting {

enum class ApvBakeLightType : std::uint8_t {
    Directional = 0,
    Point = 1,
    Spot = 2,
    Area = 3,
};

enum class ApvBakeAreaShape : std::uint8_t {
    Rectangle = 0,
    Tube = 1,
    Disc = 2,
};

struct ApvBakeTriangle {
    Vec3 a{};
    Vec3 b{};
    Vec3 c{};
    Vec3 albedo{0.8f, 0.8f, 0.8f};
    Vec3 emissive{0.0f, 0.0f, 0.0f};
    bool solid = true;
};

struct ApvBakeLight {
    ApvBakeLightType type = ApvBakeLightType::Directional;
    Vec3 color{1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
    float range = 10.0f;
    float innerConeAngle = 0.0f;
    float outerConeAngle = 0.78539816339f;
    ApvBakeAreaShape areaShape = ApvBakeAreaShape::Rectangle;
    float areaWidth = 1.0f;
    float areaHeight = 1.0f;
    Mat4 world = Mat4::identity();
    int32_t occlusionMaskChannel = -1;
};

struct ApvBakeEnvironment {
    Vec3 skyColor{0.5f, 0.5f, 0.5f};
    float skyIntensity = 1.0f;
    bool enabled = true;
};

struct ApvBakeLighting {
    std::vector<ApvBakeLight> lights;
    ApvBakeEnvironment environment{};
};

struct ApvBvhNode {
    Bounds bounds{};
    std::uint32_t first = 0;
    std::uint32_t count = 0;
    std::uint32_t left = UINT32_MAX;
    std::uint32_t right = UINT32_MAX;
    std::uint32_t solidCount = 0;

    bool leaf() const noexcept { return left == UINT32_MAX && right == UINT32_MAX; }
};

struct ApvRayHit {
    std::uint32_t triangle = UINT32_MAX;
    float distance = 0.0f;
    Vec3 normal{};
    bool valid() const noexcept { return triangle != UINT32_MAX; }
};

class ApvBvh {
  public:
    void build(std::vector<ApvBakeTriangle> triangles);

    bool empty() const noexcept { return m_triangles.empty(); }
    std::size_t triangleCount() const noexcept { return m_triangles.size(); }
    std::size_t solidTriangleCount() const noexcept { return m_solidCount; }
    const Bounds& bounds() const noexcept { return m_bounds; }
    const std::vector<ApvBakeTriangle>& triangles() const noexcept { return m_triangles; }
    const std::vector<ApvBvhNode>& nodes() const noexcept { return m_nodes; }

    bool intersects(const Bounds& bounds) const;
    std::size_t countIntersecting(const Bounds& bounds, std::size_t limit) const;
    bool pointInside(Vec3 point) const;
    float distanceToSurface(Vec3 point) const;
    bool intersectRay(Vec3 origin, Vec3 direction, float maxDistance, ApvRayHit& hit) const;
    bool occluded(Vec3 origin, Vec3 direction, float maxDistance) const;

  private:
    std::uint32_t buildNode(std::uint32_t first, std::uint32_t count, std::uint32_t depth);

    std::vector<ApvBakeTriangle> m_triangles;
    std::vector<Bounds> m_triangleBounds;
    std::vector<Vec3> m_centroids;
    std::vector<ApvBvhNode> m_nodes;
    std::vector<std::uint32_t> m_indices;
    Bounds m_bounds{};
    std::size_t m_solidCount = 0;
};

struct ApvBakeStats {
    std::uint32_t cells = 0;
    std::uint32_t bricks = 0;
    std::uint32_t probes = 0;
    std::uint32_t uniqueProbes = 0;
    std::uint32_t validProbes = 0;
    std::uint32_t invalidProbes = 0;
    std::uint32_t dilatedProbes = 0;
    std::uint32_t denoisedProbes = 0;
    std::uint64_t denoiseSamples = 0;
    std::uint32_t offsetProbes = 0;
    std::uint32_t sharedProbeSlots = 0;
    std::uint64_t lightSamples = 0;
    std::uint64_t pathRays = 0;
    std::uint64_t shadowRays = 0;
    std::uint64_t skyOcclusionRays = 0;
    std::uint32_t skyOcclusionProbes = 0;
    std::uint64_t probeOcclusionRays = 0;
    std::uint32_t probeOcclusionProbes = 0;
    std::uint32_t emissiveHits = 0;
    bool budgetLimited = false;
    bool rootBudgetExceeded = false;
    std::size_t triangles = 0;
};

struct ApvBakeResult {
    ApvVolume volume;
    ApvBakeStats stats;
};

bool bakeApvPlacement(const ApvVolumeDesc& desc, const ApvBvh& bvh,
                      const Vec3& constantColor, ApvBakeResult& result,
                      std::string* error = nullptr);

bool bakeApvVolume(const ApvVolumeDesc& desc, const ApvBvh& bvh,
                   const ApvBakeLighting& lighting, ApvBakeResult& result,
                   std::string* error = nullptr);

} // namespace hbg::ecs_lighting
