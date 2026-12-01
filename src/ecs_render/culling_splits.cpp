#include "ecs_render/culling_splits.h"

#include <algorithm>
#include <cmath>

namespace hbg::ecs_render {
namespace {

float normalizedPlaneLength(const Vec4& plane) {
    return std::sqrt(plane.x * plane.x + plane.y * plane.y + plane.z * plane.z);
}

Vec4 normalizedPlane(const Vec4& plane) {
    const float length = normalizedPlaneLength(plane);
    if (length <= 1.0e-8f) {
        return plane;
    }
    const float inverseLength = 1.0f / length;
    return Vec4(plane.x * inverseLength, plane.y * inverseLength, plane.z * inverseLength,
                plane.w * inverseLength);
}

bool normalizeAxis(Vec3& axis) {
    const float magnitude = length(axis);
    if (!(magnitude > 1.0e-8f) || !std::isfinite(magnitude)) {
        return false;
    }
    axis = axis * (1.0f / magnitude);
    return true;
}

std::uint8_t allSplitMask(const std::size_t splitCount) {
    if (splitCount >= 8) {
        return 0xffu;
    }
    return static_cast<std::uint8_t>((1u << splitCount) - 1u);
}

bool sphereContainsSphere(const Vec3& center, const float radius, const Vec3& containedCenter,
                          const float containedRadius) {
    if (!(radius > containedRadius)) {
        return false;
    }
    const float radiusDelta = radius - containedRadius;
    const Vec3 delta = center - containedCenter;
    return dot(delta, delta) < radiusDelta * radiusDelta;
}

} // namespace

std::vector<Vec4> filterBackfacingReceiverPlanes(const std::span<const Vec4> planes,
                                                 const bool isOrtho,
                                                 const Vec3& lightDirection,
                                                 const Vec3& lightPosition) {
    std::vector<Vec4> result;
    result.reserve(planes.size());
    constexpr float kEpsilon = 1.0e-12f;
    for (const Vec4& plane : planes) {
        const bool backfacing =
            isOrtho ? dot(Vec3(plane.x, plane.y, plane.z), lightDirection) < -kEpsilon
                    : (plane.x * lightPosition.x + plane.y * lightPosition.y +
                           plane.z * lightPosition.z + plane.w) > 0.0f;
        if (backfacing) {
            result.push_back(plane);
        }
    }
    return result;
}

void CullingSplits::clear() {
    m_splits.clear();
    m_splitPackets.clear();
    m_combinedPackets.clear();
    m_receiverPackets.clear();
    m_receiverOffsets.clear();
    m_receiverCounts.clear();
    m_receiverSphereLightSpace.clear();
    m_shadowPlanes.clear();
    m_lightRight = Vec3(1.0f, 0.0f, 0.0f);
    m_lightUp = Vec3(0.0f, 1.0f, 0.0f);
    m_lightForward = Vec3(0.0f, 0.0f, 1.0f);
    m_hasReceiverPlanes = false;
    m_hasReceiverSpheres = false;
}

void CullingSplits::rebuild(const CullingView& view) {
    clear();
    m_splits.reserve(view.splits.size());
    m_receiverOffsets.reserve(view.splits.size());
    m_receiverCounts.reserve(view.splits.size());

    for (std::size_t index = 0; index < view.splits.size(); ++index) {
        const CullingSplit& source = view.splits[index];
        CullingSplitData data;
        data.sphereCenter = source.sphereCenter;
        data.sphereRadius = source.sphereRadius;
        data.shadowCascadeBlendCullingFactor = source.shadowCascadeBlendCullingFactor;
        data.mask = source.mask != 0
                        ? source.mask
                        : static_cast<std::uint8_t>(1u << (index & 7u));

        std::vector<PlanePacket4> splitPackets;
        buildPlanePackets(source.cullingPlanes, splitPackets);
        data.planePacketOffset = static_cast<std::uint32_t>(m_splitPackets.size());
        data.planePacketCount = static_cast<std::uint32_t>(splitPackets.size());
        m_splitPackets.insert(m_splitPackets.end(), splitPackets.begin(), splitPackets.end());

        std::vector<PlanePacket4> receiverPackets;
        buildPlanePackets(source.receiverPlanes, receiverPackets);
        if (!receiverPackets.empty()) {
            m_hasReceiverPlanes = true;
        }
        m_receiverOffsets.push_back(static_cast<std::uint32_t>(m_receiverPackets.size()));
        m_receiverCounts.push_back(static_cast<std::uint32_t>(receiverPackets.size()));
        m_receiverPackets.insert(m_receiverPackets.end(), receiverPackets.begin(),
                                 receiverPackets.end());

        std::vector<Vec4> combinedPlanes = source.cullingPlanes;
        combinedPlanes.insert(combinedPlanes.end(), source.receiverPlanes.begin(),
                              source.receiverPlanes.end());
        std::vector<PlanePacket4> combinedPackets;
        buildPlanePackets(combinedPlanes, combinedPackets);
        data.combinedPlanePacketOffset =
            static_cast<std::uint32_t>(m_combinedPackets.size());
        data.combinedPlanePacketCount =
            static_cast<std::uint32_t>(combinedPackets.size());
        m_combinedPackets.insert(m_combinedPackets.end(), combinedPackets.begin(),
                                 combinedPackets.end());

        for (const Vec4& plane : source.cullingPlanes) {
            m_shadowPlanes.push_back(normalizedPlane(plane));
        }

        m_splits.push_back(data);
    }

    if (view.type != CullingViewType::Light || m_splits.empty()) {
        return;
    }

    m_lightRight = view.lightRight;
    m_lightUp = view.lightUp;
    m_lightForward = view.lightForward;
    if (!normalizeAxis(m_lightRight) || !normalizeAxis(m_lightUp) ||
        !normalizeAxis(m_lightForward)) {
        return;
    }

    m_hasReceiverSpheres = true;
    m_receiverSphereLightSpace.reserve(m_splits.size());
    for (const CullingSplitData& split : m_splits) {
        if (!(split.sphereRadius > 0.0f) || !std::isfinite(split.sphereRadius) ||
            !std::isfinite(split.sphereCenter.x) || !std::isfinite(split.sphereCenter.y) ||
            !std::isfinite(split.sphereCenter.z)) {
            m_hasReceiverSpheres = false;
            m_receiverSphereLightSpace.clear();
            return;
        }
        m_receiverSphereLightSpace.push_back(
            Vec3(dot(split.sphereCenter, m_lightRight), dot(split.sphereCenter, m_lightUp),
                 dot(split.sphereCenter, m_lightForward)));
    }
}

std::span<const PlanePacket4> CullingSplits::splitPackets(
    const std::size_t splitIndex) const {
    if (splitIndex >= m_splits.size()) {
        return {};
    }
    const CullingSplitData& data = m_splits[splitIndex];
    return std::span<const PlanePacket4>(
        m_splitPackets.data() + data.planePacketOffset, data.planePacketCount);
}

std::span<const PlanePacket4> CullingSplits::combinedPackets(
    const std::size_t splitIndex) const {
    if (splitIndex >= m_splits.size()) {
        return {};
    }
    const CullingSplitData& data = m_splits[splitIndex];
    return std::span<const PlanePacket4>(
        m_combinedPackets.data() + data.combinedPlanePacketOffset,
        data.combinedPlanePacketCount);
}

IntersectResult CullingSplits::intersectBatch(const std::size_t splitIndex,
                                              const Bounds& bounds) const {
    return intersect2(splitPackets(splitIndex), bounds);
}

IntersectResult CullingSplits::intersectInstance(const std::size_t splitIndex,
                                                 const Bounds& bounds) const {
    return intersect2NoPartial(combinedPackets(splitIndex), bounds);
}

IntersectResult CullingSplits::intersectReceiver(const std::size_t splitIndex,
                                                 const Bounds& bounds) const {
    if (splitIndex >= m_receiverCounts.size() || m_receiverCounts[splitIndex] == 0) {
        return IntersectResult::In;
    }
    return intersect2NoPartial(
        std::span<const PlanePacket4>(m_receiverPackets.data() +
                                          m_receiverOffsets[splitIndex],
                                      m_receiverCounts[splitIndex]),
        bounds);
}

std::uint8_t CullingSplits::receiverSphereMask(const Bounds& bounds) const {
    if (!m_hasReceiverSpheres || m_receiverSphereLightSpace.size() != m_splits.size()) {
        return allSplitMask(m_splits.size());
    }
    if (!bounds.valid()) {
        return allSplitMask(m_splits.size());
    }

    const Vec3 center = bounds.center();
    const float casterRadius = length(bounds.extents());
    if (!(casterRadius >= 0.0f) || !std::isfinite(casterRadius)) {
        return allSplitMask(m_splits.size());
    }

    const Vec3 lightCenter(dot(center, m_lightRight), dot(center, m_lightUp),
                           dot(center, m_lightForward));

    float shadowLength = 0.0f;
    bool casterInsideShadowFrustum = true;
    for (const Vec4& plane : m_shadowPlanes) {
        const float height = plane.x * center.x + plane.y * center.y + plane.z * center.z +
                             plane.w;
        if (height < casterRadius) {
            casterInsideShadowFrustum = false;
        }
        const float cosine = plane.x * m_lightForward.x + plane.y * m_lightForward.y +
                             plane.z * m_lightForward.z;
        if (cosine < -1.0e-6f) {
            const float sine = std::sqrt(std::max(0.0f, 1.0f - cosine * cosine));
            const float distance = (height + casterRadius * sine) / -cosine;
            shadowLength = std::max(shadowLength, distance);
        }
    }

    std::uint8_t mask = 0;
    const std::size_t count = std::min<std::size_t>(m_splits.size(), 8);
    for (std::size_t index = 0; index < count; ++index) {
        const CullingSplitData& split = m_splits[index];
        const Vec3& receiverCenter = m_receiverSphereLightSpace[index];
        const float combinedRadius = casterRadius + split.sphereRadius;
        const float dx = lightCenter.x - receiverCenter.x;
        const float dy = lightCenter.y - receiverCenter.y;
        const float zSquared = combinedRadius * combinedRadius - dx * dx - dy * dy;
        if (!(zSquared >= 0.0f)) {
            continue;
        }

        const float dz = lightCenter.z - receiverCenter.z;
        if (dz > 0.0f && dz * dz > zSquared) {
            continue;
        }

        mask |= static_cast<std::uint8_t>(1u << index);

        const float coreRadius = split.sphereRadius * split.shadowCascadeBlendCullingFactor;
        if (casterInsideShadowFrustum && shadowLength > 0.0f &&
            coreRadius > casterRadius) {
            const Vec3 shadowEnd(lightCenter.x, lightCenter.y,
                                 lightCenter.z + shadowLength);
            if (sphereContainsSphere(receiverCenter, coreRadius, lightCenter, casterRadius) &&
                sphereContainsSphere(receiverCenter, coreRadius, shadowEnd, casterRadius)) {
                break;
            }
        }
    }
    return mask;
}

} // namespace hbg::ecs_render
